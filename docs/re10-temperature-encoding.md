# RE 10 (node 0x00FA) temperature encoding — status report

Written 2026-12-19. Standalone summary of the display-only reverse engineering of the
RE 10 room unit's measured-temperature field on the Nibe VVM 300 internal bus. Sources:
`docs/hypotheses.md` §7 (especially phases 2p–2w), `docs/commands.md`,
`docs/protocol.md`, the named captures, the VVM 300 / SMO 10 / RE 10 manual pages, and
the numerical fits described in the appendices below. No new probes, bus transmissions,
or flashes were performed for this report; the parent only read the existing baseline
status/log and ran repository checks.

## 1. Conclusion

- **Proven:** the report channel and frame layout (cmd 0x40, ID 0x05; ID 0x06 behaves
  identically at the tested counts), the big-endian count field, the row-2 rendering
  semantics (actual temperature first, setpoint in parenthesis), and the direct
  empirical count→displayed-temperature mappings in §3. Every mapping is wire-confirmed
  in its capture and followed by a successful baseline restoration.
- **Not proven:** the exact universal temperature encoding. Both candidate models — the
  scale-near-65 branch transform (§6) and the manual 5 V / 4.7 kΩ divider model (§7) —
  are approximations with measurable residuals: the fine cold pair differs by 0.4 °C and
  the manual model retains systematic residuals. Any decoder built from them must be
  labeled explicitly approximate.

**Practical implementation (owner-directed, dense-table update 2026-12-20):** the emulator uses
only the lower branch. `re10_count_from_tenths()` and `re10_encode_report()` in
`components/nibe/nibe_codec.cpp` use a 368-point lookup and emit big-endian count bytes: 327
stable numeric rows from the continuous sweep in
`captures/2026-12-20_re10-count-sweep-0018-03fa.tsv`, plus 41 non-shared earlier anchors (22
further anchors are shared). The sweep attempted `0x0018..0x03F9` in steps of three and the exact
`0x03FA` endpoint without reference frames between counts. Five dashed tail rows and the unstable
`0x0168` / 28.7 °C row are excluded; the numeric table ends at `0x03EF`. The supported input is
−79.0..88.7 °C, and invalid/out-of-range input suppresses the report. Exact table temperatures
return the lowest count when a displayed temperature is duplicated; other inputs use rounded
integer linear interpolation. Both report paths share this encoder.
Interpolated counts remain an empirical approximation, **not** a claim that the exact universal
encoding has been solved; the high branch is unused.

**Final HA-controlled config:** `configs/nibemote-roomunit.yaml` keeps the existing HA temperature
entity name, starts it at **18.0 °C**, and removes the raw report-ID/command entities and the
old sweep global. The report is fixed at cmd **0x40**, ID **0x05**, second byte **0x67**
(setpoint 18.0 °C), followed by the big-endian ADC count. While the always-off-at-boot arm
switch is on, the volunteered query repeats every 5 s; a changed HA temperature increments a
version and bypasses that wait at the next scheduling opportunity. The 0x33 answer path remains off. The
schema rejects either report path unless the config is an emulator at **0x00FA**, and turning
the arm switch off still gates every transmission. Thus HA supplies actual room temperature,
not the setpoint byte or a raw count.

## 2. Wire layout and display semantics (proven)

- Channel: cmd 0x40 event frame from the room-unit slot 0x00FA, data
  `[05, <setpoint/relay byte>, b2, b3]`; the capture restoration baseline was `05 67 84 00`.
  IDs 0x03 (knob), 0x05 and 0x06 share this four-byte layout.
  [docs/commands.md "Room unit slot 0x00FA"; docs/protocol.md "The room unit slot";
  wire payloads in every named capture summary]
- `data[1]` independently controls the parenthesized setpoint: 0x67 renders 18.0;
  knob placements 0x4F/0x50 render 16.0 and 0x5A/0x5B render 17.0; 0x97 moved the
  paren to 21.5 and restoring 0x67 returned it to 18.0. A 1/12 °C-per-count rule is
  only approximate (it predicts 22.0 for 0x97), so it is not treated as an exact
  encoding here. [docs/hypotheses.md §7 paren model, phases 2g/2l]
- `b2, b3` are a big-endian u16 count `u = (b2<<8) | b3` associated with the rendered
  actual temperature. [docs/commands.md; docs/protocol.md]
- Row 2 on menu 6.0 uses the format `actual(setpoint)°C`: the first value is the
  **actual room temperature**, the parenthesized value is the **desired setpoint**.
  [SMO 10 manual PDF p46 — verified by direct fetch; docs/protocol.md;
  docs/hypotheses.md §7 manual semantics correction]
- Delivery paths: in-window answer to the master's event-driven 0x33 push, or
  volunteered on granted polls; both are transport-ACKed.
  [docs/hypotheses.md §7 phases 2a–2f]

## 3. Load-bearing empirical mappings (proven; wire-confirmed, restored)

| count u | rendered row 2 | source |
|---|---|---|
| 0x01DE | 18.0(18.0) | captures/2026-12-19_re10-followup.txt, -paired-counts.txt, -fine-pairs.txt, -range-edges.txt, -targeted-edges.txt (closing control in each); hypotheses §7 phase 2q (five separate runs) |
| 0x0200 | 15.4(18.0) | captures/2026-12-19_re10-table-midpoints.txt summary; hypotheses §7 phase 2p |
| 0x0210 | 14.0(18.0) | captures/2026-12-19_re10-paired-counts.txt and -fine-pairs.txt summaries |
| 0x0080 | 63.2(18.0) | captures/2026-12-19_re10-range-edges.txt summary |
| 0x8400 | 14.7(18.0) | baseline restoration target in all five named captures; docs/commands.md |
| 0xB400 | −1.3(18.0) | captures/2026-12-19_re10-followup.txt (ID-0x06 row); docs/commands.md; hypotheses §7 phases 2e/2g (ID-0x05) |
| 0xBB00 | −3.5(18.0) | captures/2026-12-19_re10-paired-counts.txt (direct ID-0x05) and -followup.txt (ID-0x06) |
| 0x03E0 | −49.9(18.0) | captures/2026-12-19_re10-range-edges.txt and -fine-pairs.txt summaries |
| 0xFC00 | −49.5(18.0) | captures/2026-12-19_re10-fine-pairs.txt — **candidate** pair for 0x03E0 under scale-65/b=32, NOT a match (0.4 °C off) |

Caveats: 0.1 °C display quantization; the master repaints with a ~6.8 s sample-and-hold
lag, so baseline-valued rows inside a candidate window are artifacts, not responses
(docs/hypotheses.md §7 phase 2e display model). Sampled points within each branch are
monotonic: increasing `u` renders colder temperatures. Unsampled counts are not
interpolated as observed fact.

## 4. Branch structure and validity edges (observed; no global threshold claimed)

- **Low-count branch** (phases 2p–2s): confirmed rendered examples span
  0x0018→88.7 through 0x03EF→−79.0 (e.g. 0x0100→40.4, 0x0180→26.7,
  0x0300→−6.7). This is a span of observations, not proof that every intermediate
  count renders. [captures/2026-12-19_re10-low-regions-ef-island.txt,
  -island-curve.txt, -range-edges.txt, -targeted-edges.txt, -followup.txt]
- **Low-branch edge samples:** 0x0000, 0x0002, 0x0004 and 0x0008 dash. 0x0001 dashed
  in the follow-up run but captured baseline only in targeted-edges, and 0x0010 also
  captured baseline only; those warm-edge samples are inconclusive rather than proof
  of dashes. The warm side shows no hard edge at 0x40 (0x003F→79.8 and 0x0040→79.5
  both render). On the cold side, 0x03EF→−79.0 renders while 0x03F0/0x03F8 and 0x0400
  dash; untested counts around those samples remain open. [same captures plus
  captures/2026-12-19_re10-island-curve.txt]
- **High branch** (phases 2f/2g/2n/2o, historical): the first rendered point in the
  fine 0x80–0x90 sweep was 0x8400→14.7, with 0x8300/0x83FF/0x8301 dashing; sampled
  mappings run from 0x8400..0xA000 (14.7..5.6), with further examples at
  0xFF00→−67.8 and 0xFFDE→−78.1.
  [captures/2026-12-18_re10-fine-80-90-adc.txt, -probe-2f-boundary-sweep.txt,
  -2g-paren21-boundary.txt; captures/2026-12-19_re10-followup.txt]
- **Middle-region samples:** points between 0x0400 and 0x83FF dashed in the tested
  samples (10 00–60 FF, 70 EF, 7F xx, 80 EF, 83 EF, 04 00). This does not prove that
  every untested count in the interval dashes.
  [captures/2026-12-19_re10-low-regions-ef-island.txt, -island-curve.txt]
- The earlier rule "renders iff u ≥ 0x8400" is **disproved as a global rule** by the
  low branch (phase 2p). The edges above are sampled observations, not a proven global
  validity threshold. Shift variants 0x81DE (dash), 0x84DE→14.4, 0x85DE→14.1,
  0xFFDE→−78.1 do not collapse onto the low-branch 0x01DE→18.0 response, so an
  ignored-high-bit/shift explanation is not supported.
  [captures/2026-12-19_re10-followup.txt; docs/hypotheses.md §7 phase 2t]

## 5. ID 0x06 matches (proven) — and what they do not prove

- Wire-confirmed: `06 67 01 DE`→18.0(18.0), `06 67 BB 00`→−3.5(18.0),
  `06 67 B4 00`→−1.3(18.0). [captures/2026-12-19_re10-followup.txt summary;
  docs/commands.md ID-0x06 row]
- ID 0x06 matches direct ID-0x05 controls at all three tested counts (0x01DE, 0xB400,
  0xBB00); the paired-counts run supplies the direct ID-0x05 0xBB00→−3.5 control.
  [captures/2026-12-19_re10-paired-counts.txt; docs/hypotheses.md §7 phase 2u]
- This **falsifies** the RMU40-inspired little-endian-tenths reading (which predicted
  18 °C for 0xBB00/0xB400) for this slot. It does **not** prove ID 0x06 is an alias of
  ID 0x05, and it does not settle whether the field is absolute temperature or a
  compensation value. [docs/hypotheses.md §7 ID-0x06 result]

## 6. Candidate model A: scale-near-65 branch transform (approximation)

- Direct distinct pairs: 0x0210→14.0 vs 0x8600→14.1, and 0x02E0→−3.5 vs 0xBB00→−3.5
  (exact). [captures/2026-12-19_re10-paired-counts.txt]
- Candidate relation `u_high ≈ 65·u_low + b`: an in-sample fit over 14 warm/mid
  high-branch anchors strongly favors a≈65 and fits within the 0.1 °C display
  resolution — b=32 gives RMSE 0.038 °C / max 0.077 °C, b=16 gives RMSE 0.052 °C /
  max 0.100 °C — but does not identify a unique offset.
  [docs/hypotheses.md §7 phase 2u; Appendix B fit of the cited paired captures]
- **Warm offset ambiguity:** 0x8620, 0x8630 and 0x8640 all render 14.0 while 0x8600
  renders 14.1, so b = 16, 32 and 48 are display-indistinguishable at the warm anchor.
  [captures/2026-12-19_re10-fine-pairs.txt]
- **Cold mismatch:** low 0x03E0→−49.9 vs the scale-65/b=32 candidate 0xFC00→−49.5 — a
  0.4 °C mismatch. [captures/2026-12-19_re10-fine-pairs.txt;
  docs/hypotheses.md §7 phase 2v]
- Status: a candidate shared scaled-count relation in the warm/mid range, not a proven
  universal transform; the shared full-range thermistor fit still fails.

## 7. Candidate model B: manual 5 V / 4.7 kΩ divider (approximation)

- Primary manual evidence: the VVM 300 manual PDF p52 contains a 23-row −40..70 °C
  temperature/resistance/voltage table (verified row-by-row against the live page;
  values reproduced in Appendix A). The same table is reported at SMO 10 PDF p61
  (see caveats, §11). The RE 10 manual p3/p6 confirm an integrated room sensor,
  pre-mounted on the display card and extendable at J3, but give no wire encoding or
  RE 10-specific table. [manual URLs in §11]
- The manual resistance/voltage pairs fit `V = 5·R/(R+4.7)` with RMSE 0.0050 V / max
  0.0143 V (R in kΩ) — genuine hardware evidence for a 5 V / 4.7 kΩ divider.
  [Appendix A table; Appendix B voltage-divider fit, re-run during report verification]
- Wire model `R = 4.7·u/(1024−u)` plus manual-table interpolation predicts
  0x01DE→18.10 (obs 18.0), 0x0200→15.05 (obs 15.4), 0x0210→13.84 (obs 14.0),
  0x0080→60.71 (obs 63.2); **RMSE 0.421 °C** over 43 low-branch points (−35..65 °C).
  [Appendix B low-branch fit; re-run confirmed 0.4214]
- A free divider/offset fit (Rp≈4.93 kΩ, M≈1022.9, offset≈−11.2 counts) improves only
  to **RMSE 0.3119 °C** (max 1.08 °C) and retains systematic residuals.
  [Appendix B free low-branch fit; re-run confirmed]
- High branch through the scale-65 transform with b=16, 4.7 kΩ, 1024 counts:
  **RMSE 0.2452 °C** over 22 points (b=32: 0.2517 °C); a free high-branch fit hit
  parameter bounds and is not meaningful evidence. [Appendix B high-branch fit;
  re-run confirmed]
- **Approximation warning:** the manual table is useful hardware evidence, not proof of
  the RE 10 field's transfer function. It explains the 18 °C anchor and much of the
  curve but does not exactly reproduce the wire observations; systematic residuals
  remain in every variant. Do not ship it as a solved encoding.

## 8. Rejected explanations

- **Displayed zero-error interpretation** — retracted. Under the manual semantics,
  `AF 00`→0.0(18.0) is presented as actual 0.0 °C with setpoint 18.0 °C, not as a
  displayed zero error. This does not by itself prove that the wire field is an
  uncompensated absolute sensor value; absolute-versus-compensation semantics remain
  open (§9). [SMO 10 manual PDF p46; docs/hypotheses.md §7 manual semantics correction
  and phase 2j]
- **Exact `u_high = (u_low + 8) << 6`** — falsified: 0x02E0/0xBB00 requires offset 12
  and matches exactly, while 0x0210/0x8600 uses offset 8 and differs by 0.1 °C.
  [captures/2026-12-19_re10-paired-counts.txt; docs/hypotheses.md §7 phase 2u;
  Appendix B]
- **RMU40 little-endian tenths on ID 0x06** — falsified for this slot (§5).
  [captures/2026-12-19_re10-followup.txt]
- **Public F1226 table** (https://github.com/tumik/nibe-internal-bus/pull/3) — that PR
  aligns a different product's (F1226) display-firmware decoding and uses the firmware's
  own 1024-entry NTC table; its table values and byte order are not a calibration for
  this VVM 300 / RE 10 field. [PR page — verification scope in §11;
  docs/hypotheses.md §7 phase 2q]
- Also rejected in phase 2q: simple affine, logarithmic, direct half-float and single
  beta-divider formulas did not explain both branches; neither 16- nor 32-count
  piecewise-linear interpolation nor a direct per-count firmware table is proven.
  [docs/hypotheses.md §7 phase 2q]

## 9. Remaining unknowns and the evidence required to settle them

- Unknowns: the exact scale/offset constants; the full-range low-count transfer law;
  the global validity edges; cold-tail behavior; absolute-temperature-vs-compensation
  semantics; whether ID 0x06 is a true alias.
- Required evidence: RE 10-specific firmware/source material, or a capture from a real
  RE 10 at independent known temperatures with a higher-resolution reference. An HA
  room temperature alone cannot identify the RE 10's raw count; sending our predicted
  count only tests our own map. The earlier HA comparison was therefore only a
  timestamped consistency check, not encoding evidence.
  [docs/hypotheses.md §7 phase 2r]
- More sparse display-only fits will not prove the exact constants. No further ID
  probing is authorized (including ID 0x07); ID 0x08 is a known operating-mode control.
  [docs/hypotheses.md §7 current open question and phase 2k; docs/commands.md safety]

## 10. Verification note

- Final repository gate during report finalization: `make gate` exited 0 with
  `ALL CHECKS PASSED`, observed at **2026-12-19T16:06:09Z**
  (process-3ce724ff63f3-427a66413f4cf411485ea440).
- Report preparation involved no new probes, bus transmissions, flashes, or commits.
  The report child made no device access; the parent only read the existing baseline
  status/log and ran repository checks.
- Independent review found no blocking discrepancies. Fit reruns and 19 capture-summary
  mapping/restoration checks passed; `git diff --check` and the report structure/citation
  checks passed after the last documentation edit.
- Practical-inverse verification: `make gate` exited 0 with `ALL CHECKS PASSED`, observed at
  **2026-12-19T21:02:08Z** (process-3ce724ff63f3-6e9e7a38af5ed5fb38e45838). Independent review
  found no blocking findings. The 63-point table matched the independent capture-derived map,
  and all 1678 in-range integer-tenth inputs passed the monotonic/bounds sweep.
- Dense-lookup held-out validation (2026-12-20): every fifth stable continuous point (zero-based
  position mod 5 = 2; 65 points) was withheld, and those counts were also removed from the anchor
  training table. Against the independent dense forward reference, the dense training inverse had
  count RMSE **0.4114**, maximum count error **1**, and **54/65** exact counts, versus **8.4115**,
  **27**, and **28/65** for the old 63-point inverse. Temperature RMSE was **0.0262 °C** (maximum
  **0.1 °C**) versus **1.3062 °C** (maximum **4.5 °C**); rounded display temperatures matched
  **56/65** versus **29/65**, including **7/7** versus **5/7** in the 14–22 °C band.
- Final-table resubstitution (not independent validation): all **327/327** stable continuous rows
  and **63/63** earlier anchors rendered at their observed temperatures. Exact counts were
  **324/327** and **58/63** because duplicate temperatures deliberately select the lowest count.
  The lookup implementation itself performed no additional probes or flashes.

## 11. Sources and citation verification status

Manuals (primary citations):
- VVM 300 PDF p52, 23-row −40..70 °C resistance/voltage table:
  https://www.manualslib.com/manual/1162885/Nibe-Nibe-Vvm-300.html?page=52 —
  **verified** by direct fetch (all 23 rows reproduced in Appendix A).
- SMO 10 PDF p61, same table:
  https://www.manualslib.com/manual/1160659/Nibe-Smo-10.html?page=61 —
  **not independently verified for this report**; the page fetch failed repeatedly
  (network failure). The duplicate-table claim rests on docs/hypotheses.md §7 phase
  2w and earlier session analysis, so this report relies on the verified VVM 300 page.
- SMO 10 PDF p46, menu 6.0 actual room temperature with desired in brackets:
  https://www.manualslib.com/manual/1160659/Nibe-Smo-10.html?page=46 — **verified**
  ("Current room temperature is displayed here. Desired room temperature is displayed
  here within brackets.").
- SMO 10 PDF p51, menu 6.1 room-deviation factor correcting calculated supply
  temperature (0..10, factory 1.0), 6.2 shunt system, 6.3 setpoint 10..30 °C:
  https://www.manualslib.com/manual/1160659/Nibe-Smo-10.html?page=51 — **verified**.
- RE 10 p3/p6, integrated/extendable sensor, no wire encoding:
  https://www.manualslib.com/manual/1410015/Nibe-Re-10.html?page=3 and ?page=6 —
  **verified** (sensor pre-mounted on the display card; extendable at J3).
- F1226 reference: https://github.com/tumik/nibe-internal-bus/pull/3 — **verified** to
  exist and to concern F1226 firmware-aligned decoding with a 1024-entry NTC table.
  Further details previously noted (9600-baud bus, little-endian 0x90..0x93 ADC slots)
  were not independently re-verified and are not relied on for the conclusions here.

Repo documents: docs/hypotheses.md §7; docs/commands.md; docs/protocol.md.

Captures (headers/summaries read, not dumped): captures/2026-12-19_re10-followup.txt,
2026-12-19_re10-paired-counts.txt, 2026-12-19_re10-fine-pairs.txt,
2026-12-19_re10-range-edges.txt, 2026-12-19_re10-targeted-edges.txt, plus
2026-12-19_re10-low-regions-ef-island.txt, -island-curve.txt, -table-midpoints.txt and
the 2026-12-18 phase-2f/2g/2n captures cited in §4.

Numerical methods: Appendix A reproduces the manual table and Appendix B defines the
fit inputs, transforms, and metrics. Temporary scripts were analysis aids, not primary
evidence; no private scratchpad file is required to read this report.

## Appendix A — VVM 300 manual sensor table

Source: VVM 300 manual PDF p52 (URL in §11), verified by direct fetch. Resistance is
in kΩ and voltage in V. The SMO 10 p61 duplicate-table claim remains unverified (§11).

| Temperature (°C) | Resistance (kΩ) | Voltage (V) |
|---:|---:|---:|
| −40 | 102.35 | 4.78 |
| −35 | 73.51 | 4.70 |
| −30 | 53.44 | 4.60 |
| −25 | 39.29 | 4.47 |
| −20 | 29.20 | 4.31 |
| −15 | 21.93 | 4.12 |
| −10 | 16.62 | 3.90 |
| −5 | 12.71 | 3.65 |
| 0 | 9.81 | 3.38 |
| 5 | 7.62 | 3.09 |
| 10 | 5.97 | 2.80 |
| 15 | 4.71 | 2.50 |
| 20 | 3.75 | 2.22 |
| 25 | 3.00 | 1.95 |
| 30 | 2.42 | 1.70 |
| 35 | 1.96 | 1.47 |
| 40 | 1.60 | 1.27 |
| 45 | 1.31 | 1.09 |
| 50 | 1.08 | 0.94 |
| 55 | 0.83 | 0.76 |
| 60 | 0.69 | 0.65 |
| 65 | 0.56 | 0.54 |
| 70 | 0.46 | 0.46 |

## Appendix B — Fit methods and reproducibility

All temperature fits below are **in-sample** comparisons against display values quantized
to 0.1 °C. Low RMSE does not identify firmware constants or prove out-of-sample validity.

- **Manual voltage divider:** fit the 23 resistance/voltage pairs in Appendix A to
  `V = 5·R/(R+4.7)`, with R in kΩ. Result: 0.00498 V RMSE and 0.01426 V maximum
  residual. This supports a 5 V / 4.7 kΩ hardware divider within manual rounding; it
  does not establish the wire-count transform.
- **Fixed low-branch wire model:** use the 43 cited low-branch capture points whose
  observed temperatures are −35..65 °C. For each count `u`, calculate
  `R = 4.7·u/(1024−u)` and linearly interpolate temperature from the Appendix A
  resistance/temperature pairs. Result: 0.4213646 °C RMSE. This is the source of the
  predictions quoted in §7.
- **Free low-branch fit:** numerically fit `R = Rp·x/(M−x)`, where `x = u+b`, over
  bounded Rp, M, and b parameters using the same 43 points and table interpolation.
  Best result: Rp≈4.9268 kΩ, M≈1022.8606, b≈−11.2171 counts, 0.3119168 °C RMSE and
  1.0849 °C maximum residual. The remaining systematic residuals are why this is not
  accepted as the encoding.
- **High-branch manual model:** use the 22 cited high-branch points in the same
  temperature interval. Transform `x = (u_high−b)/65`, then apply the fixed
  `R = 4.7·x/(1024−x)` divider and Appendix A interpolation. With b=16 the result is
  0.2452307 °C RMSE / 0.6099 °C maximum residual; with b=32 it is 0.2517348 °C RMSE.
  A free four-parameter fit hit its bounds and is not treated as evidence.
- **Paired-count transform:** compare 14 high-branch anchors against linear
  interpolation of the low-branch captures, but only where the bracketing observed low
  anchors are at most 64 counts apart. Fit `u_high = a·u_low+b`. The best grid region is
  a≈65, b≈44 (0.0334985 °C RMSE / 0.0700 °C maximum); fixed a=65 gives b=16:
  0.0519785/0.1000 °C and b=32: 0.0375298/0.0769 °C RMSE/max. The b=16 and b=44
  values were evaluated with the same fit logic; the script's verbatim selected-output
  list does not print every quoted row. These are warm/mid in-sample fits, not a
  universal transform; §6 gives the direct cold counterexample.

The parent and the independent report child re-ran the temporary fit scripts on
2026-12-19 and reproduced the quoted metrics. The preserved captures and the methods
above are the evidence; the temporary scripts are not required to interpret the report.
