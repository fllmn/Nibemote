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
- Settle by: reattach the original display, run the sniffer
  (`configs/nibemote-sniffer.yaml`), turn the knob slowly across its full
  travel and back, one detent at a time, recording the frames. The frames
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
  `f2025_register` sensor.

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

Identity (owner, 2026-12-17): 00FA is the **Nibe RE 10** room unit — the same
display hardware as the panel at a different address, with a wired
temperature sensor and a reduced function set (no clock ownership). This
explains the probe results: panel grammar works at 00FA because the hardware
is the panel's; the reduced function set is why the slot sees no D4 or
keepalive traffic.

Probe result (2026-12-17, `configs/nibemote-fa.yaml`, capture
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
answer data[2..3] as a **big-endian u16 count u** and converts it through an
**NTC thermistor divider** — R = Rf·u/(65535-u), 1/T = a + b·ln(u/(65535-u)),
least-squares B = 1/b ≈ 3928 K, Rf/R25 ≈ 1.49 (T25 = 25 C); worst residual
0.8 C (Steinhart-Hart 0.5 C). Large count = large R = cold. Mapping:
`9C FF`->+6.5, `A0 00`->+5.6, `B4 00`->-1.3, `C2 01`->-6.2, `C8 00`->-9.0,
`CE FF`->-11.6, `D7 00`->-14.9, `DC 00`->-17.6, `F0 00`->-31.1,
`FF 00`->-67.8, `FF 01`->-67.9, `FF FF`->-80.0 (clamp; R=inf); dashes for
`00 00`, `04 01`, `2C 01`, `64 00`, `80 00`, `80 01`, `80 FF`.

Boundary (pinned exactly, phases 2f/2g/2g-restore; captures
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

## Process

Doing any of these: `configs/nibemote-sniffer.yaml` for pure captures; the
arm switch + `log_level: 2` for µs-grade ledgers of emulator behavior;
`sensors/` `f2025_register` stanzas to probe new fields without reflashing
logic. Captures live in `captures/` (`live-N`, `probe-fa-N`, `hotswap-N` are
the load-bearing ones for the claims in protocol.md).
