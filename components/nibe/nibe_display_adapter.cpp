#include "nibe_bus.h"

#ifdef USE_NIBE_DISPLAY_WEB

namespace esphome::nibe {

static const char* const TAG = "nibe";
static constexpr uint8_t WEB_KNOB_STEP = 12;
static const uint8_t WEB_KEY_PLUS = 0x01;
static const uint8_t WEB_KEY_MINUS = 0x02;
static const uint8_t WEB_KEY_ENTER = 0x04;

static_assert(DisplaySnapshot::SYMBOL_CAPACITY == ScreenState::SYM_CAP);

DisplaySnapshot NibeBus::display_snapshot_() {
  DisplaySnapshot snapshot;
  snapshot.row2 = this->screen_.row(2);
  snapshot.row3 = this->screen_.row(3);
  snapshot.row4 = this->screen_.row(4);
  snapshot.symbol_count = this->screen_.symbols_len();
  for (size_t symbol_index = 0; symbol_index < snapshot.symbol_bytes.size();
       symbol_index++)
    snapshot.symbol_bytes[symbol_index] = this->screen_.symbol(symbol_index);
  snapshot.flags = this->screen_.symbol_flags();
  snapshot.knob_position = this->screen_.knob();
  // The web bank stays panel-only: its unrestricted dial is not the RE 10's
  // range-limited HA knob entity. Panel web buttons follow the same opt-in.
  snapshot.allow_panel_controls =
      this->profile_.allow_panel_controls && this->key_controls_enabled_();
  snapshot.allow_raw_experiments = this->profile_.allow_raw_experiments;
  return snapshot;
}

DisplaySnapshot NibeBus::display_snapshot_trampoline_(void* context) {
  return static_cast<NibeBus*>(context)->display_snapshot_();
}

void NibeBus::web_action_trampoline_(void* context, const std::string& action) {
  static_cast<NibeBus*>(context)->web_handle_action_(action);
}

void NibeBus::web_raw_trampoline_(void* context, const std::string& hex_text,
                                  bool add_checksum) {
  static_cast<NibeBus*>(context)->web_handle_raw_(hex_text, add_checksum);
}

void NibeBus::web_handle_action_(const std::string& action) {
  if (!this->profile_.allow_panel_controls || !this->key_controls_enabled_()) {
    ESP_LOGW(TAG, "profile %s has panel web controls disabled",
             this->profile_.name);
    return;
  }
  if (action == "plus") {
    ESP_LOGI(TAG, "display-web: plus");
    this->queue_key(WEB_KEY_PLUS);
  } else if (action == "minus") {
    ESP_LOGI(TAG, "display-web: minus");
    this->queue_key(WEB_KEY_MINUS);
  } else if (action == "enter") {
    ESP_LOGI(TAG, "display-web: enter");
    this->queue_key(WEB_KEY_ENTER);
  } else if (action == "kl") {  // knob one detent counter-clockwise
    uint8_t new_position = this->screen_.knob() > WEB_KNOB_STEP
                               ? this->screen_.knob() - WEB_KNOB_STEP
                               : 0;
    ESP_LOGI(TAG, "display-web: knob left -> %u", (unsigned)new_position);
    this->set_knob_placement(new_position);
  } else if (action == "kr") {  // knob one detent clockwise
    uint8_t new_position = this->screen_.knob() < 255 - WEB_KNOB_STEP
                               ? this->screen_.knob() + WEB_KNOB_STEP
                               : 255;
    ESP_LOGI(TAG, "display-web: knob right -> %u", (unsigned)new_position);
    this->set_knob_placement(new_position);
  } else if (action == "b1" || action == "b2" || action == "b3") {
    // reserved buttons: no function yet (slots for future page actions)
    ESP_LOGI(TAG, "display-web: %s (reserved, no action)", action.c_str());
  }
}

/// `?k=frame&hex=..` appends the XOR-8; `?k=raw&hex=..` sends the bytes
/// verbatim (checksum experiments).
void NibeBus::web_handle_raw_(const std::string& hex_text, bool add_checksum) {
  if (!this->profile_.allow_raw_experiments) {
    ESP_LOGW(TAG, "profile %s has no raw-frame experiment path",
             this->profile_.name);
    return;
  }
  uint8_t frame[TX_FRAME_MAX];
  size_t frame_length = parse_hex_bytes(hex_text.c_str(), frame, sizeof(frame));
  if (frame_length == 0) {
    ESP_LOGW(TAG, "display-web: frame rejected (empty or not hex pairs)");
    return;
  }
  if (add_checksum) {
    size_t framed_length = 0;
    if (frame_length < 4 ||
        !append_checksum(frame, frame_length, sizeof(frame), &framed_length)) {
      ESP_LOGW(TAG,
               "display-web: frame rejected (need cmd+sender+len before the "
               "checksum, or too long)");
      return;
    }
    frame_length = framed_length;
  }
  if (!this->queue_raw_(frame, frame_length))
    ESP_LOGW(TAG, "display-web: frame not queued (unarmed or length %u)",
             (unsigned)frame_length);
}

void NibeBus::serve_display_web() {
  const DisplayWebHooks hooks{
      this,
      &NibeBus::display_snapshot_trampoline_,
      &NibeBus::web_action_trampoline_,
      &NibeBus::web_raw_trampoline_,
  };
  this->display_web_.serve(hooks);
}

}  // namespace esphome::nibe

#endif  // USE_NIBE_DISPLAY_WEB
