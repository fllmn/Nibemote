# Nibemote — Nibe VVM300/F20xx display replacement (ESPHome)

A Waveshare ESP32-S3-Relay-1CH replaces the VVM300's display card (bus address
`0x00F9`) on the pump's internal RS485 bus — 19200 baud, Nibe 9-bit legacy
framing. The VVM300 keeps serving its display rows; the ESP
publishes them to Home Assistant using esphome's builtin interface and a
built-in web page, and sends button and knob input back as display key events.
Either profile config can be flipped to a passive capture build (`role: passive`,
`active: false`) for wire debugging.

The exchange engine is split by timing: byte capture, the poll/grant/close
mechanics and timed emission run on the interrupt side (UART ISR plus a 125 µs
timer), so replies leave inside the master's window; frame parsing, checksums,
command meaning and policy run in the task, where they are plain C++ and testable.
The previous attempt (../nibemote) did byte capture from the main loop and bus
chaos ensued; this design is the fix.

Validated live against a VVM300 + F2025 (one F20xx family unit): rows, menu navigation, knob (heating
curve), clock answer, F20xx telemetry sensors.

![Web based control panel](docs/images/screenshot.png)

## Quick start

```bash
make env                                              # one-time: .venv from uv.lock
cp configs/secrets.yaml.example configs/secrets.yaml  # wifi credentials
make gate                                             # validate + compile + IRAM audit + tests + sim

make flash-display                                   # display emulator image (OTA)
make flash-roomunit                                  # room unit (RE 10) image (OTA)
```

First-ever flash is over USB-C (see docs/bring-up.md); `DEVICE=` overrides
the OTA address. Adoption into the Esphome controller required for Home Assistant.

## Releases

Tagged pushes (`v*`) trigger `.github/workflows/release.yml`: it runs `make gate`,
builds both profiles with dummy wifi credentials and publishes a GitHub release
with `factory` (full USB flash) and `ota` binaries plus `BUILD-INFO.txt`. Download
from the [Releases page](https://github.com/fllmn/Nibemote/releases) — devices boot
into the fallback AP + captive portal for wifi provisioning. Notes come from the
template in `docs/release-notes.md`. Local equivalent: `make release VERSION=vX.Y.Z`
(assembles into `dist/`, leaves tag/push/`gh release create` to you).

Each release also carries one ESP Web Tools manifest per profile, and
`.github/workflows/publish-pages.yml` deploys them with a browser install page to
GitHub Pages: <https://fllmn.github.io/Nibemote/> flashes either profile over USB
from desktop Chrome/Edge. The page is assembled from `static/index.html` with the
release binaries copied in at deploy time (same origin; release asset URLs cannot be
fetched cross-origin).

## Layout

| path | contents |
|---|---|
| `components/rs485_bus/` | generic ISR RS485 transport, 9-bit line format |
| `components/nibe/` | Nibe bus engine, display emulator, ESPHome entities |
| `configs/nibemote-display.yaml` | display emulator (panel, 0x00F9) |
| `configs/nibemote-roomunit.yaml` | room unit emulator (RE 10, 0x00FA) |
| `configs/packages/nibe-shared-entities.yaml` | shared always-on entities, included by both profiles via `packages:` |
| `configs/nibemote-host.yaml` + `sim/vvm300_sim.py` | host build + simulated VVM300 for tests |
| `docs/` | protocol, command map, architecture, bring-up |
| `static/` + `.github/workflows/publish-pages.yml` | browser install page (ESP Web Tools) deployed to GitHub Pages |

## Web page

The emulator serves the virtual display on `display_web_port` (8080 in
`configs/nibemote-display.yaml`): `/` is the page, `/j` the JSON state it polls. Actions are
`GET /?k=<action>`: `plus`, `minus`, `enter`, `kl`/`kr` (one knob detent), and
`frame`/`raw` for arbitrary frames:

```bash
# frame without checksum: cmd, sender hi/lo, len, data — the device appends XOR-8
curl 'http://<device>:8080/?k=frame&hex=7200F9020511'   # register 0x11 read
# the same frame sent verbatim, checksum included (for checksum experiments)
curl 'http://<device>:8080/?k=raw&hex=7200F90205119D'
```

`frame` is the normal path; `raw` adds nothing and is there when the checksum is
the thing you're testing. Both refuse unless the emulator is armed, and both send
what you give them — including register writes (`76 ...`) — so treat them as a
shell on the heating bus.

## Logs

`log_level: 1` (default) prints one line per transfer window, in wire order:

```
[I][nibe]: ex 41C9 @16164027 | rx 06 ACK | rx 000A 71[00] | rx 05 ENQ | rx 06 ACK | rx 41C9 71[02 00 00 DA 9D ...] | rx 06 ACK | rx 03 ETX
[I][nibe]: ex 00F9 @260521911 | tx 05 ENQ | rx 06 ACK | tx 40[40 88 00 00] | rx 06 ACK | tx 03 ETX
```

`tx` is us, `rx` is the master or another node (frames show their sender); rows 2–4
render as text, other frames as hex. `*` after a control byte means its ninth bit read
1: `rx 03 ETX*` is the master closing its push, plain `ETX` is a node closing its own
frame (and `tx 05 ENQ*` is our marked ENQ). A window with only a poll means nobody
answered: `ex 00FA @… | poll, no reply` (other nodes at `log_level: 1`, our own slot
only at 2). The exchange line appears when the next poll opens the next window, or
after a second of silence. `log_level: 2` adds the per-frame/ctrl/gap detail and the
tx pacing; `0` keeps only the 10 s summary and the health line.

## Wiring

RS485 A/B/GND from the display port's RJ45 to the screw terminal
(TX GPIO17, RX GPIO18, EN GPIO21). Power the board from USB or its own 5 V supply —
never load the RJ45 rails. The panel is hot-swappable: boot the ESP unarmed, put it
on the bus, then flip the arm switch; the emulator announces to the master. The
legacy panel can be reinstalled at any time.

## Safety posture

- A passive build (`role: passive`, `active: false`) cannot transmit (EN pinned low, `send_burst()` refuses).
- The emulator boots silent and acts only when the arm switch is on;
  flipping it off is instant silence and the master falls back to its
  absent-node backoff.
- No parameter writes, no polling of other nodes. Reinstalling the physical
  display restores the stock system at any time.

Heating is safety-critical: read `docs/bring-up.md` before connecting
anything, and `docs/protocol.md` for the wire protocol.
