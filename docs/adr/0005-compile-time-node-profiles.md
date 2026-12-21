# One compile-time node profile over a shared protocol engine

The project now emulates both the panel at 0x00F9 and the RE 10 room unit at 0x00FA. Each
firmware selects exactly one node profile at compile time: ESPHome codegen instantiates that
profile's C++ type and registration, with no runtime profile switch. This avoids resolving
identity through scattered runtime flag combinations and matches the transport's single engine
attachment.

The transport, ISR ingest and emission, slot tracker, exchange parser, checksums, frame framing,
query scheduler, screen state, and safety gates remain **one shared protocol engine** used by
both profiles. `PanelNibeBus` and `RoomUnitNibeBus` are thin generated types derived from
`NibeBus`; each supplies an immutable `NodeProfile` containing its address and default-deny
capabilities. The shared engine conditionally registers queries and guards answers/setters from
that profile. The panel request/key relay byte remains separate from RE 10 report state. On the
room unit, captures show one latest-wins setpoint byte across content requests, keys, knob frames
and reports, so `Re10ReportState::setpoint_byte` is their shared `data[1]` source. Key/knob input
has its own capability and config opt-in, distinct from register/menu-state experiments and raw
frames. The panel and RE 10 have identical display hardware, so profiles do not select different
web button banks. They select firmware behavior, including the knob's command grammar, validated
range, center and detent step; the shared hub clamps interactive input to that policy. Unknown
behavior is off. Wire mechanics belong to the engine; the profile registers the
payload-bearing query units, which own the node-specific grammar (panel keys versus the RE 10
report). A profile must not fork the transport, timing, parser, or safety implementation.

Profiles scope **emulation, not observation**. The always-on sniffer observes and decodes other
bus nodes independently of the selected profile and the arm state. One profile per firmware limits
the number of simultaneous emulated identities; it does not limit which foreign nodes the observer
can decode.

## Consequences

- Profile selection is resolved when C++ is generated; shared code must not grow runtime
  `if (kind == ...)` branches for behavior that the profile can register or supply directly.
- Key/knob capability does not mean enabled: panel emulator configs default it on, while room-unit
  and passive configs default it off. Enabling it does not enable raw frames, register probes,
  menu-state queries, menu replies, register answers or D4.
- Both profiles receive the same protocol fixes and shared tests, plus profile-specific
  byte-exact tests and IRAM audits of every device firmware image (panel, sniffer, and room unit).
- Simultaneous 00F9 and 00FA **emulation** is out of scope. Changing that requires a new ADR for
  receive fanout and a single transmit arbiter, not two independent engine attachments. Passive
  observation of foreign nodes is a separate concern and is not restricted by this decision.
