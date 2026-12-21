// Plain-C++ characterization tests for snapshot-based display rendering.
#include <cstdio>
#include <string>

#include "nibe_display.h"
#include "nibe_codec.h"

using namespace esphome::nibe;

static int failures = 0;
#define CHECK(condition)                                               \
  do {                                                                 \
    if (!(condition)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
      failures++;                                                      \
    }                                                                  \
  } while (0)

static bool contains(const std::string& text, const std::string& needle) {
  return text.find(needle) != std::string::npos;
}

static DisplaySnapshot panel_snapshot() {
  DisplaySnapshot snapshot;
  snapshot.row2 = " 18.0(18.0)  ";
  snapshot.row3 = " Room <&> ";
  snapshot.row4 = "MENU        12:34  ";
  snapshot.symbol_bytes = {0xA0, 0xC0, 0x89};
  snapshot.symbol_count = 3;
  snapshot.flags =
      decode_symbol_bits(snapshot.symbol_bytes.data(), snapshot.symbol_count);
  snapshot.knob_position = 200;
  snapshot.allow_key_controls = true;
  snapshot.allow_raw_experiments = true;
  return snapshot;
}

static void test_json_fields_and_escaping() {
  const DisplaySnapshot snapshot = panel_snapshot();
  const std::string json = build_display_json(snapshot);
  CHECK(contains(json, "\"v\":\"18.0(18.0)\""));
  CHECK(contains(json, "\"l\":\"Room <&>\""));
  CHECK(contains(json, "\"m\":\"MENU\",\"c\":\"12:34\""));
  CHECK(contains(json, "\"hx\":\"A0 C0 89\""));
  CHECK(contains(json, "\"state\":\"running / fan B\""));
  CHECK(contains(json, "\"k\":200,\"kc\":127}"));

  DisplaySnapshot escaped;
  escaped.row2 = std::string("A\"\\") + char(0x01) + "B";
  const std::string escaped_json = build_display_json(escaped);
  CHECK(contains(escaped_json, "\"v\":\"A\\\"\\\\B\""));
}

static void test_page_capabilities_and_content() {
  const DisplaySnapshot panel = panel_snapshot();
  const std::string panel_page = build_display_page(panel);
  CHECK(contains(panel_page, "<div class=bank>"));
  CHECK(contains(panel_page, "id=raw"));
  CHECK(contains(panel_page, "transform:rotate(54deg)"));
  CHECK(contains(panel_page, "A0 C0 89"));
  CHECK(contains(panel_page, "Room &lt;&amp;&gt;"));

  DisplaySnapshot room = panel;
  room.allow_raw_experiments = false;
  room.knob_position = 103;
  room.knob_center = 103;
  const std::string room_page = build_display_page(room);
  CHECK(contains(room_page, "<div class=bank>"));
  CHECK(!contains(room_page, "id=raw"));
  CHECK(contains(room_page, "transform:rotate(0deg)"));
  CHECK(contains(room_page, "(d.k-d.kc)*3/4"));
  CHECK(contains(room_page, "id=hx"));
  CHECK(contains(room_page, "A0 C0 89"));
  CHECK(contains(build_display_json(room), "\"k\":103,\"kc\":103}"));

  DisplaySnapshot disabled = panel;
  disabled.allow_key_controls = false;
  disabled.allow_raw_experiments = false;
  const std::string disabled_page = build_display_page(disabled);
  CHECK(!contains(disabled_page, "<div class=bank>"));
  CHECK(!contains(disabled_page, "id=raw"));

  DisplaySnapshot empty;
  CHECK(contains(build_display_page(empty), "-- no display data yet --"));
  CHECK(!contains(build_display_page(empty), "<div class=bank>"));
}

static void test_snapshot_symbol_bounds() {
  DisplaySnapshot snapshot;
  snapshot.symbol_bytes = {0xAA, 0xBB, 0xCC};
  snapshot.symbol_count = 2;
  CHECK(snapshot.symbols_len() == 2);
  CHECK(snapshot.symbol(0) == 0xAA);
  CHECK(snapshot.symbol(1) == 0xBB);
  CHECK(snapshot.symbol(2) == 0);  // bytes beyond symbol_count are not visible
  CHECK(snapshot.symbol(99) == 0);
}

int main() {
  test_json_fields_and_escaping();
  test_page_capabilities_and_content();
  test_snapshot_symbol_bounds();
  if (failures == 0)
    std::printf("display tests: all checks passed\n");
  else
    std::printf("display tests: %d check(s) FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}
