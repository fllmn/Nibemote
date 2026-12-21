// Plain-C++ tests for the outbound queue module: occupancy arithmetic, the
// repeatable-request expiry, and the capacity fencepost (sim scenario E).
#include <cstdio>
#include <cstring>

#include "nibe_tx_queue.h"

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

/// A distinguishable frame: cmd byte = sequence number.
void make_frame(uint8_t* frame, uint8_t seq, uint8_t len = 5) {
  for (uint8_t i = 0; i < len; i++) frame[i] = (uint8_t)(seq + i);
}

void test_fifo_and_payload() {
  TxQueue queue;
  uint8_t frame[TX_FRAME_MAX];
  make_frame(frame, 0x10);
  CHECK(queue.push(frame, 5, false));
  make_frame(frame, 0x20);
  CHECK(queue.push(frame, 5, true));

  PendingTx out{};
  CHECK(queue.pop(&out));
  CHECK(out.len == 5);
  CHECK(!out.repeatable);
  CHECK(out.buf[0] == 0x10 && out.buf[4] == 0x14);
  CHECK(queue.pop(&out));
  CHECK(out.repeatable);
  CHECK(out.buf[0] == 0x20 && out.buf[4] == 0x24);
  CHECK(!queue.pop(&out));  // drained
}

void test_empty_pop() {
  TxQueue queue;
  PendingTx out{};
  CHECK(!queue.pop(&out));
  CHECK(queue.empty(false));
  CHECK(queue.used(false) == 0);
  CHECK(!queue.has_once(false));
}

void test_capacity_fencepost() {
  // The historical overflow bug lived here: full must be a count
  // (used >= TX_QUEUE_N), never a head==tail-1 comparison.
  TxQueue queue;
  uint8_t frame[TX_FRAME_MAX];
  for (uint8_t i = 0; i < TX_QUEUE_N; i++) {
    make_frame(frame, i);
    CHECK(queue.push(frame, 5, false));
  }
  CHECK(queue.used(false) == TX_QUEUE_N);
  make_frame(frame, 0xEE);
  CHECK(!queue.push(frame, 5, false));  // the 9th frame is refused
  CHECK(queue.used(false) == TX_QUEUE_N);

  // ...and draining makes room again, exactly one slot per pop.
  PendingTx out{};
  CHECK(queue.pop(&out));
  CHECK(out.buf[0] == 0);
  CHECK(queue.push(frame, 5, false));
  CHECK(!queue.push(frame, 5, false));
}

void test_purge_repeatable() {
  TxQueue queue;
  uint8_t frame[TX_FRAME_MAX];
  make_frame(frame, 0x01);
  CHECK(queue.push(frame, 5, true));  // repeatable request
  make_frame(frame, 0x02);
  CHECK(queue.push(frame, 5, true));  // repeatable request
  make_frame(frame, 0x03);
  CHECK(queue.push(frame, 5, false));  // once-off answer behind them

  queue.purge_repeatable(false);  // no content yet: nothing expires
  CHECK(queue.used(false) == 3);

  queue.purge_repeatable(true);  // first content row: the request run pops
  CHECK(queue.used(false) == 1);
  PendingTx out{};
  CHECK(queue.pop(&out));
  CHECK(out.buf[0] == 0x03);  // the once-off survived, in order
  CHECK(!queue.pop(&out));
}

void test_purge_stops_at_once_off() {
  TxQueue queue;
  uint8_t frame[TX_FRAME_MAX];
  make_frame(frame, 0x01);
  CHECK(queue.push(frame, 5, false));  // once-off first
  make_frame(frame, 0x02);
  CHECK(queue.push(frame, 5, true));  // repeatable behind it stays queued
  queue.purge_repeatable(true);
  CHECK(queue.used(false) == 2);  // purge only ever pops from the tail
}

void test_live_tail_and_queries() {
  TxQueue queue;
  uint8_t frame[TX_FRAME_MAX];
  make_frame(frame, 0x01);
  CHECK(queue.push(frame, 5, true));
  make_frame(frame, 0x02);
  CHECK(queue.push(frame, 5, false));

  // Before content: the repeatable request counts.
  CHECK(!queue.empty(false));
  CHECK(queue.used(false) == 2);
  CHECK(queue.has_once(false));

  // After content: the request is dead weight — the queries look past it.
  CHECK(!queue.empty(true));
  CHECK(queue.used(true) == 1);
  CHECK(queue.has_once(true));

  PendingTx out{};
  CHECK(queue.pop(
      &out));  // raw pop takes the tail (the tick purges first in the engine)
  CHECK(out.buf[0] == 0x01);
  CHECK(!queue.empty(true));  // the once-off 0x02 is still queued behind it
  CHECK(queue.has_once(true));
  CHECK(queue.used(true) == 1);
  CHECK(queue.pop(&out));
  CHECK(out.buf[0] == 0x02);
  CHECK(queue.empty(true));
  CHECK(!queue.has_once(true));
  CHECK(queue.used(true) == 0);
}

void test_has_once_skips_repeatables() {
  TxQueue queue;
  uint8_t frame[TX_FRAME_MAX];
  make_frame(frame, 0x01);
  CHECK(queue.push(frame, 5, true));
  make_frame(frame, 0x02);
  CHECK(queue.push(frame, 5, true));
  CHECK(!queue.has_once(false));  // only requests queued
  CHECK(!queue.has_once(true));
  make_frame(frame, 0x03);
  CHECK(queue.push(frame, 5, false));
  CHECK(queue.has_once(false));
  CHECK(queue.has_once(true));
}

void test_clear() {
  TxQueue queue;
  uint8_t frame[TX_FRAME_MAX];
  for (uint8_t i = 0; i < 4; i++) {
    make_frame(frame, i);
    CHECK(queue.push(frame, 5, i % 2 == 0));
  }
  queue.clear();  // the no-poll-timeout safety drop
  CHECK(queue.empty(false));
  CHECK(queue.used(false) == 0);
  PendingTx out{};
  CHECK(!queue.pop(&out));
  // ...and the queue is usable again immediately.
  make_frame(frame, 0x77);
  CHECK(queue.push(frame, 5, false));
  CHECK(queue.pop(&out));
  CHECK(out.buf[0] == 0x77);
}

void test_wraparound() {
  // Mod-2N indices over N slots: exercise many wraps with interleaved
  // push/pop and verify FIFO integrity throughout. Occupancy stays bounded
  // so every push succeeds and the sequence numbers stay comparable.
  TxQueue queue;
  uint8_t frame[TX_FRAME_MAX];
  PendingTx out{};
  unsigned next_push = 0, next_pop = 0;
  for (int round = 0; round < 500; round++) {
    make_frame(frame, (uint8_t)next_push);
    if (queue.push(frame, 5, false)) next_push++;
    while (queue.used(false) >= 4) {
      CHECK(queue.pop(&out));
      CHECK(out.buf[0] == (uint8_t)next_pop);
      next_pop++;
    }
  }
  while (queue.pop(&out)) {
    CHECK(out.buf[0] == (uint8_t)next_pop);
    next_pop++;
  }
  CHECK(next_pop == next_push);
  CHECK(next_push > 100);  // the mod-16 indices really wrapped many times
}

void test_length_guard() {
  TxQueue queue;
  uint8_t frame[TX_FRAME_MAX];
  make_frame(frame, 0x01);
  CHECK(!queue.push(frame, 0, false));
  CHECK(!queue.push(frame, 1, false));
  CHECK(!queue.push(frame, TX_FRAME_MAX, false));  // one over the slot payload
  CHECK(!queue.push(nullptr, 5, false));
  CHECK(queue.empty(false));
}

}  // namespace

int main() {
  test_fifo_and_payload();
  test_empty_pop();
  test_capacity_fencepost();
  test_purge_repeatable();
  test_purge_stops_at_once_off();
  test_live_tail_and_queries();
  test_has_once_skips_repeatables();
  test_clear();
  test_wraparound();
  test_length_guard();
  if (failures == 0)
    std::printf("tx queue tests: all checks passed\n");
  else
    std::printf("tx queue tests: %d check(s) FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}
