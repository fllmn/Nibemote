# Commands and registers

Command and register reference for the internal bus. Wire behavior and
frame grammar: [protocol.md](protocol.md). Entries marked *unknown* are
listed as observed; decoding notes and next experiments live in
[hypotheses.md](hypotheses.md).

## Keys and control bytes (cmd 0x40, panel -> master)

data = `[key, <relay>, 00, 00]`. The content request uses key id 0x40 with
the same four-byte shape. `<relay>` is a slowly varying relaid system
value.

| id | key |
|---|---|
| 0x01 | plus |
| 0x02 | minus |
| 0x03 | knob (data[1] = placement 0-255, vertical = 127) |
| 0x04 | enter |

## Display slot 0x00F9

| cmd | direction | payload | meaning |
|---|---|---|---|
| 0xFF | master -> panel | empty | idle-slot keepalive (~40% of idle slots) |
| 0x40 (data0=0x40) | panel -> master | `40 <relay> 00 00` | content request (repeat phase) |
| 0x40 (data0=key id) | panel -> master | `[key, <relay>, 00, 00]` | key / knob event |
| 0x50 | master -> panel | 3-byte bitmap | row 1 symbol strip (decoded; see below) |
| 0x51 / 0x52 / 0x53 | master -> panel | latin-1 text | rows 2 / 3 / 4 |
| 0x62 | master -> panel | empty | menu session opener |
| 0x62 | panel -> master | `0F` | menu session reply |
| 0x63 | master -> panel | `0F` | menu follow-through, unknown |
| 0x32 / 0x33 / 0x35 | master -> panel | `00` / empty | one-shot notification; the panel receipts it, no answer frame |
| 0x32 | panel -> master | `00` | the panel sent it; the master receipts it and does not answer (hypotheses.md 12) |
| 0x72 / 0x76 | both | `05 <reg>` / `05 <reg> <val>` | register read / write |
| 0xD4 | master -> panel | empty | clock query (7-byte BCD answer) |

## Room unit slot 0x00FA (RE 10)

| cmd | direction | payload | meaning |
|---|---|---|---|
| 0x50 / 0x51 / 0x52 / 0x53 | master -> RE 10 | as panel | rows 1-4 repainted into the RE 10 slot |
| 0x33 | master -> RE 10 | empty | one-shot notification, receipt-ACKed |
| 0x40 (data0=0x40) | RE 10 -> master | `[40, <setpoint>, 00, 00]` | content request, observed at 00FA |
| 0x40 (data0=0x01/0x02/0x04) | RE 10 -> master | `[key, <setpoint>, 00, 00]` | plus/minus/enter; processed as queued menu events; wait for the repaint before the next key |
| 0x40 | RE 10 -> master | `[id, <setpoint/knob>, <measured_hi>, <measured_lo>]` | known IDs 0x03, 0x05 and 0x06 share this layout; the last two bytes are the BE measured-field count `u=(hi<<8)\|lo` |
| 0x40 (data0=0x03) | RE 10 -> master | `[03, <placement>, <measured_hi>, <measured_lo>]` | knob; placement changes the paren (0x4F/0x50 -> 16.0, 0x5A/0x5B -> 17.0, 0x67 -> 18.0). `03 5A 84 00` -> 14.7(17.0), so ID 0x03 also carries the measured field; `00 00` in that field renders dashes |
| 0x40 (data0=0x05) | RE 10 -> master | `[05, <setpoint_knob>, <measured_hi>, <measured_lo>]` | second byte drives the setpoint paren; `05 5A 84 00` -> 14.7(17.0), matching ID 0x03. Menu 6.0 shows actual room temperature first and setpoint in parenthesis (owner/manual). The HA-controlled path starts at 0x67 and preserves knob changes; captured `05 67 01 DE` -> 18.0(18.0) and `05 67 01 B6` -> 21.5(18.0) |
| 0x40 (data0=0x06) | RE 10 -> master | `[06, <setpoint_knob>, <measured_hi>, <measured_lo>]` | wire-confirmed 2026-12-19: `06 67 01 DE` -> 18.0(18.0), `06 67 BB 00` -> -3.5(18.0), and `06 67 B4 00` -> -1.3(18.0). The 01 DE, B4 00 and BB 00 responses match direct ID-0x05 controls at the same counts |
| 0x40 (data0=0x08) | RE 10 -> master | `[08, <relay>, 79, 00]` observed | opens menu 10 Driftläge; repeated frames cycle Auto(Vinter) -> Sommar -> Vår/Höst -> Auto(Vinter) |

On 00FA, `data[1]` is one latest-wins setpoint slot across content requests, menu keys, knob
frames and temperature reports. Enter on menu 6.0 opens 6.1 in view mode; Enter again shows an
`@` edit cursor. Plus/minus in that edit mode changes the setting. Plus/minus navigate the current
menu level; no generic parent/back action is proven. In the owner-approved 2026-12-21 restoration,
one ID-0x08 frame opened menu 10 at Auto(Vinter), Enter returned to menu 1.0 without an observed
mode change, and Plus navigated 1.0 -> 2.0 -> 4.0 -> 5.0 -> 6.0. Knob/setpoint evidence proves
the display rendering, not a heating-control or gradminuter effect.

**Safety:** cmd-0x40 IDs are controls, not inert probe addresses. In particular, ID 0x08 changes the operating mode; never sweep unknown IDs on the live heating bus.

## Row 1 symbol strip (cmd 0x50)

Three bytes, bit 7 = leftmost. `nibe_codec.cpp` `SYMBOL_BITS` is the decode table; the confirmed bits
are also exposed as diagnostic binary sensors by the `nibe` binary_sensor platform.

| byte.bit | annunciator | confidence |
|---|---|---|
| 0.7 | compressor running | owner/panel-observed |
| 0.6 | fan speed A | owner/panel-observed |
| 0.5 | fan speed B | owner/panel-observed |
| 1.7 | extra hot water | panel-confirmed |
| 1.6 | hot water A (3 h) | panel-confirmed |
| 2.7 | circulation pump | panel-confirmed |
| 2.3 | heating system | panel-confirmed |
| 2.0 | defrost | panel-confirmed |

The remaining bits: `1.5` (hot water B) is heuristic, `2.1` (addition heater?) is unknown, and the
rest are `?`. The :8080 page's raw bit table keeps every bit visible for experiments
(hypotheses.md 6). The decode records the selected fan speed only; the speed-selection threshold is
pump-model-specific and is not part of the wire format.

## Relay board 0x00F5

| cmd | direction | payload | meaning |
|---|---|---|---|
| 0x55 | master -> relay | 2 bytes | relay control/state, unknown |
| 0x45 | relay -> master | `01` | state report, unknown |
| 0x72 / 0x76 | both | `05 <reg>` / `05 <reg> <val>` | register read / write |

## F2025 0x41C9

| cmd | direction | payload | meaning |
|---|---|---|---|
| 0x22 | master -> F2025 | empty | boot link check |
| 0x65 | master push -> answer | probe push -> 19 bytes | sensor block (words below) |
| 0x71 | master push -> answer | empty push -> 16 bytes | status block (fields below) |
| 0x72 / 0x76 | both | `05 <reg>` / `05 <reg> <val>` | register read / write |
| 0xC4 / 0xC5 | master -> F2025 | empty | one-shot queries |
| 0xEE | master -> F2025 | empty -> `00 78` | query/response, unknown |

## Accessory 0x00F1

| cmd | direction | payload | meaning |
|---|---|---|---|
| 0xA1 | master -> 00F1 | 1 byte, incrementing | control/status value |
| 0xA3 / 0xAF | master -> 00F1 | `02` | one-shots |

## F2025 sensor words (cmd 0x65, 19-byte answer)

Nine LE s16 words plus pad, value/10 = °C.

| word | meaning |
|---|---|
| 0 | outdoor air temperature (at the heat pump) |
| 1 | FÖRÅNGARTEMPERATUR — evaporating |
| 2 | SUGGASTEMPERATUR — suction gas |
| 3 | VÄTSKELEDNINGSTEMPERATUR — refrigerant liquid line into the valve |
| 4 | HETGASTEMPERATUR — hot gas out of the compressor (> ~45 °C = compressor running) |
| 5 | constant 16384 |
| 6 | non-thermal blob (unmapped) |
| 7 | constant -32767 |
| 8 | water return temperature |

Refrigerant loop: outdoor -> evaporating -> suction gas -> compressor ->
hot gas -> liquid line. The water side exposes the return temperature only.

## F2025 status block (cmd 0x71, 16-byte answer)

Byte-packed u16 LE fields on odd offsets (no word grid).

- bytes 7-8: compressor operating hours (u16 LE).
- bytes 3-4: compressor starts candidate (unmapped).

## Register scheme (cmd 0x72 read, cmd 0x76 write)

`05 <reg>` reads, `05 <reg> <val>` writes. The master addresses the same
register numbers across nodes with node-specific values. Power-up writes
to the F2025 arrive as 0x76 len-3 bursts.

Registers are **master-initiated**: the master asks `72 05 <reg>` and the addressed
node answers in the same window — the display with `05 <reg> <val>` (e.g. `05 40 06`),
the F2025 with a single value byte (e.g. `72 14` for register `0x11`). nibemote logs
each answer raw, attributed to the register the master asked for that node
(hypotheses.md 8).

A panel-initiated read is inert: `05 11` and `05 40` were sent from the panel and the
master receipt-ACKed both without answering. The register-address number and
"Send 0x72 read" button are experiment tools, not a read channel.

## The panel's own block (0x40–0xBF)

The master sweeps 128 registers from the panel at startup, one read per exchange. The
real display answers every one as `72 05 <reg> <val>`, and the values are constant
across every capture. nibemote answers the same way: the receipt slot carries ENQ, the
grant the frame (in-window, then the panel closes).

Non-zero cells (everything else is `00`):

```
40=06 44=68 45=77 46=D7 48=01 4C=06 50=68 51=77 52=D7 54=01
58=13 5C=66 5D=77 5E=D7 B8=01 BC=D1 BD=D0 BE=E0 BF=4B
```
