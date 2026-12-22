#pragma once

#include <stdint.h>

#include "nibe_profile.h"

namespace esphome::nibe {

/// The kinds of transmission the emulator can attempt. Wire mechanics (the
/// poll reply, delivering a queued frame, the trailing push receipt) carry no
/// capability of their own — they are gated by emulating() alone.
enum class TxRequest : uint8_t {
  POLL_REPLY,
  QUEUED_FRAME,
  PUSH_RECEIPT,
  KEY,
  KNOB,
  REGISTER_READ,
  STATE_QUERY,
  RAW_FRAME,
  ANNOUNCE,
  MENU_REPLY,
  CLOCK_REPLY,
  REGISTER_ANSWER,
  TEMP_REPORT,
};

enum class TxRefusal : uint8_t {
  NONE,
  CAPABILITY_OFF,  // the profile (or the resolved config opt-in) forbids it
  NOT_EMULATING,   // the TX gate (intent AND transmit-capable AND armed) is off
};

struct TxDecision {
  bool allowed;
  TxRefusal refusal;
};

/// The TX safety policy as one module. Every capability the emulator can
/// transmit under is resolved here, once, against the immutable node profile
/// (ADR-0005) and the config opt-ins; call sites ask one question — may this
/// request kind transmit while the hub's emulating() conjunction holds?
///
/// The conjunction itself (ADR-0002: intent AND transmit-capable AND armed)
/// stays at the hub seam as an ISR-safe inline — the ISR paths (ADR-0001)
/// never cross into this module; they use emulating() directly. This module is
/// task-side, plain C++, and the full matrix is unit-testable.
///
/// Refusal order matches the historic call sites: the capability is checked
/// before the arm gate, so a disabled capability is reported as such even when
/// the emulator is also unarmed.
class TxPolicy {
 public:
  explicit TxPolicy(const NodeProfile& profile) : profile_(profile) {}

  // ---- config opt-ins, resolved against the profile (task side) ------------
  void set_key_controls(bool enable) {
    this->key_controls_ = resolve_key_controls(this->profile_, enable);
  }
  void set_menu_reply(bool enable) {
    this->menu_reply_ = resolve_menu_reply(this->profile_, enable);
  }
  void set_clock_reply(bool enable) {
    this->clock_reply_ = resolve_clock_reply(this->profile_, enable);
  }
  void set_temp_probe(bool on) {
    this->temp_probe_ = resolve_temperature_report(this->profile_, on);
  }

  bool key_controls_enabled() const {
    return resolve_key_controls(this->profile_, this->key_controls_);
  }
  bool menu_reply_enabled() const {
    return resolve_menu_reply(this->profile_, this->menu_reply_);
  }
  bool clock_reply_enabled() const {
    return resolve_clock_reply(this->profile_, this->clock_reply_);
  }
  bool temperature_answer_enabled() const {
    return resolve_temperature_report(this->profile_, this->temp_probe_);
  }

  /// The capability behind one request kind, independent of the arm gate.
  bool capability_for(TxRequest request) const {
    switch (request) {
      case TxRequest::POLL_REPLY:
      case TxRequest::QUEUED_FRAME:
      case TxRequest::PUSH_RECEIPT:
        return true;  // wire mechanics: emulating() alone gates these
      case TxRequest::KEY:
      case TxRequest::KNOB:
        return this->key_controls_enabled();
      case TxRequest::REGISTER_READ:
      case TxRequest::STATE_QUERY:
        return this->profile_.allow_panel_experiments;
      case TxRequest::RAW_FRAME:
        return this->profile_.allow_raw_experiments;
      case TxRequest::ANNOUNCE:
        return this->profile_.allow_content_request;
      case TxRequest::MENU_REPLY:
        return this->menu_reply_enabled();
      case TxRequest::CLOCK_REPLY:
        return this->clock_reply_enabled();
      case TxRequest::REGISTER_ANSWER:
        return this->profile_.allow_register_answers;
      case TxRequest::TEMP_REPORT:
        return this->temperature_answer_enabled();
    }
    return false;  // unknown request kind: default-deny
  }

  /// One question, one answer. `emulating` is the hub's ISR-safe conjunction,
  /// evaluated by the caller and passed in.
  TxDecision allow(TxRequest request, bool emulating) const {
    if (!this->capability_for(request))
      return {false, TxRefusal::CAPABILITY_OFF};
    if (!emulating) return {false, TxRefusal::NOT_EMULATING};
    return {true, TxRefusal::NONE};
  }

 private:
  const NodeProfile& profile_;
  bool key_controls_{false};
  bool menu_reply_{false};
  bool clock_reply_{false};
  bool temp_probe_{false};
};

}  // namespace esphome::nibe
