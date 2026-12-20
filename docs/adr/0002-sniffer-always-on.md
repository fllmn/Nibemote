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
