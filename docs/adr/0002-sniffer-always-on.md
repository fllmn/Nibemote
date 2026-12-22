# Bus observation is always on; emulation is separately armed

The **sniffer** is an independent, profile-independent observer of the bus. It records and decodes
traffic from other nodes — the VVM300 master, F2025 heat pump, relay board, accessory, and physical
display/room nodes — whether or not this firmware emulates anything. The observer itself has no
transmit behavior. A panel or room-unit profile selects only the identity this firmware may emulate
and its own slot; it neither enables nor limits observation of those other nodes.

Emulation has three independent TX factors: the config's intent (`role`), the transport's transmit
capability (`active`), and the operator's arm switch. `emulating()` is their conjunction, not a
property of the selected profile. The `role:` value records what the build intends to be; it is not
permission to transmit. The dedicated sniffer configuration keeps its transport passive, so it
cannot transmit even if its profile contains emulator capabilities.

Sharing transport, parser, or decode implementation between the observer and emulator is allowed.
Making observation depend on the selected profile, the emulator role, or the arm state is not. The
observer must continue to decode foreign-node traffic while an emulator is unarmed, armed, or absent.

## Amendment (2026-12-22): dedicated sniffer config removed

The dedicated `configs/nibemote-sniffer.yaml` build is gone; the profile configs were renamed to
`configs/nibemote-display.yaml` (panel) and `configs/nibemote-roomunit.yaml` (room unit). Passive
capture work now flips a profile config to `role: passive` with `rs485_bus: active: false`, which
keeps the transport receive-locked exactly as the dedicated build did. The decision above is
unchanged: observation stays always-on and profile-independent, and `emulating()` remains the
conjunction of intent, transmit capability, and the arm switch.
