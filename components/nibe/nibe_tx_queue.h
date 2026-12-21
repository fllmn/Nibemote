#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "nibe_frame.h"

namespace esphome::nibe {

/// Fixed allocations, all in DRAM (ISR-visible).
static constexpr size_t TX_QUEUE_N =
    8;  // pending frames deliverable on our polls
static constexpr size_t TX_FRAME_MAX = 64;  // engine frame bytes incl. ETX

/// One queued outbound frame, cmd..checksum (ETX is appended at delivery).
struct PendingTx {
  uint8_t len;
  bool repeatable;  // a request the engine may expire once content arrives
  uint8_t buf[TX_FRAME_MAX - 1];
};

/// The outbound frame queue as one module: task produces, the reply tick (or
/// the host loop) consumes. All occupancy arithmetic — the mod-2N indices, the
/// fenceposts, the repeatable-request expiry — lives here instead of being
/// re-derived at every call site.
///
/// Single-writer discipline (inside the implementation, not at call sites):
/// `head_` is written by the task producer only; `tail_` is written by the
/// tick/loop consumer only (pop, purge, clear); the UART ISR reads both.
/// Indices run mod 2*TX_QUEUE_N over TX_QUEUE_N slots, so full is a count
/// (used >= TX_QUEUE_N), never a head==tail-1 fencepost comparison.
class TxQueue {
 public:
  /// Task producer. False when full (or the length is outside what a slot
  /// carries); the caller logs the drop.
  bool push(const uint8_t* frame, uint8_t len, bool repeatable) {
    if (frame == nullptr || len <= 1 || len > TX_FRAME_MAX - 1) return false;
    const uint32_t head = q_load_(&this->head_);
    const uint32_t tail = q_load_(&this->tail_);
    const uint32_t used = (head + 2 * TX_QUEUE_N - tail) % (2 * TX_QUEUE_N);
    if (used >= TX_QUEUE_N) return false;  // count, never head==tail-1
    PendingTx& slot = this->slots_[head % TX_QUEUE_N];
    slot.len = len;
    slot.repeatable = repeatable;
    memcpy(slot.buf, frame, len);
    q_store_(&this->head_, (head + 1) % (2 * TX_QUEUE_N));
    return true;
  }

  /// Tick/loop consumer: pop the queue head. Pops first — a refused send drops,
  /// never retries. False when empty.
  bool IRAM_ATTR pop(PendingTx* out) {
    const uint32_t head = q_load_(&this->head_);
    const uint32_t tail = q_load_(&this->tail_);
    if ((head - tail + 2 * TX_QUEUE_N) % (2 * TX_QUEUE_N) == 0) return false;
    const PendingTx& pending = this->slots_[tail % TX_QUEUE_N];
    if (pending.len <=
        1)  // only whole frames are queued; the guard cannot fire
      return false;
    *out = pending;
    q_store_(&this->tail_, (tail + 1) % (2 * TX_QUEUE_N));
    return true;
  }

  /// Expire repeatable requests once content has started: pops the leading
  /// repeatable run (the ISR purges for real; the task peeks via live_tail).
  /// `content_started` is the caller's gate (emulating() && screen content).
  void IRAM_ATTR purge_repeatable(bool content_started) {
    if (!content_started) return;
    const uint32_t head = q_load_(&this->head_);
    uint32_t tail = q_load_(&this->tail_);
    const uint32_t tail_start = tail;
    while (head != tail && this->slots_[tail % TX_QUEUE_N].repeatable)
      tail = (tail + 1) % (2 * TX_QUEUE_N);
    if (tail != tail_start) q_store_(&this->tail_, tail);
  }

  /// Task-side peek: the tail after skipping expired repeatables (what the poll
  /// policy and the occupancy queries see).
  uint32_t live_tail(bool content_started) {
    uint32_t tail = q_load_(&this->tail_);
    if (content_started) {
      const uint32_t head = q_load_(&this->head_);
      while (tail != head && this->slots_[tail % TX_QUEUE_N].repeatable)
        tail = (tail + 1) % (2 * TX_QUEUE_N);
    }
    return tail;
  }

  bool empty(bool content_started) {
    return q_load_(&this->head_) == this->live_tail(content_started);
  }

  /// A once-off frame (key, menu reply, clock) is waiting.
  bool has_once(bool content_started) {
    const uint32_t head = q_load_(&this->head_);
    for (uint32_t index = this->live_tail(content_started); index != head;
         index = (index + 1) % (2 * TX_QUEUE_N)) {
      if (!this->slots_[index % TX_QUEUE_N].repeatable) return true;
    }
    return false;
  }

  uint32_t used(bool content_started) {
    return (q_load_(&this->head_) - this->live_tail(content_started) +
            2 * TX_QUEUE_N) %
           (2 * TX_QUEUE_N);
  }

  /// Safety: drop everything (the master stopped polling us).
  void clear() { q_store_(&this->tail_, q_load_(&this->head_)); }

 private:
  PendingTx slots_[TX_QUEUE_N]{};
  volatile uint32_t head_{0}, tail_{0};
};

}  // namespace esphome::nibe
