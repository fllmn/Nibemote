# Architecture

```
┌─────────────────────────────────────────────────────────────────────┐
│ ESPHome entity layer                                                │
│   text_sensor (rows, key, F2025 hex)   sensor (values, counters)     │
│   button (keys, re-announce, read register, 0x32 query)   number     │
│   binary_sensor (polled) — plain HA entities over the sink lists     │
├─────────────────────────────────────────────────────────────────────┤
│ components/nibe — shared wire/parser + observer + optional emulator  │
│   nibe_observer BusObserver: always-on foreign-node snapshots +      │
│                passive 0x72 pairing; no observer TX                  │
│   nibe_emulator NodeEmulator: own-slot answer policy, data[1] source,│
│                RE 10 report state, push receipts (hub executes/logs) │
│   nibe_publish EntityPublisher: entity sink lists + publish ordering │
│   nibe_tx_queue TxQueue: outbound ring occupancy + request expiry    │
│   nibe_tx_policy TxPolicy: TX capability matrix + refusal reasons    │
│   nibe_tracker WireTracker: ISR slot tracker (poll/grant/close)      │
│   nibe_wire    ExchangeParser: boundaries, checksum, len-lie rescue  │
│   nibe_queries Query units + QueryScheduler: repeat refill and the   │
│                poll-reply policy (ENQ iff deliverable, 2/2 governor) │
│   nibe_codec   pure decode/encode + passive 0x72 request/answer      │
│   nibe_screen  ScreenState: rows, symbol strip, knob, content latch  │
│   nibe_display pure JSON/HTML rendering from DisplaySnapshot         │
│   nibe_display_web DisplayWeb: HTTP transport + callback hooks       │
│   nibe_display_adapter NibeBus snapshot/action/raw adapter           │
│   nibe_bus     hub — interrupt side: wire ring capture (byte + ts + ninth │
│                bit, gaps), slot tracker (poll pair, grant, close, frame    │
│                end), timed emission. Task: wire-ring drain, executes and  │
│                logs module decisions, loop()                               │
│   node profile (ADR-0005): panel 00F9 XOR room unit 00FA; address,     │
│                capabilities, query/answer registration and defaults    │
├─────────────────────────────────────────────────────────────────────┤
│ components/rs485_bus — generic RS485 transport (protocol-blind)      │
│   ESP32-S3 ISR: per-byte RX, hw rx-timeout gaps, EN assert/drop      │
│   around bursts (TX_DONE), hw RS485 echo mute, raw byte trace ring,  │
│   stats. Stream mode: the same engine hooks fed from an esphome      │
│   `uart` (host builds / sim)                                        │
├─────────────────────────────────────────────────────────────────────┤
│ UART1 @ 19200 8N1, GPIO17 TX / GPIO18 RX / GPIO21 EN (Waveshare)     │
└─────────────────────────────────────────────────────────────────────┘
```

## What stays on the interrupt side (and what left)

ADR-0001 splits the engine: the interrupt side ingests and emits, the task interprets. The bus
gives 0.8–2.4 ms to answer a poll and ~160 µs to start a granted frame, and both the
ninth bit and the silence that ends a burst are only available at byte time — so the
interrupt path keeps:

- **capture**: every byte with its timestamp and ninth bit, and a gap marker from the
  hardware rx-timeout, pushed into a wire ring;
- **wire mechanics**: a small slot tracker (`WireTracker`, `nibe_tracker.h/.cpp`) that knows
  a poll pair, our slot, the grant, the close and where a frame ends. It answers only from those positions, so payload
  bytes can never mimic a poll. On hardware a *marked* byte is a boundary token by
  protocol fact, which also resyncs the tracker after a length lie;
- **emission**: the delayed reply byte, paced frame delivery and the closing ETX —
  armed by the RX ISR, fired by the 125 µs esp_timer tick (`loop()` on host builds).
  `send_burst` stays the transport's only way onto the wire; the late receipt ACK is
  fired from `loop()`.

Everything that interprets those bytes runs in `loop()`: `nibe_wire` parses frames and
verifies checksums, `nibe_queries` decides what to say, `nibe_codec` decodes values and
`nibe_screen` holds what is shown. All of it is plain C++; `nibe_codec` is built without
ESPHome, so `make test` exercises it directly.

Why ingest does not move out too: the earlier attempt failed on driver and scheduling
latency at *ingest*, not on parsing. A stalled task can still cost us a reply — the
quiet-line guard drops it rather than letting it land in the next exchange, and the
master falls back to its absent-node poll — but it cannot desync the wire.

**IRAM discipline is a build check, not a convention.** A flash-resident callee in the
ISR faults with a cache error while OTA disables the flash cache (observed live: the
device rebooted mid-upload and then refused every retry). The ISR surface is an explicit
list in `tools/iram_audit.py`; `make gate` fails if a listed symbol lands in flash.

## Observation and emulation are independent

The **bus observer** is not an unactivated panel or room-unit emulator. It consumes captured
traffic from the other bus nodes — the VVM300 master, F2025 heat pump, relay board, accessory,
and physical display nodes — and decodes them independently of the selected profile, role, and
arm state. The selected profile's own-slot display handling is a separate concern: it describes
the node this firmware may emulate, not the scope of sniffing.

Every build records every exchange. The `role:` key records the emulator build's intent, and it
is one of three TX factors, not a gate on observation:

- `role: emulator` — the build intends to impersonate the selected node profile (config intent);
- `rs485_bus: active: true` — the transport may drive the line (config capability);
- the arm switch — the operator's permission (`armed`);
- `emulating()` = intent AND transmit-capable AND armed.

`role: emulator` on a passive transport is refused loudly at setup and stays inert.
The sniffer config (`role: passive`, `active: false`) cannot transmit at all:
`send_burst` refuses at the transport, independently of the arm switch.

**Implementation status:** foreign-node F2025 snapshots and passive register pairing live in
the task-side `BusObserver` module (`nibe_observer.h/.cpp`). The own-slot answer policy lives in
the `NodeEmulator` module (`nibe_emulator.h/.cpp`): master-push answer decisions, the cmd-0x40
data[1] source, the RE 10 report state and the push-receipt ring — the hub evaluates the TX gate,
executes the decisions and logs in the original order; own-slot row/key handling stays in the
hub. Entity sink lists and publish ordering live in the `EntityPublisher` adapter
(`nibe_publish.h/.cpp`), outbound ring occupancy with its single-writer discipline in
`TxQueue` (`nibe_tx_queue.h`), every TX capability resolution and per-request-kind gate in
`TxPolicy` (`nibe_tx_policy.h`), and the ISR slot tracker in `WireTracker`
(`nibe_tracker.h/.cpp`) with its emission actions crossing a function-pointer hook seam. The dedicated sniffer config also still inherits the default
panel profile for its own-slot display entities; that is existing config coupling, not the
observer's scope.

Host builds feed the same engine through a `tcp_uart` stream (stream mode), so
`make gate` exercises the real parser and query code against `sim/vvm300_sim.py`,
asserted byte-exact; only byte capture differs. The host sim covers the panel profile;
the RE 10 report has plain-C++ byte-exact query tests, and all three device images receive
an IRAM audit. A dedicated RE 10 host-sim scenario remains future coverage.

## Node profiles: compile-time selection, shared protocol

The boundary in ADR-0005 is implemented. ESPHome codegen instantiates one profile's C++
type and registration; there is no runtime profile switch, and shared code does not use runtime
`kind` branches for behavior a profile can supply directly.

Both profiles use the same transport, ISR ingest and emission, slot tracker, exchange parser,
checksums, frame framing, query scheduler, screen state, and safety gates. The profile supplies
the node address, capabilities, query/answer registration, and defaults; unknown behavior is off.
The registered payload-bearing units own the node-specific grammar — a panel key frame and an
RE 10 measured-temperature report do not have the same layout. On the RE 10, the report setpoint
is the shared latest-wins `data[1]` source for content requests, menu keys, knob frames and
periodic reports; the panel's relay byte remains independent. Profiles scope emulation only;
they do not define which foreign nodes the always-on observer can decode.

The virtual display follows the same capability contract. Its rows and symbol view are available
to either profile. The panel and RE 10 have identical hardware, so both render the same web button
bank when the resolved key-control opt-in is active; `allow_panel_experiments` does not gate this
shared UI. The selected firmware profile supplies the knob's minimum, maximum, center and detent
step, and the hub clamps every interactive knob source to that envelope. Panel placement uses
0–255 centered at 127; the current RE 10 staging policy is room setpoint 90–103 centered at 103.
Arbitrary raw-frame input requires the separate `allow_raw_experiments` capability, while
register/menu-state experiments remain under `allow_panel_experiments`.

Display rendering is now separated from HTTP transport. `NibeBus` produces an ESPHome-independent
`DisplaySnapshot`; pure functions in `nibe_display.cpp` render JSON/HTML; `DisplayWeb` owns sockets
and calls task-side snapshot/action/raw hooks. `nibe_display_adapter.cpp` is the thin `NibeBus`
adapter for those hooks. This keeps rendering testable without ESPHome while leaving wire timing,
profile policy, and transmission in the hub. Answer construction is likewise shared through
`stage_answer_()`/`clear_answer_()`; master-push reply policy lives in `nibe_emulator`, and knob
clamping/stepping is resolved by the pure helpers in `nibe_profile.h`.

One `rs485_bus` engine attachment means one emulated identity per firmware. Concurrent 00F9 and
00FA emulation would require receive fanout and a single transmit arbiter, which is a separate
decision (ADR-0005). This limits emulated identities, not passive observation of other nodes.

## Behaviour layer (as built)

There are two logical consumers of received traffic: the always-on **bus observer** and the
optional **selected-node emulator**. The observer decodes other nodes; the emulator handles the
selected profile's own slot. Their verbs are distinct:

| verb | when | where | transmits |
|---|---|---|---|
| **sniff** | every byte/frame from all nodes, always; independent of profile and arm state | transport capture → `ExchangeParser` → bus observer | never by the observer |
| **respond** | inside the selected profile's own slot, or to a master question, and only while emulating | interrupt-side tracker/emitter; answers decided in `NodeEmulator`, executed by `NibeBus::on_frame` | yes, through the TX gates |
| **request** | when the selected, armed node has something to say | `nibe_queries` → outbound queue | yes, on our next granted poll |

`ExchangeParser` reports through `ExchangeSink` and has no transport pointer; queries send through
`QueryContext` and never see a byte. The extracted `BusObserver` path makes no TX calls, while the
emulator's `send_burst` remains the transport's single gate onto the wire. A passive transport
independently refuses transmission. The hub evaluates the TX gate and executes the `NodeEmulator`
decisions; entity publication crosses the `EntityPublisher` seam, and the outbound queue crosses
the `TxQueue` seam.

Obligatory wire mechanics belong to the responder, whoever asked: the poll reply, the
receipt ACK after a push, the closing ETX of our own frame and echo rejection are
timing, not intent.

### Units

| unit | owns | file |
|---|---|---|
| transport | bytes, gaps, bursts, EN, echo mute | `rs485_bus` |
| slot tracker | poll pair, our slot, grant, close, frame end | `nibe_bus` (ISR) |
| `ExchangeParser` | boundaries, checksum, len-lie rescue, payload | `nibe_wire` |
| `BusObserver` | foreign-node snapshots and passive 0x72 pairing, independent of profile and arm state | `nibe_observer` |
| `NodeEmulator` | own-slot answer policy, data[1] source, RE 10 report state, push receipts | `nibe_emulator` |
| `EntityPublisher` | entity sink lists and publish ordering | `nibe_publish` |
| `TxQueue` | outbound ring occupancy, repeatable-request expiry, single-writer discipline | `nibe_tx_queue` |
| `TxPolicy` | TX capability matrix: one allow/refused-with-reason answer per request kind | `nibe_tx_policy` |
| `WireTracker` | ISR slot tracker: poll pair, our slot, grant, close, frame end; emission actions via hooks | `nibe_tracker` |
| `QueryScheduler` + `Query` | repeat refill, poll-reply policy, outbound commands | `nibe_queries` |
| `nibe_codec` | value decode/encode, passive 0x72 request/answer primitives | `nibe_codec` |
| `ScreenState` | rows, symbol strip, knob, content latch | `nibe_screen` |
| display renderer | pure JSON/HTML from `DisplaySnapshot` | `nibe_display` |
| `DisplayWeb` + hub adapter | HTTP sockets, snapshot/action/raw callbacks | `nibe_display_web.h`, `nibe_web.cpp`, `nibe_display_adapter.cpp` |
| node profile | address, capabilities, query/answer registration, defaults; selects payload-bearing units | `nibe_profile.h` + generated profile type (ADR-0005) |

Queries and answers are different things: an outbound command is a unit (ADR-0003);
answers to master questions — the 0x62 menu reply and the 0xD4 clock — belong to the
responder, because the master asked.

### A repeating request is a predicate

The content request repeats while `ScreenState::any()` is false and the queue is still
below half; keys, knob events and register reads are once-off. The scheduler tops up
repeatables only while no once-off frame is waiting, and the poll reply is `ENQ` iff
something is deliverable, else the 2/2 burst/breath governor. That governor is emulator
policy, not a wire fact ([hypotheses.md](hypotheses.md) 1).

Deliberately **not** built, because the wire has not asked for it: per-query backoff,
queue priority for key presses (the queue is FIFO, and the pump pauses while a once-off
frame waits), and answer correlation beyond the passive 0x72 pairing.

## Safety properties (lessons from the failed earlier attempt)

1. Structured parsing: our replies fire only from slot-tracker positions reachable
   through exchange boundaries — payload bytes (`00 F9`-lookalikes) can never mimic
   a poll. On hardware a marked byte is a boundary token, which also resyncs the
   tracker after a length lie.
2. Never retry: a refused or lost burst is counted and dropped; no valve that
   re-arms transmission after anomalies.
3. On bad frame checksums: silence, then hunt for the next ETX/gap boundary.
4. `enq_pending_` survives gaps (masters grant slowly); any poll pair revokes it —
   the grant for another node's ENQ can never trigger our delivery.
5. Key frames are dropped if the master stops polling us for `no_poll_timeout`
   (default 30 s) so stale button presses can't dump into a restarted bus.
6. The ISR path is audited: `make gate` fails if any ISR-reachable symbol leaves
   IRAM, because a flash-resident callee faults while OTA writes disable the cache.
7. Key/knob input is default-deny independently of raw frames, register probes, menu-state
   queries and replies. The room-unit config opts in explicitly; every path still requires
   `emulating()` (role, transmit-capable transport and arm switch).
