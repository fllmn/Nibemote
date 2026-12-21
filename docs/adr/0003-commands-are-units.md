# An outbound command is a unit, registered once

Each command the selected node profile initiates is one unit holding its command byte, its
payload, its repeat rule and what it does with the reply; registration is one line, and the
registry is the outbound command surface shown in `dump_config`. Adding a command is therefore
a task-side change that cannot touch the interrupt path. Content request, key/knob input,
register read, and the RE 10 temperature report are instances of the same interface; the
compile-time profile and explicit config opt-ins register only their allowed units (ADR-0005).
Answers to master questions (the panel's 0x62 menu reply and 0xD4 clock) are not queries: they
belong to the responder,
because the master asked, and are likewise capability-gated. Commands are code rather than
YAML because a register write carries a safety rule that must not be expressible by accident.
Ad-hoc experiments use the web page's raw frame field instead of a declared command. That field
and its handler are gated by `allow_raw_experiments`: the room-unit profile has neither, so an
arbitrary web frame cannot bypass the RE 10 payload grammar. The web button bank is shared
hardware UI and follows the resolved key-control opt-in for both profiles. The selected firmware
profile owns knob semantics and their validated envelope; the hub clamps every interactive source.
