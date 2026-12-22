# Open hypotheses & unexplained observations

Everything the wire has shown us but we cannot yet call fact. Entries are
ordered by how much they matter to the emulator. Each carries the evidence,
what speaks against it, and the capture or experiment that would settle it.
When an item graduates to fact it moves to
[protocol.md](protocol.md) (wire behavior) or [commands.md](commands.md)
(commands and registers); when one dies, leave the rejection note here so
nobody re-imports it.

## 1. What gates the master's row push — the panel's request rate, or the master's own schedule?

The request *rhythm* the emulator ships (2 ENQ polls, then 2 bare-ACK polls, repeating)
was invented in this repo. It has no capture behind it, no note in the prior
../nibemote, and `sim/vvm300_sim.py` both asserts it and documents it, so the sim
cannot detect its removal. Before that rhythm is designed into anything, we need to
know whether the master cares.

Device capture of the startup phase (emulator, `log_level: 1`, arm switch on):

- 4 request deliveries `40 67 00 00` (ENQ -> frame -> receipt `06` -> close `03`),
  in two bursts of 2, `21:31:46.413`..`.578`
- two bare ACKs at `.445`/`.464` **inside** the request phase — nothing pushed into them
- bare ACK at `.579`, then the master's `0x51` (row 2) 18 ms later; the same shape
  repeats for `0x53` (`.593`) and `0x52` (`.651`), each 13-17 ms after a bare ACK
- the frame/ETX/`03` and receipt-`06` timings match protocol.md exactly

Confirmed by it: the master pushes rows into the panel's own slot (reply byte ->
master frame -> panel receipt `06` -> master close `03`), and it does so at a moment
of its own choosing.

- For "our request rate is not the gate": the master had two free bare-ACK slots
  mid-request-phase and left them unused, then pushed after the 4th request. Its
  readiness tracked its own schedule, not our slots.
- For "a specific count/rhythm is required": those 4 requests are the only sample.
  One sample cannot separate "4 requests are needed" from "the master became ready
  ~120 ms after hearing us", and cannot say whether a push follows an ENQ reply at
  all (no capture shows one; `push_after_enq()` in the sim assumes it does).
- Settle by: vary the announce bound in the task-side scheduler — queue N request
  frames, then answer bare ACK for a back-off window, N ∈ {1,2,4,8} — and confirm rows
  `0x51`-`0x53` arrive for every N. One session of continuous requesting (no back-off)
  also answers whether the master pushes into a slot whose reply was ENQ.
- Shipped today: `ANNOUNCE_BURST`/`ANNOUNCE_BREATH` (nibe_queries.h) drive the 2/2
  rhythm from the task-side scheduler; the pump refills to half the queue. If the
  counters turn out to be unnecessary, the reply byte reduces to "ENQ iff a deliverable
  frame is queued" and the announce phase becomes pure task-side policy with no
  governor.

## 2. The knob event: `[03, placement:u8, 00, 00]` on cmd 0x40 — OWNER RECALL

The physical knob (VÄRMEKURVA FÖRSKJUTNING — heating curve offset) is believed
to ride the same cmd-0x40 event family as the keys, with a knob-specific id
**0x03** (the one never-observed value in the 01..04 key range) and the knob's
absolute **placement as a u8 in data[1]** — where requests/keys carry the
relayed system value.

- For: id 03 is conspicuously missing in otherwise-contiguous key ids; the
  panel must relay the knob mechanically (it is a front-panel input); the
  data[1] slot demonstrably means different things per data[0].
- Against: NO knob rotation was ever captured — the user pressed plus/minus/
  enter during every phase-1/2 capture, never turned the knob. The id and the
  placement coding could both be wrong.
- Settle by: reattach the original display, run a passive capture build
  (profile config with `role: passive`, `active: false`), turn the knob slowly
  across its full travel and back, one detent at a time, recording the frames.
  The frames
  that appear during rotation answer id, direction coding, placement scale,
  and detent count in one pass.
- Shipped today: the `Display knob` number and the :8080 dial emit
  `[03, placement, 00, 00]` per change (placement 127 default, ±12/detent).
  If a capture contradicts, only constants in `nibe_frame.h` /
  `nibe_web.cpp` change.

## 3. cmd-0x40 data[1] = outdoor-temperature-shaped relayed system value

The second data byte of the panel's request AND key frames is not a flag: it
drifted 0x85 -> 0x88 -> 0x89 across evening captures and 0x67 -> 0x68 the next
morning — the same value relayed in both frame types. The old ../nibemote
project's spec labeled it a fixed 0x83 flag; that is disproven.

- For: F2025 0x65 telemetry samples carried 67/68-valued fields on the morning
  capture; the values look like tenths (8.5/8.8/8.9 vs 6.7/6.8).
- Against: live-7's F2025 w0 (outdoor at the pump) read 4.6-5.2 while the panel
  relayed 0x88 (8.8) the same evening — similar shape, not the same source.
  Could be a different sensor (outdoor at the indoor unit), a filtered value,
  or something else entirely.
- Settle by: one multi-hour passive capture correlating the byte against every
  F2025 field (w0 first suspect), or menu navigation on the physical display to
  find which screen shows 8.8/6.7.
- Engine note: `request_byte` defaults 0x88 (the live-9-era value); the
  current config pins 0x67. Long-term the emulator should relay what the
  master most recently sent, if this capture shows the master ever pushes it
  — no evidence yet that it does.

## 4. 0x71 status block, bytes 3-4 = "compressor starts so far"

The 16-byte status block is byte-packed; bytes 7-8 (compressor operating
hours) are display-verified. Bytes 3-4 wander: 40034 -> 40182 over the
live-7 -> Nov-15 window (+148 in ~4.6 days ≈ 1.35/h — plausible cycling for a
November heat load), while all other block cells held constant across weeks.

- For: plausible rate; sits adjacent to the hours field; counts monotonically.
- Against: never display-matched.
- Settle by: read "ANTAL STARTER KOMPRESSOR" on the F2025 service menu and
  compare with the raw u16 at offset 3 (published as the "compressor starts
  (candidate)" sensor).

## 5. Unmapped F2025 fields

- 0x65 words 5 (constant 16384), 6 (large non-thermal blob), 7 (constant
  -32767). Constants suggest flags/scale metadata; w6 could be a bitfield or
  packed counters. Settle by menu walk on the machine comparing readouts to the
  published hex sensors.
- 0x71 bytes 0-2, 5-6, 9-15: several held perfectly constant across two weeks
  (configuration or capacity data); the rest unexamined. The block is
  byte-packed — new fields should be probed at BYTE offsets via the generic
  `f20xx_register` sensor.

## 6. cmd 0x50 row-1 symbol strip bits

Row 1 is a 3-byte bitmap of front-panel symbols. The virtual display and the
`nibe` binary_sensor platform share one table (`nibe_codec.cpp` `SYMBOL_BITS`,
derived by correlating captures with what the panel shows) — nine bit
mappings (eight owner/panel-confirmed, one heuristic), the remaining bits
still `?`. The owner reports `0.7` = compressor running and `0.6`/`0.5` =
fan speed A/B; the speed-selection threshold is pump-model-specific and is not
encoded here. The table's `confirmed` flag records panel/owner observation, not
a machine-confirmed mapping. A menu-driven capture session flipping each
statescreen (heating, hot water, alarm...) would settle the remaining bits.

Observed (2026-11-24, web page during a defrost cycle): **`b2.0` is the defrost
state**. The earlier guesses on `b2.2` ("defrost?") and `b2.0` ("addition
heater?") were wrong. Addition heater I/II/III remain unmapped.

## 7. Node 0x00FA — the RE 10 room unit (identity settled 2026-12-17; temperature path open)

Standalone status report (2026-12-19):
[RE 10 temperature encoding](re10-temperature-encoding.md). It separates proven wire
facts, empirical mappings, approximate models, and open questions; this section remains
the detailed experiment history.

Identity (owner, 2026-12-17): 00FA is the **Nibe RE 10** room unit — the same
display hardware as the panel at a different address, with a wired
temperature sensor and a reduced function set (no clock ownership). This
explains the probe results: panel grammar works at 00FA because the hardware
is the panel's; the reduced function set is why the slot sees no D4 or
keepalive traffic.

Probe result (2026-12-17, `configs/nibemote-roomunit.yaml`, capture
`captures/2026-12-17_00fa-armed.txt`): the display RENDERS at 00FA. Armed
22:10:30, first ENQ granted 1.5 s later, first row 19 ms after that. 240
exchanges, all answered; the master pushed rows 0x50-0x53 (×30/32/31/31) and
0x33 one-shots (×12); the node's plus/minus/knob frames were granted. Row 3
steadied on `Rumstemperatur/Inst.`; row 2 used the format
`-----(<setpoint>).C` — the parenthesized value tracked knob turns
(18.0 → 12.0 → 20.0), the dashes marking the measured-temperature slot our
emulator never fills. Side observation: the master's row-4 clock text froze
at 22:08 for the whole armed window (no D4 answers reached it from any
slot) — panel-owns-clock confirmed; self-heals on re-arm at 00F9.

History (parked 2026-11-14): fa-probe-1 ENQing as 00FA changed the scan
cadence but earned zero grants with payload `40 88` (not the session's 0x67);
probe-fa-2 proved the boot scan is master-boot behavior. A 150 s steady-state
study on 2026-12-17 found 237 unanswered 00FA polls (~0.6 s cadence) and zero
pushes into the silent slot — the old "boot-scan only" note was stale.

Open: the **temperature-report path** — how the RE 10 sends its measured
temperature. Candidates: a node→master frame on ENQ (cmd/data format
unknown), or a 0x72 register read pushed into the slot (none observed in the
4-minute window). Row 2's dashes are the observable: they should fill in once
a temperature frame is accepted. Settle by: temp-report probe at 00FA —
answer polls with candidate temperature frames, watch grants and row 2. If
learned, the emulator could feed a room temperature (e.g. from Home
Assistant) to the VVM300.

**Manual semantics correction (owner, 2026-12-18; authoritative for menu 6.0):**
the first number is **ACTUAL ROOM TEMPERATURE** and the parenthesized number is
the **SETPOINT**. Thus `AF 00 -> 0.0(18.0)` means actual 0.0 C with setpoint
18.0 C, **not zero error**, and `84 00 -> 14.7(18.0)` is an actual temperature
below setpoint, **not a heating brake**. The last two bytes are the
measured-temperature field, a big-endian count whose transfer/bias remains
open; calling it a proven absolute-temperature ADC encoding would overstate
the evidence. Earlier
"error display", "zero-error count" and direct-error control-fit labels are
retracted. Probe B timings remain evidence, but its flow/filter/internal-setpoint
assumptions must be re-evaluated; a different internal control setpoint is only
a hypothesis. Historical captures are unchanged, but their error/brake wording
is superseded by this note.

**Probe results (2026-12-18, phases 2a-2f, captures `captures/2026-12-18_re10-probe-*.txt`):**
the report channel is **cmd 0x40 (the event channel), id 0x05**, data
`[05, <relay 0x67>, b2, b3]`. Two delivery paths both work: in-window answer to
the master's event-driven 0x33 push (ENQ -> grant -> frame; every answer
transport-ACKed, none refused), and **volunteered on granted polls**
(`temp_probe_volunteer`, period-gated, no key presses — phase 2e). A cmd-0x33
echo answer (mirroring the F2025's 0x65 grammar) is ACKed but semantically
ignored — all dashes (phase 2c). The 0x33 push itself is event-driven (follows
our cmd-0x40 key frames +0.2-0.4 s; never periodic, absent while the slot is
silent).

Display model (phase 2e, fits all 44 room repaints with 0 conflicts over two
sweep rotations): the master repaints the current screen every ~6.8 s and
**stays on the last screen** (no auto-return; it processes one key per ~7 s
cycle — Plus navigates UP, Minus DOWN, the knob moves the setpoint). Each
room-screen repaint at time T renders the decode of the latest report frame
before **T - 6.8 s** (one cycle lag, sample-and-hold).

Decode (phase 2e mapping, deterministic across rotations): the master reads
answer data[2..3] as a **big-endian u16 count u** associated with the rendered
actual temperature. An **NTC thermistor divider fit** was proposed —
R = Rf·u/(65535-u), 1/T = a + b·ln(u/(65535-u)), least-squares B = 1/b ≈ 3928 K,
Rf/R25 ≈ 1.49 (T25 = 25 C); worst residual 0.8 C (Steinhart-Hart 0.5 C). This
is a candidate transfer, not a proven global decode. In that fit, large count
= large R = cold. Empirical mapping:
`9C FF`->+6.5, `A0 00`->+5.6, `B4 00`->-1.3, `C2 01`->-6.2, `C8 00`->-9.0,
`CE FF`->-11.6, `D7 00`->-14.9, `DC 00`->-17.6, `F0 00`->-31.1,
`FF 00`->-67.8, `FF 01`->-67.9, `FF FF`->-80.0 (clamp; R=inf); dashes for
`00 00`, `04 01`, `2C 01`, `64 00`, `80 00`, `80 01`, `80 FF`.

**Historical high-branch boundary claim (phases 2f/2g/2g-restore; superseded as a global rule by phase 2p on 2026-12-19; captures
`captures/2026-12-18_re10-probe-2f-boundary-sweep.txt`,
`...-2g-paren21-boundary.txt`, `...-2g-restore-boundary-pinned.txt`): the master
renders the measured slot **iff u >= 0x8400 (33792)** — u* = 0x8400 exactly,
dashes for u <= 0x83FF (all three reachable 0x83-column probes — `83 00`,
`83 FF`, `83 01` — dash; `84 00` -> +14.7 and `84 FF` -> +14.4 display). In BE
s16 terms: displays iff s16 <= -31744 (-0x7C00). Cutoff ≈ +14.4..+14.7 C
depending on low-byte column. **FIXED in count space — NOT paren-relative**:
phase 2g moved the paren 18.0 -> 21.5 (request_byte 0x67 -> 0x97, owner-approved
test) and the boundary did not move on either byte column over two full sweep
rotations (the whole 0x6E00..0x8200 range still dashed, which a paren-relative
cutoff at ~paren-3.2 would have lifted to displaying from u~0x7870 up).
Dense mapping (00 column): `84 00`->+14.7, `86 00`->+14.1, `88 00`->+13.4,
`8A 00`->+12.6, `8C 00`->+11.9, `8E 00`->+11.1, `90 00`->+10.3,
`92 00`->+9.5, `94 00`->+9.0, `96 00`->+8.5, `98 00`->+8.0, `9A 00`->+7.4,
`9C 00`->+6.8, `9E 00`->+6.2, `A0 00`->+5.6. FF column (new in 2g):
`84 FF`->+14.4, `86 FF`->+13.7, `88 FF`->+13.0, `8A FF`->+12.3,
`8C FF`->+11.5, `8E FF`->+10.7, `90 FF`->+9.9, `92 FF`->+9.3 (~0.3-0.4 below
the 00 column). Anchors re-verified identical at paren 21.5: `B4 00`->-1.3,
`C8 00`->-9.0, `D7 00`->-14.9, `CE FF`->-11.6, `FF 00`->-67.8, `00 00` and
`2C 01`->dashes. Open: whether the cutoff is a fixed table limit or relative
to an internal setpoint our 00FA data[1] does not move (00FA reduced function
set); and the warm-region behavior — under the NTC fit a real 20-22 C room maps
to count ~0x7500, inside the dashes region, so either the fit is wrong outside
the displayed range or the real RE 10 reports room temperature on a different
channel. Settle by: sniff the real RE 10 at a known room temperature.
These are retained as high-branch historical observations only; phase 2p
found a separate low-count rendering branch and therefore disproved the
above `iff u >= 0x8400` rule as a description of the whole field.

**PAREN MODEL (discovered 2026-12-18 ~13:05, phase 2g-pre; capture
`captures/2026-12-18_re10-probe-2g-pre-paren-model.txt`)**: the parenthesized
value on the room screen is not an independent setpoint readout — it tracks
**data[1] of our own cmd-0x40 frames**:

    paren = 18.0 + (data[1] - 0x67) / 12   [°C]

 Exact at four independent points across two days: data[1]=31 -> 12.0,
 55 -> 14.0, 103 (0x67) -> 18.0, 127 -> 20.0 (12-17 knob frames carried the
 placement in data[1]; key frames carried 0x67 and the paren stayed 18.0;
 12-17's final frame data[1]=127 left the paren at 20.0, which is what phase 2a
 found pre-session at 11:15:10 before our first report moved it to 18.0).
 One outlier: data[1]=139 attributed -> predicted 21.0, observed 20.5
 (weakest burst-timing attribution). 12 units = 1.0 °C = exactly one knob
 detent on the web dial. **Phase 2g confirmed it live and reversibly**:
 request_byte 0x67 -> 0x97 moved the paren 18.0 -> **21.5** at the first
 post-arming repaints (22.0 predicted at exactly 1/12; 21.5 observed — slope
 ~1/12-1/12.6 °C per unit with 0.5 °C display quantization), and restoring
 0x67 returned it to 18.0. Owner confirms (2026-12-18): on the room unit the knob
 sets the room temp setpoint (like the panel's heating-curve adjustment), and
 18.0 is the correct baseline — consistent with data[1] being the setpoint
 relay (hypotheses §3's "outdoor-temperature-shaped" reading is weak: the
 pump's own outdoor sensor read 4.6-5.2 C while the panel relayed 0x88=8.8).
 **Consequence**: with the 00F9 panel down, our frames are the master's only
 data[1] source — the emulator commands/renders "18.0" whenever armed. To hold
 the paren at a test value during the report stream, the reports themselves
 must carry the byte (request_byte), because the master samples the LATEST
 cmd-0x40 frame at each ~6.9 s cycle and the 5 s volunteer reports overwrite
 single knob frames before sampling (verified near-miss: the 13:00:04.419 knob
 frame lost the 13:00:07.83 sample to a report by 0.13 s — which is why both
 of today's knob frames, 183 off-grid and 139 on-grid, were ACKed but ignored).

**Phase 2h (2026-12-18, owner-approved downward paren swing; capture
`captures/2026-12-18_re10-probe-2h-paren12-boundary.txt`)**: request_byte 0x20
rendered paren 12.5, and the boundary did not move — 83 FF dashes, 84 00 ->
+14.7, 84 FF -> +14.4, and the whole discriminator range 86 00..9A 00
(+14.1..+7.4) displayed IDENTICALLY to the paren-18/21.5 mappings, including
values far ABOVE the paren. Across paren 12.5/18.0/21.5 (a 9-degree span) the
dash rule never referenced the paren: no demand-style "display only when room
< setpoint - h" rule exists. Zero-crossing mapped: AE 00 -> +0.4, AF 00 ->
0.0, AF 01 -> 0.0, B0 00 -> -0.2, B4 00 -> -1.3 — the decode crosses 0.0 at
count ~0xAF80-0xB000.

**Owner hypothesis (historical — RETRACTED by the manual semantics check):**
the RE 10 was once hypothesized to send temperature error rather than absolute
room temperature, based on the fixed displayed range, the fixed count boundary,
and menu 6.1/6.2. The owner's manual check subsequently established that menu
6.0's first number is actual room temperature and the parenthesis is setpoint.
Therefore the error-range reasoning, "zero-error count" labels, and any
reproduction formula based on them are not accepted. This paragraph is retained
only to explain the experiment history; use the manual semantics correction
above for current interpretation.

**Phase 2i-probeB (2026-12-18, owner-approved control test; capture
`captures/2026-12-18_re10-probe-2i-probeB-gradminuter.txt`) — CONTROL RESPONSE,
INTERPRETATION OPEN.** Owner enabled shunt 1 in menu 6.2; menu 6.1
"Rumskompensering" = 1.0. Owner's proposed formula was gradminuter (GM) +=
(forward - curve)*dt + (room unit temp - room setpoint)*dt. Counts set from HA:
84 00 (displayed 14.7 actual) 14:56-15:07, AF 00 (displayed 0.0 actual)
15:07-15:21, D7 00 (displayed -14.9 actual) briefly. Owner read menu 2.0
Framledningstemp = 43.8(55.0), giving an estimated flow term of -11.2 GM/min.
GM timeline: flat -48 for ~4.5 min after 84 00 start, then rising ~+2/min
(15:01-15:07); after the AF 00 switch an immediate -18 step then falling
~-13.8/min avg, decelerating (-20 -> -8/min) as forward temp climbed toward
curve 55.0.

**The earlier direct-error fit is RETRACTED.** Under the manual semantics,
AF 00 is actual 0.0 C against displayed setpoint 18.0 C, not zero error. These
observations do not identify the control law: the flow term came from one
reading, filter dynamics were not measured, and the internal control setpoint
may differ from the displayed paren. Re-fit only with time-synchronized
forward/curve/GM data and a known internal setpoint. A different internal
setpoint is a hypothesis, not a confirmed reconciliation.

Open for the permanent emulator: raw-count mode (the HA temp number only
reaches counts with low byte 00/01/02/03/FE/FF), what the master holds when
the slot goes silent (last actual/report value, so boot-neutral matters), and
answering 0x33 pushes in-window (key-elicited, ~0.3-3.7 s after a key).

**Menu model discovered (phase 2h, display-only)**: row 4's first field is the
menu index — 6.0 Rumstemperatur/Inst., 6.1 Rumskompensering, 5.0 Värmepump,
4.0 Utetemperatur, 2.0 Framledningstemp., 1.0 Varmvattentemperatur, 8.0 Övriga
inställningar, 7.0 Klocka. Enter (cmd 0x40 id 0x04) opens submenus: on 6.0 it
opened 6.1 "Rumskompensering" (value 1.0); Enter again entered edit mode
(row 2 gains an `@` cursor); Enter again exited, value unchanged. Key frames
(ids 0x01/0x02/0x04) ARE processed despite the 5 s report stream (queued
events), unlike knob frames (id 0x03, latest-wins state). SAFETY: the master
accepts value edits on heating parameters (room compensation) from the 00FA
slot — plus/minus while in edit mode would change them; do not press value
keys on settings screens without owner approval. Master UI left parked on
6.1 (view mode, value unchanged).

**Phase 2j (2026-12-18, literal absolute-18 display test; capture
`captures/2026-12-18_re10-probe-2j-absolute18.txt`):** owner required the first
number to read literally 18.0 with the setpoint paren held at 18.0; HA Vardagsrum
was 17.69 C. `AF 00` rendered **`0.0(18.0)`**, which under the manual means
actual 0.0 C with setpoint 18.0 C — not zero error. The earlier claim that this
proved error rendering is retracted. ID 0x06 with count `79 00` (NTC fit about
18.17 C) rendered dashes. A knob id-0x03 placement-0x67 frame timed between
continuing `84 00` baseline reports caused one dashed repaint, then 14.7(18.0);
no internal-setpoint+error reconstruction was observed, but that negative result
does not override the manual's display semantics.

**Phase 2k (2026-12-18, short ID sweep and mode restoration; capture
`captures/2026-12-18_re10-probe-2k-id-sweep-mode-restore.txt`):** ID 0x07 with
`79 00` rendered dashes. ID 0x08 was NOT inert: its first frame opened menu 10
Driftläge at Auto(Vinter), and repeated frames cycled Auto(Vinter) -> Sommar ->
Vår/Höst -> Auto(Vinter) -> Sommar, an unintended operating-mode change. The sweep
was stopped immediately; IDs 0x09/0x0A were not tested. Owner confirmed Auto(Vinter)
as the original mode. Two carefully timed single ID-0x08 frames restored Sommar ->
Vår/Höst -> Auto(Vinter), and known Minus/Plus keys returned the UI to 6.0 without
value edits. Final state: ID 0x05 / `84 00` baseline flowing, 14.7(18.0) on the room
screen, compressor off. **Safety rule: never sweep unknown cmd-0x40 IDs on the live
heating bus; ID 0x08 is an operating-mode control.** No tested channel provides a
literal 18.0 measured-slot rendering; further work needs a specific new hypothesis,
not another blind ID sweep.

**Phase 2l (2026-12-18, empirical knob-code proof; capture
`captures/2026-12-18_re10-knob-paren-proof.txt`):** a single `03 5B` knob frame
was ACKed but left the paren at 18.0, inconclusive because latest-wins report/
sampling competition can hide one frame. Short bursts of absolute placements while
the ID-0x05 baseline reports continued gave repeatable results: `0x5A/0x5B` -> paren **17.0**,
`0x4F/0x50` -> paren **16.0**, and `0x67` -> **18.0**. When each burst stopped, the
ID-0x05 reports restored 18.0 and the measured value. This proves that the RE 10
uses the display's knob key-code **0x03**, with placement in `data[1]`, to change
the parenthesized setpoint rendering. It does NOT prove a heating-control/GM
effect: the compressor ran throughout and GM was not read. Use short placement
bursts rather than single frames for further display tests, and restore `0x67`.

**Phase 2m (2026-12-18, third/fourth-byte coarse sweep; capture
`captures/2026-12-18_re10-third-fourth-byte-sweep.txt`):** second-byte pilots
`05 00 84 00` -> 14.7(**10.0**) and `05 10 84 00` -> 14.7(**11.0**) confirmed
that the second byte drives the paren even inside key-code 0x05. With that byte
fixed at 0x67, 32 third/fourth-byte candidates all reached the wire and all
restorations passed. The last two bytes are a big-endian count
`u=(third<<8)|fourth`: third 0x80 dashed, 0x90 -> 10.3, 0xA0 -> 5.6,
0xB0 -> -0.2, 0xC0 -> -5.4, 0xD0 -> -12.0, 0xE0 -> -20.6, 0xF0 -> -31.1.
With third fixed at 0x84, fourth 0x00-0x40 -> 14.7, 0x50-0x80 -> 14.6,
0x90-0xD0 -> 14.5, 0xE0-0xF0 -> 14.4. Interleaved baseline 14.7 repaints were
sample-hold artifacts. Fast A-00 captured only baseline and remains inconclusive;
the earlier child A-00 run captured dashes. No GM/control effect was measured.

**Phase 2n (2026-12-18, fine 0x80-0x90 sweep and ADC comparison; historical high-branch observation, superseded as a global boundary by phase 2p; capture
`captures/2026-12-18_re10-fine-80-90-adc.txt`):** 0x80-0x83 dashed; 0x84 was
the first rendered point at 14.7, independently re-pinning the 0x8400 boundary.
Then 0x85 -> 14.4, 0x86 -> 14.1, 0x87 -> 13.7, 0x88 -> 13.4; 0x89 captured only
baseline and is inconclusive; 0x8A -> 12.6, 0x8B -> 12.3, 0x8C -> 11.9,
0x8D -> 11.5, 0x8E -> 11.1, 0x8F -> 10.7, 0x90 -> 10.3. All 17 restorations
passed. A local linear fit over the 12 rendered points is
`T = 63.511146937 - 0.001441408049*u` (slope -0.369 C per 0x100), with RMSE
0.054 C and max residual 0.103 C; the existing NTC fit has RMSE 0.180 C and max
residual 0.293 C on the same points. **Open:** a local linear ADC transfer fits
this narrow interval better, but a global ADC model or any bias near 0xEF is not
proven. NTC and piecewise ADC/bias models remain candidates. Settle with a fine
sweep around 0xEF and independent known temperatures, not extrapolation alone.

**Phase 2o (2026-12-18, fourth-byte sweep at third 0x80; capture
`captures/2026-12-18_re10-fourth-80-boundary.txt`):** with second byte fixed at
0x67 and third at 0x80, every fourth-byte candidate 0x00-0xF0 in 0x10 steps
produced dashes; all 16 expected payloads reached the wire and all restorations
passed. The counts span 0x8000-0x80F0, entirely below 0x8400. Intermittent 14.7
values were interleaved baseline/sample-hold repaints, not candidate responses.
At the time this supported a high-branch 16-bit validity threshold rather than
a gradual numeric transition around 0x80: below threshold the result was dashes,
while above it (third 0x84 in phase 2m) increasing fourth lowered the value from
14.7 toward 14.4. Phase 2p subsequently found the low-count branch, so this is
not a full-field threshold. Global ADC/bias behavior near 0xEF remains open; no
GM effect was measured.

**Phase 2p (2026-12-19, low-count regions and the EF island; captures
`captures/2026-12-19_re10-low-regions-ef-island.txt`,
`captures/2026-12-19_re10-fourth-70-region.txt`, and
`captures/2026-12-19_re10-ef-neighborhood.txt`):** with the second byte held at
0x67, the last two bytes were swept as the big-endian word `u`. A second,
low-count rendering branch was found: `00 EF -> 43.0`, `00 F0 -> 42.9`,
`01 EF -> 16.7`, and `01 F0 -> 16.6`; the first `00 EF` repeat captured only
baseline and is inconclusive. Tested `10 00` through `60 FF`, `70 EF`, `7F xx`,
`80 EF`, and `83 EF` rendered dashes (with intermittent baseline repaints), so
the old high-branch `u >= 0x8400` rule is not global. All 16 candidates in the
third-byte-0x70/fourth-byte sweep rendered dashes and restored successfully.
The low branch is monotonic in the sampled points, for example `00 E0 -> 45.2`,
`01 00 -> 40.4`, `01 80 -> 26.7`, `02 00 -> 15.4`, `03 00 -> -6.7`, and
`03 EF -> -79.0`.

**Phase 2q (2026-12-19, exact 18.0 anchor and table/midpoint checks; captures
`captures/2026-12-19_re10-ef-fine-18c.txt`,
`captures/2026-12-19_re10-island-curve.txt`, and
`captures/2026-12-19_re10-table-midpoints.txt`):** `05 67 01 DE` rendered
**18.0(18.0)** in five separate runs. Adjacent counts were `01 DC`/`01 DD ->
18.1`, `01 DF`/`01 E0 -> 17.9`, and `01 E2 -> 17.7`; `01 D0 -> 19.0`. The
second byte remained the independent setpoint control. Midpoints included
`01 10 -> 38.5`, `01 30 -> 35.0`, `01 50 -> 31.2`, `01 70 -> 28.0`,
`01 90 -> 25.2`, `01 B0 -> 22.1`, `02 10 -> 14.0`, and `02 30 -> 11.0`.
A piecewise-linear fit with 16-count knots can approximate the earlier sparse
samples within display rounding, but the later fine edge points show curvature
inside the last interval; neither 16- nor 32-count interpolation nor a direct
per-count firmware table is proven. Simple affine, logarithmic, direct
half-float, and single beta-divider formulas did not explain both branches.
The public F1226 reference at
`https://github.com/tumik/nibe-internal-bus/pull/3` documents a 1024-entry NTC
lookup for its ADC slots; its table values and byte order are not a calibration
for this VVM 300/RE 10 field.

**Phase 2r (2026-12-19, range edges and practical reference; captures
`captures/2026-12-19_re10-range-edges.txt` and
`captures/2026-12-19_re10-practical-ha-18c.txt`):** all 15 range-edge candidates
completed with wire verification and successful restoration. The low branch
ended exactly at `03 EF -> -79.0`; `03 F0` and `03 F8` rendered dashes. Other
edge results were `00 00` dashes, `00 40 -> 79.5`, `00 80 -> 63.2`,
`00 C0 -> 49.7`, `00 D0 -> 47.5`, `00 E0 -> 45.2`, `03 D0 -> -39.4`,
`03 E0 -> -49.9`, `03 E8 -> -60.7`, `03 EC -> -69.5`, and `03 EE -> -75.5`.
The closing `01 DE` control again rendered 18.0(18.0). In a separate practical
check, `01 DC` rendered 18.1(18.0), consistent with the empirical map for the
HA reference `sensor.vardagsrum_temperature=18.13 C`; that HA value was last
reported at 09:26:56 +01:00 and is therefore a timestamped consistency check,
not a live room-temperature measurement. Every run restored
`05 67 84 00 -> 14.7(18.0)` on menu 6.0.

**Phase 2s (2026-12-19, targeted warm/cold edges; capture
`captures/2026-12-19_re10-targeted-edges.txt`):** all 11 candidates completed
with wire verification and successful restoration. `00 01` produced only the
baseline row in its candidate window, so that run is inconclusive rather than
proof of dashes. The warm branch continued through `00 20 -> 86.9`,
`00 30 -> 83.3`, `00 38 -> 81.4`, `00 3C -> 80.5`, `00 3E -> 80.0`, and
`00 3F -> 79.8`; together with the earlier `00 40 -> 79.5`, this rules out a
hard validity edge at `0x40`. Cold-tail points were `03 D8 -> -43.6`,
`03 DC -> -46.4`, and `03 E4 -> -54.5`. The closing `01 DE` control again
rendered 18.0(18.0), and every run restored `05 67 84 00 -> 14.7(18.0)` on
menu 6.0. The capture header records compressor running / fan B / heating
active during this run; causality is unassigned.

**Phase 2t (2026-12-19, warm/shift/ID-0x06 follow-up; capture
`captures/2026-12-19_re10-followup.txt`):** the final resume exited 0. The
latest summary row for each of the 15 unique candidates has status `ok`, the
expected wire payload observed, and `restored=true`. Two earlier `85 DE`
attempts were intentionally stopped when the compressor state changed; both
restored baseline, their raw logs are retained, and the final clean repeat
completed. Warm results were `00 01`/`00 02`/`00 04`/`00 08` dashes, `00 10`
baseline-only (inconclusive), `00 18 -> 88.7`, and `00 20 -> 86.9` (repeat).
Shift-variant results were `81 DE` dashes, `84 DE -> 14.4`, `85 DE -> 14.1`,
and `FF DE -> -78.1`. These did not collapse to the low-branch `01 DE -> 18.0`
response, so a simple ignored-high-bit/shift-collapse explanation is not
supported. The final closing `05 67 01 DE` control rendered 18.0(18.0), and
the emulator finished at `05 67 84 00 -> 14.7(18.0)` on menu 6.0. The owner
approved normal compressor on/off cycling for the final resume; the final
snapshot was compressor running / fan B / heating active, with causality
unassigned.

**ID 0x06 result (same capture):** `06 67 01 DE -> 18.0(18.0)`,
`06 67 BB 00 -> -3.5(18.0)`, and `06 67 B4 00 -> -1.3(18.0)`, each wire-
confirmed and followed by successful baseline restoration. The RMU40-inspired
little-endian-tenths predictions that `BB 00` or `B4 00` would mean 18 C are
therefore falsified for this slot. ID 0x06 matches the earlier ID-0x05 display
response at `01 DE` and `B4 00`; `BB 00` is consistent with the high branch but
had no direct ID-0x05 control in this run. This is evidence against a separate
little-endian absolute-temperature format on ID 0x06, not proof that ID 0x06 is
an alias or that the field is/is not compensation.

**Phase 2u (2026-12-19, direct paired counts; capture
`captures/2026-12-19_re10-paired-counts.txt`):** all six candidates completed
with expected wire payloads observed and successful restoration; the owner
approved normal compressor cycling, and the final snapshot was compressor off
at the restored `05 67 84 00 -> 14.7(18.0)` baseline. `02 08` rendered only the
baseline-valued 14.7(18.0), so that pair is ambiguous. The distinct direct
pairs were `02 10 -> 14.0` versus `86 00 -> 14.1`, and `02 E0 -> -3.5` versus
ID-0x05 `BB 00 -> -3.5`. The latter supplies the missing direct ID-0x05 control
and also matches the earlier ID-0x06 `BB 00 -> -3.5`; ID 0x06 now matches
ID 0x05 at all three tested counts (`01 DE`, `B4 00`, and `BB 00`). The closing
`01 DE -> 18.0` control passed.

The exact constant-offset rule `u_high = (u_low + 8) << 6` is falsified:
`02 E0`/`BB 00` would require offset 12 and matches exactly, while
`02 10`/`86 00` uses offset 8 and differs by 0.1 C. A less restrictive fit
`u_high = a·u_low + b` over 14 high-branch anchors whose low equivalents lie
inside densely sampled intervals strongly favors `a ≈ 65` and fits within the
0.1 C display resolution, but does not identify a unique offset: `b = 32` gives
RMSE 0.038 C/max 0.077 C, while the full-scale-aligned candidate `b = 16` gives
RMSE 0.052 C/max 0.100 C. This supports a shared scaled-count candidate in the
warm/mid range; it is not a proven universal transform, and the shared
full-range thermistor fit still fails.

**Phase 2v (2026-12-19, fine offset and cold pairs; capture
`captures/2026-12-19_re10-fine-pairs.txt`):** all seven candidates completed
with expected wire payloads observed and successful restoration; the final
snapshot was compressor off at the restored baseline. The warm reference
`02 10 -> 14.0` repeated, while `86 20`, `86 30`, and `86 40` all rendered
14.0; the earlier `86 00 -> 14.1` is clearly different. Thus offsets 16, 32,
and 48 in `u_high = 65·u_low + b` are indistinguishable at this display
resolution, and the exact offset remains bounded rather than identified. In
the cold check, `03 E0 -> -49.9` while the scale-65/offset-32 candidate
`FC 00 -> -49.5`: a 0.4 C mismatch. The closing `01 DE -> 18.0` control passed.

**Phase 2w (2026-12-19, primary manual and hardware-model check):** the full
VVM 300 manual, PDF page 52
(`https://www.manualslib.com/manual/1162885/Nibe-Nibe-Vvm-300.html?page=52`),
contains 23 temperature/resistance/voltage rows from -40 to 70 C. The same
table appears in the SMO 10 manual, PDF page 61
(`https://www.manualslib.com/manual/1160659/Nibe-Smo-10.html?page=61`).
Its resistance/voltage pairs fit `V = 5·R/(R+4.7)` with 0.0050 V RMSE and
0.0143 V maximum residual (R in kΩ). Using that divider as
`R = 4.7·u/(1024-u)` and interpolating the manual resistance table gives
`01 DE -> 18.10 C` against the observed 18.0 C, but also `02 00 -> 15.05`
against 15.4, `02 10 -> 13.84` against 14.0, and `00 80 -> 60.71` against
63.2. Over 43 low-branch points from -35 to 65 C the RMSE is 0.421 C; a free
divider/offset fit improves this only to 0.312 C and retains systematic
residuals. Applying the scale-65 transform to 22 high-branch points with
`b=16`, 4.7 kΩ and 1024 counts gives 0.245 C RMSE, still not an exact decode.
The manual table is therefore useful hardware evidence, not proof of the RE
10 field's transfer function.

The SMO 10 manual also settles the menu semantics: PDF page 46
(`https://www.manualslib.com/manual/1160659/Nibe-Smo-10.html?page=46`) says
menu 6.0 shows current room temperature with desired temperature in brackets;
PDF page 51
(`https://www.manualslib.com/manual/1160659/Nibe-Smo-10.html?page=51`) defines
menu 6.1 as a factor multiplied by the room-temperature deviation to correct
**calculated supply temperature** (0..10, factory 1.0), menu 6.2 as the
affected shunt system, and menu 6.3 as the 10..30 C setpoint. Menu 6.1 is not
a correction to the measured room value. The RE 10 manual pages 3 and 6
(`https://www.manualslib.com/manual/1410015/Nibe-Re-10.html?page=3` and
`https://www.manualslib.com/manual/1410015/Nibe-Re-10.html?page=6`) confirm
the integrated, extendable room sensor but provide no wire encoding or
sensor-specific table.

**Current open question:** the field layout and direct ID-0x05/0x06 mappings
are proven, and both the scale-near-65 transform and the manual sensor model
are useful approximations. Neither is an exact universal decode: the fine
cold pair differs by 0.4 C, and the manual model retains systematic residuals.
The exact offset, full-range low-count-to-temperature transfer, validity
edges, and absolute-temperature-versus-compensation semantics remain open.
More sparse display-only fits will not prove the exact constants; that needs
RE 10-specific firmware/source evidence or a capture from a real RE 10 at
independent known temperatures. No further ID probing is authorized (including
ID 0x07); ID 0x08 is a known operating-mode control.

**Practical inverse (owner-directed):** the owner subsequently scoped the immediate goal to a
working temperature-to-count converter using only the lower branch. `re10_count_from_tenths()`
and `re10_encode_report()` in `components/nibe/nibe_codec.cpp` implement rounded linear
interpolation over a 368-point capture-derived lookup, with big-endian output, a −79.0..88.7 C
input range, lowest-count selection for duplicate displayed temperatures, and report
suppression outside that range. The table combines 327 stable rows from the continuous
2026-12-20 sweep (`captures/2026-12-20_re10-count-sweep-0018-03fa.tsv`) with 41 non-shared
earlier anchors; dashed rows and the unstable 0x0168 sample are excluded. In a 65-point
held-out check, count RMSE was 0.4114 with maximum error 1 (old 63-point table: 8.4115 and 27),
and temperature RMSE was 0.0262 C with maximum error 0.1 C (old: 1.3062 C and 4.5 C). Both
report paths use this shared encoder. The final `configs/nibemote-roomunit.yaml` path fixes cmd 0x40
and ID 0x05 for periodic reports, starts the existing HA temperature entity at 18.0 C with
setpoint byte 0x67, and removes the raw ID/command entities and sweep global. Explicit
`key_controls: true` exposes the captured menu keys and a staging knob limited to 0x5A..0x67
(17.0..18.0 C); at phase 2x the web page was passive. The report setpoint is the shared
latest-wins `data[1]` source for room-unit content requests, keys, knob frames and reports, so a
menu key cannot reintroduce a stale setpoint. A real temperature or setpoint version change
bypasses the 5 s wait at the next scheduling opportunity; duplicate setpoint writes do not.
Otherwise the report repeats every 5 s. Report paths are valid only for an emulator at 0x00FA, and the
always-off-at-boot arm switch still gates all TX. This remains an empirical working
approximation and does not close the exact-encoding question above.

**Phase 2x (2026-12-20, control opt-in live test; capture
`captures/2026-12-20_re10-control-optin-test.txt`):** the flashed room-unit profile booted
unarmed with `tx=0`; an unarmed HA temperature change produced no 00FA exchange. Armed reports
passed 18.1 C -> `05 67 01 DC` -> `18.1(18.0)` and restoration 18.0 C -> `05 67 01 DE` ->
`18.0(18.0)`. Knob 0x5A sent `03 5A 01 DE` followed immediately by `05 5A 01 DE`, rendering
`18.0(17.0)` without the dashed measured slot caused by panel-style `00 00`; a duplicate knob
write emitted no second ID-0x03 frame and did not bypass the report period. Enter/Plus/Minus and
re-announce all carried the active 0x5A byte (`04/01/02/40 5A 00 00`), proving that menu and
content traffic no longer restores a stale setpoint.

Menu Enter opened 6.1 in view mode. Minus cycled 6.1 -> 6.4 -> 6.2 -> 6.1; Plus moved
6.4 -> 6.1 and 6.1 -> 6.2. No `@` edit cursor appeared and no setting changed. These keys
navigate the current sibling level; no parent/back-to-6.0 action is proven. Re-announce kept the
current screen. A same-image reboot returned menu 6.0 and the configured 0x67/18.0 C baseline.
Its first repaints included the previous 17.0 setpoint and one dashed frame before stable
`18.0(18.0)`, confirming the residual latest-wins transient. Key-triggered repaints arrived
0.1-0.5 s after the key in this run, so the earlier ~7 s key-cycle model is not a fixed timing
rule. Final HA state was switch ON, temperature 18.0 C, knob 103, menu 6.0, `18.0(18.0)`.

**Shared web UI follow-up (2026-12-21, live verified; capture
`captures/2026-12-21_re10-shared-web-controls.txt`):** the panel and RE 10 have identical display
hardware but different firmware. Both render the same web button bank when key controls are
enabled. The selected profile supplies knob semantics rather than hiding the bank: panel placement
remains 0..255 centered at 127, while the RE 10 staging knob remains a room-setpoint control
limited to 90..103 and centered at 103. Live web knob steps were 103 -> 91 -> 90, a duplicate left
at 90 emitted no frame, and right steps restored 90 -> 102 -> 103; every real change preserved
measured count 01 DE. Web Enter/Minus/Plus also passed in view mode. A reboot did not restore 6.0
from 6.1. With owner approval, one fixed `08 67 79 00` frame opened menu 10 at Auto(Vinter),
Enter returned to menu 1.0, and view-mode Plus navigated 1.0 -> 2.0 -> 4.0 -> 5.0 -> 6.0 without
an observed mode change. The temporary fixed action was reverted and the final image reflashed.
Final HA state was switch ON, temperature 18.0 C, knob 103, menu 6.0, `18.0(18.0)`. Raw-frame
and register/menu-state experiments remain separately gated.

## 8. The `05 <reg>` register space (0x72 read / 0x76 write)

Master reads/writes `05 <reg>` on the display, relay AND F2025 slots with
different per-node values (0x40/0x41/0x42 on display+relay; 0x11/0x28/0x1F on
F2025). Looks like a bus-wide register mirror with per-node cells. Nothing
about the register semantics or the panel's values is decoded. A capture
session changing one VVM300 setting at a time would map registers to menu
parameters — the clean path to a future parameter-write feature.

Observed on the wire: register traffic is **master-initiated**. The master asks
`72 05 <reg>` (len 2) and the addressed node answers in the same window by ENQing:

- the display answers `72 05 <reg> <val>` (len 3) — `0x40=06, 0x41=00, 0x42=00`;
- the F2025 answers a single value byte (len 1) — register `0x11` read
  `00/03/04/11/14` across captures.

No node was seen initiating a read or a write. Tested on the device (2026-11-24):
the panel sent `72 05 11` and `72 05 40`; the master receipt-ACKed both and sent
nothing else — no answer frame, NAK or ETX. The master does not serve register
reads, so the panel cannot read the master's registers.

Consequences: the values are obtainable by capturing the master's own reads (the
passive pairing attributes each answer to the register the master asked the polled
node for). At startup the master sweeps the panel's block `0x40`-`0xBF` (128 reads,
one per exchange); the real display answers every one and the values are constant
across captures (see commands.md). nibemote now answers that sweep from the captured
table, in-window: ENQ in the receipt slot, the frame on the grant. Its own probe
requests remain inert.

## 9. Idle-slot keepalive 0xFF purpose

Shape is verified (empty push, ~11/s in idle, receipt-ACKed like all pushes)
but the *purpose* is unproven — liveness ping, display-side state poke, or
frame-budget filler. Harmless to receipt-ACK and ignore.

## 10. Relay board traffic (0x55 / 0x45)

0x55 values evolve (2-byte control/state pairs); 0x45 `01` is one of the only
two unprompted event types ever observed bus-wide. Untested whether 0x45
edges correlate with F2025 compressor starts — same-capture correlation with
the 0x65 hot-gas word would answer it in one pass.

## 11. Accessory slot 0x00F1 traffic (0xA1 etc.)

0xA1 one-byte payloads increment like a percentage or step setting, pushed
~90x in the steady-state window, never answered. No hypothesis beyond
"control/status". Correlate against telemetry for a first guess.

## 12. One-shot commands (0x32/0x33/0x35/0x63, 0xC4/0xC5, 0xEE, 0x22, 0xAE/0xAF/0xA3)

Observed shapes only. 0x22 to the F2025 is verified to be the master's
boot-time link check *by context* (not content); 0xEE draws an empty query and
`00 78` answer on the F2025 slot; the rest are boot/menu-window one-shots.
Passive captures around deliberate state changes (hot water tap, thermostat
bump) would attribute them.

The panel can also *send* 0x32 (empty) as a query — the "Query master state
(0x32)" button. Only the master->panel direction has been observed, so the
master's answer, ETX or silence is the experiment; the frame and tx logs show it.

**Result (device, 2026-11-24):** the panel sent `32 00 F9 01 00 CA`; the master
receipt-ACKed it and sent nothing else — no answer frame, NAK or ETX. That fits
the master->panel captures: the master pushes `32 00` about every 60 s and the
real panel answers with its receipt ACK only. So 0x32 is a one-way notification in
the master->panel direction, and the panel-sent direction has no observable
answer. It is not a query channel to the master.

**0x33 timeline (2026-12-17, capture `captures/2026-12-17_00fa-armed.txt`):**
all 15 observed 0x33 frames (3 at 00F9 in the boot captures, 12 at 00FA while
armed) are master->node, empty payload, receipt-ACKed, never answered; no
node->master 0x33 has ever been seen. In the armed window each 0x33 follows a
node input frame (key/knob/content-request) — +0.2-0.4 s inside the same
repaint cycle or at the end of the next one (+3-4 s) — and 0x33 stops entirely
when node input stops, while row repaints continue for 2 more minutes. At 00F9
it appears only in boot/menu windows (right after `35[]` and the `62`
menu-session exchange). Reads as an event-driven "input received / screen
updated" notification, not a periodic query — so 0x33 is not the temperature
channel; the RE 10's measured-temperature report path stays open (§7).

## 13. REJECTED: the forum 0xC0 parameter map (do not re-import)

The Elektronikforumet thread t=13714 ("PC-styrning av Bergvärmepump",
via ../nibemote) documents cmd-0xC0 parameter blocks with an index map
(0x0A curve slope, 0x0B curve offset, 0x26 RCU offset...). That map is for a
**different product line** (360P-era) whose wire format is NOT this VVM300's
bus: our master never sent 0xC0 to the display in any capture, and the knob's
believed format here is the cmd-0x40 event family (item 2). The knob number
was briefly implemented as an 0xC0/0x0B write and reverted (commit 4ba0591).
If a capture ever shows a real 0xC0 exchange, treat it as NEW evidence.

## 14. The panel clock's +4.9 h offset (cause)

Verified fact: the panel's clock ran +4.9 h ahead of local on two consecutive
days (02:22 vs 21:27 real; 01:12 vs 20:17 real). The likely cause is simply an
uninitialized/stale RTC never synced by its owner — the machine predates the
emulator. No test worth running; with `d4_reply` enabled the esp provides the
clock instead.

## 15. The wire char carries a 9th bit (address-marked, MDB style) — CONFIRMED

Origin: the Nibe 1130 uses a hardware 9-bit UART at 19200 (MatsJo/
nibe-analytics sketch); the Nibe 360P doc (MackanT/NibeVVP, same forum thread
as item 13) describes exactly this scheme with MARK/SPACE parity and node
addresses whose low bytes match our bus (F5 relay, F2025 display).

CONFIRMED on the VVM300/F2025 wire by the 8E1-slot probe (historically a
sniffer switch; the slot is now a permanent line-format fact, so the probe
census was deleted — docs/adr/0004): per byte,
bit9 = parity-error XOR data parity. Census over two windows, live traffic:

| byte class                    | 9th slot | count   |
|-------------------------------|----------|---------|
| poll pairs (master -> any)    | 1        | 252/252 |
| frame bytes, both directions  | 0        | 593/593 |
| poll-reply ACK 06 (slaves)    | 0        | all     |
| ENQ 05 (F2025 answers a push) | 1        | 7/7     |
| grants, receipt ACKs 06      | 0        | all     |
| ETX 03, master's own push    | 1        | 4/4     |
| ETX 03, F2025's own frame    | 0        | all     |

Independent corroborations: 8N1 mode counts one framing error per data byte
(bit9=0 sits in the stop slot, does not cascade — why weeks of clean captures
never showed it); the min byte-to-byte delta measured 560-608 us, consistent
with 11-bit chars, not 8N1's 521.

It does NOT explain the reply-timing/pacing work: our TX is 8N1 (stop bit = 1
in every byte), so every byte we send reads bit9=1 to a marked listener — and
the master digests our frames anyway. The mute-turnaround model (protocol.md)
stands regardless.

The mark looks like MPCM wake-up addressing: polls and the ENQ token are
marked so sleeping UARTs engage; data moves unmarked inside an open exchange.

Our own TX now speaks the same shape: `nine_bit` (rs485_bus config, default
on) emits each byte's 9th slot via a per-byte EVEN/ODD parity flip — the
display role marks only its ENQ; ACKs, frames and our closing ETX go out
unmarked, exactly the census table above. Ours previously read marked on every
byte (8N1 stop lands in the slot) and the master digested it anyway, so
this is citizen-caching toward the other nodes, not a fix for a failure —
VALIDATED LIVE (2026-11-23): the emulator ran nine_bit against the VVM300
and the master granted the (now truly marked) ENQ, digested all frames
and served the rows exactly as with 8N1. Remaining open sub-items: the
wake/ignore table (does a node drop unmarked bytes outside its slot?),
and the exact stop/char shape behind the per-byte framing errors that
persist in both 8N1 and probe modes (needs a per-edge dump, e.g. an RMT
capture).

## 16. Cross-unit check: do other F20xx units share 0x41C9 and the 0x65/0x71 layouts?

Code, configs and docs now say F20xx (the family), but every wire fact was captured on one F2025.
Open: whether an F2030/F2040/… sits at 0x41C9 on its VVM300 bus, answers cmd 0x65 with the same
nine-word layout, and cmd 0x71 with the same 16-byte status block.

- Settle by: a passive capture on a bus with a different F20xx unit (compare the poll address,
  the 0x65 answer length and word count, the 0x71 answer length), or Nibe family documentation.
  Until then, read F20xx naming as the family claim, not as verified per-unit fact.

## Process

Doing any of these: a passive capture build (profile config with `role: passive`,
`active: false`) for pure captures; the arm switch + `log_level: 2` for µs-grade
ledgers of emulator behavior; `sensors/` `f20xx_register` stanzas to probe new
fields without reflashing logic. Captures live in `captures/` (`live-N`,
`probe-fa-N`, `hotswap-N` are the load-bearing ones for the claims in protocol.md).
