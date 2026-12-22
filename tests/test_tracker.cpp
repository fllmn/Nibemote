// Dual-FSM agreement tests: the ISR slot tracker (WireTracker) and the
// task-side ExchangeParser are two state machines encoding the same wire
// grammar. This feeds identical byte streams through both and asserts they
// agree on poll positions, frame boundaries, hunt entry and resync — so a
// framing change made on one side without the other fails here.
//
// Known divergences are pinned deliberately (the tracker is checksum-blind by
// design — ADR-0001: wire mechanics only, never meaning):
//   - len-lie frames: the parser rescues and delivers; the tracker counts the
//     declared length and hunts on the extra byte.
//   - bad checksums: the parser rejects and hunts; the tracker still reaches
//     post-frame at the declared end (it never verifies checksums).
#include <cstdio>
#include <vector>

#include "nibe_tracker.h"
#include "nibe_wire.h"

using namespace esphome::nibe;

namespace {

int failures = 0;
#define CHECK(condition)                                               \
  do {                                                                 \
    if (!(condition)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
      failures++;                                                      \
    }                                                                  \
  } while (0)

const uint16_t MY_ADDR = 0x00F9;

/// One wire byte with its ninth bit (marked = boundary token on hardware:
/// polls, ENQ and the master's close are marked; data bytes are not).
struct Byte {
  uint8_t byte;
  bool marked;
};

/// Records every parser callback with the byte index it fired at.
struct SimSink : ExchangeSink {
  struct Event {
    size_t index;
    char kind;  // 'p' poll, 'c' ctrl, 'f' frame, 'b' bad frame, 'a' anomaly,
                // 'g' gap, 'l' len rescue
    uint16_t detail;
  };
  std::vector<Event> events;
  size_t index{0};

  void on_poll(uint32_t ts, uint16_t addr) override {
    this->events.push_back({this->index, 'p', addr});
  }
  void on_ctrl(uint32_t ts, uint8_t byte, uint16_t ctx, bool marked) override {
    this->events.push_back({this->index, 'c', byte});
  }
  void on_frame(uint32_t ts, uint8_t cmd, uint16_t sender, const uint8_t* data,
                uint8_t len, bool in_our_slot) override {
    this->events.push_back({this->index, 'f', cmd});
  }
  void on_frame_bad(uint32_t ts, uint8_t cmd, uint16_t sender,
                    uint8_t len) override {
    this->events.push_back({this->index, 'b', cmd});
  }
  void on_anomaly(uint32_t ts, uint8_t code) override {
    this->events.push_back({this->index, 'a', code});
  }
  void on_gap(uint32_t ts, uint32_t gap_us) override {
    this->events.push_back({this->index, 'g', 0});
  }
  void on_len_rescue(uint32_t ts, uint8_t declared_len) override {
    this->events.push_back({this->index, 'l', declared_len});
  }
};

/// Hook log for the tracker's emission seam.
struct HookLog {
  bool emulating{false};
  int arm_frame_calls{0};
  uint32_t last_frame_delay{0};
  int arm_ctrl_calls{0};
  uint8_t last_ctrl_byte{0};
  uint32_t last_ctrl_delay{0};
  int void_feed_calls{0};
};

bool hook_emulating(void* ctx) { return static_cast<HookLog*>(ctx)->emulating; }
void hook_arm_frame(void* ctx, uint32_t ts, uint32_t delay_us) {
  auto* log = static_cast<HookLog*>(ctx);
  log->arm_frame_calls++;
  log->last_frame_delay = delay_us;
}
void hook_arm_ctrl(void* ctx, uint8_t byte, uint32_t ts, uint32_t delay_us) {
  auto* log = static_cast<HookLog*>(ctx);
  log->arm_ctrl_calls++;
  log->last_ctrl_byte = byte;
  log->last_ctrl_delay = delay_us;
}
void hook_void_feed(void* ctx) {
  static_cast<HookLog*>(ctx)->void_feed_calls++;
}

/// Drives both FSMs over one stream; records the tracker state after each byte.
struct Run {
  SimSink sink;
  WireTracker tracker;
  HookLog hooks;
  TrackerHooks tracker_hooks;
  std::vector<WireTracker::State> states;  // state after each byte
  std::vector<size_t> gap_indices;

  Run() {
    this->tracker.set_address(MY_ADDR);
    this->tracker_hooks =
        TrackerHooks{&this->hooks, &hook_emulating, &hook_arm_frame,
                     &hook_arm_ctrl, &hook_void_feed};
  }

  void feed(const std::vector<Byte>& stream) {
    ExchangeParser parser;
    parser.set_sink(&this->sink);
    parser.set_address(MY_ADDR);
    for (size_t i = 0; i < stream.size(); i++) {
      this->sink.index = i;
      const uint32_t ts = (uint32_t)(i * 700);
      const uint8_t flags = stream[i].marked ? WRF_MARKED : 0;
      parser.feed(WireRecord{ts, stream[i].byte, flags});
      this->tracker.track_byte(stream[i].byte, ts, stream[i].marked,
                               this->tracker_hooks);
      this->states.push_back(this->tracker.state());
    }
  }

  std::vector<size_t> events_of(char kind) const {
    std::vector<size_t> out;
    for (const auto& event : this->sink.events)
      if (event.kind == kind) out.push_back(event.index);
    return out;
  }

  std::vector<uint16_t> poll_addresses() const {
    std::vector<uint16_t> out;
    for (const auto& event : this->sink.events)
      if (event.kind == 'p') out.push_back(event.detail);
    return out;
  }

  /// Indices where the tracker transitioned INTO a state.
  std::vector<size_t> entries_into(WireTracker::State state) const {
    std::vector<size_t> out;
    WireTracker::State previous = WireTracker::WS_BOUNDARY;
    for (size_t i = 0; i < this->states.size(); i++) {
      if (this->states[i] == state && previous != state) out.push_back(i);
      previous = this->states[i];
    }
    return out;
  }
};

void check_eq(const std::vector<size_t>& a, const std::vector<size_t>& b,
              const char* what) {
  if (!(a == b)) {
    std::printf("FAIL: %s differ\n  parser:  ", what);
    for (size_t v : a) std::printf("%zu ", v);
    std::printf("\n  tracker: ");
    for (size_t v : b) std::printf("%zu ", v);
    std::printf("\n");
    failures++;
  }
}

// ---- stream builders --------------------------------------------------------

std::vector<Byte> poll(uint16_t addr) {
  return {{(uint8_t)(addr >> 8), true}, {(uint8_t)(addr & 0xFF), true}};
}

void append(std::vector<Byte>& to, const std::vector<Byte>& what) {
  to.insert(to.end(), what.begin(), what.end());
}

std::vector<Byte> ctrl(uint8_t byte) { return {{byte, true}}; }

/// A complete frame cmd..chk (no ETX), data unmarked.
std::vector<Byte> frame(uint8_t cmd, uint16_t sender,
                        const std::vector<uint8_t>& data,
                        bool good_chk = true) {
  uint8_t raw[64];
  const size_t len =
      build_frame(raw, sizeof(raw), cmd, sender, data.data(), data.size());
  std::vector<Byte> out;
  for (size_t i = 0; i < len; i++) out.push_back({raw[i], false});
  if (!good_chk) out.back().byte ^= 0xFF;
  return out;
}

// ---- scenarios
// ---------------------------------------------------------------

void scenario_polls_and_silent_nodes() {
  // Three polls back to back; the first two nodes stay silent (the master
  // moves straight to the next poll hi from the ctrl slot).
  std::vector<Byte> stream;
  append(stream, poll(0x00F9));
  append(stream, poll(0x00FA));
  append(stream, poll(0x41C9));
  append(stream, ctrl(CTRL_ACK));
  append(stream, ctrl(CTRL_ETX));

  Run run;
  run.feed(stream);

  CHECK(run.poll_addresses() ==
        std::vector<uint16_t>({0x00F9, 0x00FA, 0x41C9}));
  // poll positions agree: parser on_poll == tracker entries into WS_CTRL
  check_eq(run.events_of('p'), run.entries_into(WireTracker::WS_CTRL),
           "poll positions");
  CHECK(run.entries_into(WireTracker::WS_CTRL).size() == 3);
  CHECK(run.states.back() == WireTracker::WS_BOUNDARY);
}

void scenario_our_slot_flag() {
  // Poll our address, then another: slot_ours must follow the polled address.
  std::vector<Byte> stream;
  append(stream, poll(MY_ADDR));
  append(stream, ctrl(CTRL_ACK));
  append(stream, poll(0x00FA));
  append(stream, ctrl(CTRL_ACK));

  Run run;
  ExchangeParser parser;
  parser.set_sink(&run.sink);
  parser.set_address(MY_ADDR);
  bool slot_ours_after_first = false, slot_ours_after_second = false;
  for (size_t i = 0; i < stream.size(); i++) {
    run.sink.index = i;
    const uint32_t ts = (uint32_t)(i * 700);
    parser.feed(WireRecord{ts, stream[i].byte,
                           (uint8_t)(stream[i].marked ? WRF_MARKED : 0)});
    run.tracker.track_byte(stream[i].byte, ts, stream[i].marked,
                           run.tracker_hooks);
    run.states.push_back(run.tracker.state());
    if (run.tracker.state() == WireTracker::WS_CTRL) {
      if (i == 1) slot_ours_after_first = run.tracker.slot_ours();
      if (i == 5) slot_ours_after_second = run.tracker.slot_ours();
    }
  }
  CHECK(slot_ours_after_first);
  CHECK(!slot_ours_after_second);
  check_eq(run.events_of('p'), run.entries_into(WireTracker::WS_CTRL),
           "poll positions (our-slot run)");
}

void scenario_frame_in_slot_with_etx() {
  std::vector<Byte> stream;
  append(stream, poll(MY_ADDR));
  append(stream, ctrl(CTRL_ACK));
  append(stream, frame(0x51, 0x000A, {'A', 'B'}));
  append(stream, ctrl(CTRL_ETX));
  append(stream, poll(0x00FA));
  append(stream, ctrl(CTRL_ACK));

  Run run;
  run.feed(stream);

  CHECK(run.events_of('f').size() == 1);
  // frame end agrees: parser on_frame == tracker entries into WS_POST_FRAME
  check_eq(run.events_of('f'), run.entries_into(WireTracker::WS_POST_FRAME),
           "frame end positions");
  check_eq(run.events_of('p'), run.entries_into(WireTracker::WS_CTRL),
           "poll positions (frame run)");
  CHECK(run.states.back() == WireTracker::WS_BOUNDARY);  // trailing ACK
}

void scenario_missing_etx_salvage() {
  // Frame without its ETX, then the next poll hi: both FSMs salvage by
  // treating the pair as the next poll.
  std::vector<Byte> stream;
  append(stream, poll(MY_ADDR));
  append(stream, ctrl(CTRL_ACK));
  append(stream, frame(0x51, 0x000A, {'A'}));
  append(stream, poll(0x00FA));  // no ETX before this poll
  append(stream, ctrl(CTRL_ACK));

  Run run;
  run.feed(stream);

  CHECK(run.events_of('f').size() == 1);
  // the salvage anomaly fires at the same byte the tracker re-enters WS_POLL_HI
  const std::vector<size_t> anomalies = run.events_of('a');
  CHECK(anomalies.size() == 1);
  const std::vector<size_t> poll_hi_entries =
      run.entries_into(WireTracker::WS_POLL_HI);
  CHECK(!poll_hi_entries.empty());
  CHECK(anomalies[0] == poll_hi_entries.back());
  CHECK(run.poll_addresses() == std::vector<uint16_t>({MY_ADDR, 0x00FA}));
}

void scenario_absurd_len_hunt_and_resync() {
  // Declared len 0xFF (> FRAME_MAX_DATA): both FSMs hunt at the same byte,
  // resync on ETX, then parse a clean exchange identically.
  std::vector<Byte> stream;
  append(stream, poll(MY_ADDR));
  append(stream, ctrl(CTRL_ACK));
  append(stream, {{0x51, false}, {0x00, false}, {0x0A, false}, {0xFF, false}});
  append(stream, {{0x11, false}, {0x22, false}});  // garbage while hunting
  append(stream, ctrl(CTRL_ETX));
  append(stream, poll(MY_ADDR));
  append(stream, ctrl(CTRL_ACK));
  append(stream, frame(0x52, 0x000A, {'C'}));
  append(stream, ctrl(CTRL_ETX));

  Run run;
  run.feed(stream);

  // hunt entry agrees: parser AN_FRAME_ABORT == tracker entries into WS_HUNT
  std::vector<size_t> aborts;
  for (const auto& event : run.sink.events)
    if (event.kind == 'a' && event.detail == AN_FRAME_ABORT)
      aborts.push_back(event.index);
  CHECK(aborts.size() == 1);
  check_eq(aborts, run.entries_into(WireTracker::WS_HUNT), "hunt entry");
  // the clean frame after resync is delivered at the same position
  CHECK(run.events_of('f').size() == 1);
  check_eq(run.events_of('f'), run.entries_into(WireTracker::WS_POST_FRAME),
           "frame end after resync");
  CHECK(run.states.back() == WireTracker::WS_BOUNDARY);
}

void scenario_gap_resync() {
  // A gap mid-frame: both FSMs return to the boundary and parse what follows.
  std::vector<Byte> first;
  append(first, poll(MY_ADDR));
  append(first, ctrl(CTRL_ACK));
  append(first, {{0x51, false}, {0x00, false}});  // torn frame start
  std::vector<Byte> second;
  append(second, poll(0x00FA));
  append(second, ctrl(CTRL_ACK));
  append(second, frame(0x53, 0x000A, {'D'}));
  append(second, ctrl(CTRL_ETX));

  Run run;
  ExchangeParser parser;
  parser.set_sink(&run.sink);
  parser.set_address(MY_ADDR);
  size_t index = 0;
  for (const Byte& b : first) {
    run.sink.index = index;
    parser.feed(WireRecord{(uint32_t)(index * 700), b.byte,
                           (uint8_t)(b.marked ? WRF_MARKED : 0)});
    run.tracker.track_byte(b.byte, (uint32_t)(index * 700), b.marked,
                           run.tracker_hooks);
    run.states.push_back(run.tracker.state());
    index++;
  }
  // the gap
  run.sink.index = index;
  parser.feed(WireRecord{(uint32_t)(index * 700), 0, WRF_GAP});
  run.tracker.on_gap();
  run.states.push_back(run.tracker.state());
  run.gap_indices.push_back(index);
  index++;
  for (const Byte& b : second) {
    run.sink.index = index;
    parser.feed(WireRecord{(uint32_t)(index * 700), b.byte,
                           (uint8_t)(b.marked ? WRF_MARKED : 0)});
    run.tracker.track_byte(b.byte, (uint32_t)(index * 700), b.marked,
                           run.tracker_hooks);
    run.states.push_back(run.tracker.state());
    index++;
  }

  CHECK(run.events_of('g').size() == 1);
  CHECK(run.events_of('g')[0] == run.gap_indices[0]);
  CHECK(run.states[run.gap_indices[0]] == WireTracker::WS_BOUNDARY);
  CHECK(run.events_of('f').size() == 1);  // the post-gap frame parsed
  check_eq(run.events_of('f'), run.entries_into(WireTracker::WS_POST_FRAME),
           "frame end after gap");
  CHECK(run.poll_addresses() == std::vector<uint16_t>({MY_ADDR, 0x00FA}));
}

void scenario_grant_and_close_hooks() {
  // The hook seam: grant arming (ENQ pending + master ACK) and the sender
  // close (receipt ACK -> our ETX), each gated by emulating().
  HookLog log;
  log.emulating = true;
  WireTracker tracker;
  tracker.set_address(MY_ADDR);
  TrackerHooks hooks{&log, &hook_emulating, &hook_arm_frame, &hook_arm_ctrl,
                     &hook_void_feed};

  // grant across a gap: ENQ replied, gap, then the master's ACK at boundary
  tracker.track_byte(0x00, 0, true, hooks);    // poll hi
  tracker.track_byte(0xF9, 700, true, hooks);  // poll lo -> our slot
  tracker.note_own_reply(CTRL_ENQ);            // we replied ENQ
  tracker.on_gap();                            // enq_pending_ survives
  CHECK(tracker.enq_pending());
  tracker.track_byte(CTRL_ACK, 5000, true, hooks);  // grant at boundary
  CHECK(log.arm_frame_calls == 1);
  CHECK(log.last_frame_delay == GRANT_FRAME_DELAY_US);
  CHECK(!tracker.enq_pending());

  // the same grant with the kill switch on: no arm, grant stays pending
  HookLog log2;
  log2.emulating = false;
  WireTracker tracker2;
  tracker2.set_address(MY_ADDR);
  TrackerHooks hooks2{&log2, &hook_emulating, &hook_arm_frame, &hook_arm_ctrl,
                      &hook_void_feed};
  tracker2.track_byte(0x00, 0, true, hooks2);
  tracker2.track_byte(0xF9, 700, true, hooks2);
  tracker2.note_own_reply(CTRL_ENQ);
  tracker2.on_gap();
  tracker2.track_byte(CTRL_ACK, 5000, true, hooks2);
  CHECK(log2.arm_frame_calls == 0);
  CHECK(tracker2.enq_pending());  // not consumed — the fire path drops it

  // sender close: a paced frame started, the master receipts it with ACK
  HookLog log3;
  log3.emulating = true;
  WireTracker tracker3;
  tracker3.set_address(MY_ADDR);
  TrackerHooks hooks3{&log3, &hook_emulating, &hook_arm_frame, &hook_arm_ctrl,
                      &hook_void_feed};
  tracker3.note_paced_start();
  CHECK(tracker3.close_owed());
  tracker3.track_byte(CTRL_ACK, 9000, true, hooks3);
  CHECK(log3.arm_ctrl_calls == 1);
  CHECK(log3.last_ctrl_byte == CTRL_ETX);
  CHECK(log3.last_ctrl_delay == FRAME_CLOSE_DELAY_US);
  CHECK(!tracker3.close_owed());

  // a poll pair voids the paced feed through the hook
  CHECK(log3.void_feed_calls == 0);
  tracker3.track_byte(0x00, 10000, true, hooks3);
  tracker3.track_byte(0xFA, 10700, true, hooks3);
  CHECK(log3.void_feed_calls == 1);
}

// ---- pinned divergences (by design)
// ------------------------------------------

void divergence_len_lie() {
  // A frame declaring len 1 but carrying 2 data bytes (the 0x71 len-lie):
  // the parser rescues and delivers; the checksum-blind tracker counts the
  // declared length and hunts on the extra byte. Pinned so a future change
  // must move both sides deliberately.
  std::vector<Byte> stream;
  append(stream, poll(MY_ADDR));
  append(stream, ctrl(CTRL_ACK));
  // cmd, sender, len=1, data[0], data[1] (the lie), chk over all of it
  uint8_t raw[64];
  const uint8_t data[2] = {'X', 'Y'};
  size_t len = build_frame(raw, sizeof(raw), 0x71, 0x41C9, data, 2);
  raw[3] = 1;                              // declare len 1
  raw[len - 1] = checksum8(raw, len - 1);  // chk matches the REAL bytes
  for (size_t i = 0; i < len; i++) stream.push_back({raw[i], false});
  append(stream, ctrl(CTRL_ETX));

  Run run;
  run.feed(stream);

  CHECK(run.events_of('l').size() == 1);                 // parser rescued
  CHECK(run.events_of('f').size() == 1);                 // ...and delivered
  CHECK(run.states.back() == WireTracker::WS_BOUNDARY);  // ETX closed
  bool tracker_hunted = false;
  for (const auto state : run.states)
    if (state == WireTracker::WS_HUNT) tracker_hunted = true;
  CHECK(tracker_hunted);  // the tracker diverged, as designed
}

void divergence_bad_checksum() {
  // Bad checksum: the parser rejects and hunts; the tracker still reaches
  // post-frame at the declared end (it never verifies checksums).
  std::vector<Byte> stream;
  append(stream, poll(MY_ADDR));
  append(stream, ctrl(CTRL_ACK));
  append(stream, frame(0x51, 0x000A, {'A', 'B'}, /*good_chk=*/false));
  append(stream, ctrl(CTRL_ETX));

  Run run;
  run.feed(stream);

  CHECK(run.events_of('b').size() == 1);  // parser rejected
  CHECK(run.events_of('f').empty());
  bool tracker_reached_post_frame = false;
  for (const auto state : run.states)
    if (state == WireTracker::WS_POST_FRAME) tracker_reached_post_frame = true;
  CHECK(tracker_reached_post_frame);                     // divergence pinned
  CHECK(run.states.back() == WireTracker::WS_BOUNDARY);  // ETX resynced both
}

}  // namespace

int main() {
  scenario_polls_and_silent_nodes();
  scenario_our_slot_flag();
  scenario_frame_in_slot_with_etx();
  scenario_missing_etx_salvage();
  scenario_absurd_len_hunt_and_resync();
  scenario_gap_resync();
  scenario_grant_and_close_hooks();
  divergence_len_lie();
  divergence_bad_checksum();
  if (failures == 0)
    std::printf("tracker agreement tests: all checks passed\n");
  else
    std::printf("tracker agreement tests: %d check(s) FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}
