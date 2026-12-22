# Nibemote {{VERSION}} — Nibe VVM300/F20xx display + room-unit emulator (ESPHome)

Prebuilt ESPHome firmware for the Waveshare ESP32-S3-Relay-1CH on a Nibe
VVM300 internal RS485 bus. Two profiles, both boot **UNARMED and silent**:

| asset | profile | bus slot |
|---|---|---|
| `nibemote-display-{{VERSION}}.factory.bin` / `.ota.bin` | display emulator (replaces the physical panel) | 0x00F9 |
| `nibemote-roomunit-{{VERSION}}.factory.bin` / `.ota.bin` | RE 10 room-unit emulator (temp probe + opt-in keys) | 0x00FA |

- `*.factory.bin` — full image (bootloader + partitions + app), flash at 0x0 over USB
  (esptool, ESPHome Web, or web.esphome.io)
- `*.ota.bin` — app-only image for OTA updates of an already-running device

Built from commit {{COMMIT}} with the ESPHome version pinned in `uv.lock`
(see the attached `BUILD-INFO.txt` for the exact versions and date).

## Flashing and provisioning

1. Flash the `factory.bin` for your profile over USB.
2. The firmware ships with dummy wifi credentials, so it boots into the open
   fallback AP **`<name> Fallback`** with a captive portal — connect and enter
   your wifi credentials there.
3. Adopt the device in Home Assistant (ESPHome integration, no encryption key).
4. Read `docs/bring-up.md` in the source repo before connecting to a bus.

## Safety — read before arming

Heating is safety-critical. Both profiles boot unarmed (`restore_mode:
ALWAYS_OFF`); nothing is transmitted until you flip the **Enable emulation**
switch, which is also the instant kill switch.

- Hardware: Waveshare ESP32-S3-Relay-1CH; RS485 A/B/GND to the display-port
  RJ45; **10k pull-down on GPIO21 (RS485_EN) is mandatory** — without it the
  transceiver can drive the bus during boot/flash and freeze the heat pump bus.
- Display profile: while armed, the VVM300 has **no local panel** — Home
  Assistant (or the device web page on :8080) is the display. Keep the physical
  panel unplugged while the display emulator is armed (two devices answering
  0x00F9 collide).
- Room-unit profile: keep the physical 00F9 panel connected; set temperature
  18.0 °C and knob 0x67 before arming; never press plus/minus while a settings
  value shows the @ edit cursor.
- Silence is safe; unauthorized bytes are not. If anything looks wrong, flip
  the arm switch off — the master falls back to its absent-node backoff.

## Source

https://github.com/fllmn/Nibemote — protocol docs in `docs/protocol.md` and
`docs/commands.md`; open items and evidence status in `docs/hypotheses.md`.
Wire evidence was captured on one F2025 unit; other F20xx family units are
unverified (see hypotheses.md item 16).
