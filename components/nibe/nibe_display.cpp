#include "nibe_display.h"
#include "nibe_codec.h"

#include <cstdio>

namespace esphome::nibe {

static size_t web_append_escaped(std::string& output, const char* text) {
  for (const char* cursor = text; *cursor; cursor++) {
    switch (*cursor) {
      case '&':
        output += "&amp;";
        break;
      case '<':
        output += "&lt;";
        break;
      case '>':
        output += "&gt;";
        break;
      default:
        output += *cursor;
    }
  }
  return output.size();
}

// Minimal JSON string escaper (rows are already UTF-8).
static void json_str_(std::string& output, const char* text) {
  output += '"';
  for (const char* cursor = text; *cursor; cursor++) {
    unsigned char byte = static_cast<unsigned char>(*cursor);
    if (byte == '"' || byte == '\\') {
      output += '\\';
      output += static_cast<char>(byte);
    } else if (byte < 0x20) {
      continue;  // control bytes: dropped
    } else {
      output += static_cast<char>(byte);
    }
  }
  output += '"';
}

// symbol strip as space-separated hex — the JSON and the page share the format
static void append_symbol_hex_(std::string& output,
                               const DisplaySnapshot& snapshot) {
  char hex_buffer[8];
  for (uint8_t symbol_index = 0; symbol_index < snapshot.symbols_len();
       symbol_index++) {
    snprintf(hex_buffer, sizeof(hex_buffer), "%s%02X", symbol_index ? " " : "",
             static_cast<unsigned>(snapshot.symbol(symbol_index)));
    output += hex_buffer;
  }
}

// decoded row-1 flags as a stable-named JSON object; the web page and HA
// entities share the names
static void append_symbol_json_(std::string& output, uint32_t flags) {
  output += "\"sym\":{";
  bool first = true;
  for (size_t symbol_index = 0; symbol_index < SYMBOL_BIT_COUNT;
       symbol_index++) {
    const SymbolBit& entry = SYMBOL_BITS[symbol_index];
    if (entry.flag == SYM_NONE) {
      continue;
    }
    if (!first) {
      output += ',';
    }
    first = false;
    output += '"';
    output += entry.json;
    output += "\":";
    output += (flags & symbol_mask(entry.flag)) ? "true" : "false";
  }
  output += '}';
}

// Builds the JSON screen state served at /j (polled by the page script).
std::string build_display_json(const DisplaySnapshot& snapshot) {
  std::string row2 = snapshot.row2;
  std::string row3 = snapshot.row3;
  std::string row4 = snapshot.row4;
  auto trim = [](const std::string& text) -> std::string {
    size_t start = text.find_first_not_of(' ');
    if (start == std::string::npos) {
      return "";
    }
    size_t end = text.find_last_not_of(' ');
    return text.substr(start, end - start + 1);
  };
  row2 = trim(row2);
  row3 = trim(row3);
  std::string row4_left = row4, row4_right;
  size_t double_space_pos = row4.find("  ");
  if (double_space_pos != std::string::npos) {
    row4_left = row4.substr(0, double_space_pos);
    size_t end = row4.find_last_not_of(' ');
    size_t start = row4.find_first_not_of(' ', double_space_pos);
    if (start != std::string::npos && end != std::string::npos &&
        end >= start) {
      row4_right = row4.substr(start, end - start + 1);
    }
  }

  std::string output;
  output.reserve(320);
  output += "{\"v\":";
  json_str_(output, row2.c_str());
  output += ",\"l\":";
  json_str_(output, row3.c_str());
  output += ",\"m\":";
  json_str_(output, row4_left.c_str());
  output += ",\"c\":";
  json_str_(output, row4_right.c_str());
  output += ",\"hx\":\"";
  append_symbol_hex_(output, snapshot);
  output += "\",";
  append_symbol_json_(output, snapshot.symbol_flags());
  char state_buffer[48];
  describe_symbol_state(snapshot.symbol_flags(), state_buffer,
                        sizeof(state_buffer));
  output += ",\"state\":";
  json_str_(output, state_buffer);
  char text_buffer[64];
  snprintf(text_buffer, sizeof(text_buffer), ",\"k\":%u,\"kc\":%u}",
           static_cast<unsigned>(snapshot.knob()),
           static_cast<unsigned>(snapshot.knob_center));
  output += text_buffer;
  return output;
}

std::string build_display_page(const DisplaySnapshot& snapshot) {
  // the master pads the rows with spaces; trim for rendering
  auto trim = [](const std::string& text) -> std::string {
    size_t start = text.find_first_not_of(' ');
    if (start == std::string::npos) {
      return "";
    }
    size_t end = text.find_last_not_of(' ');
    return text.substr(start, end - start + 1);
  };
  std::string row2 = trim(snapshot.row2);
  std::string row3 = trim(snapshot.row3);
  std::string row4 = snapshot.row4;

  // symbol strip state (decoded once in nibe_codec; the table in SYMBOL_BITS is
  // the single source)
  const uint32_t symbol_flags = snapshot.symbol_flags();
  bool running = symbol_flags & symbol_mask(SYM_COMPRESSOR_RUNNING);
  bool fan_a = symbol_flags & symbol_mask(SYM_FAN_A);
  bool fan_b = symbol_flags & symbol_mask(SYM_FAN_B);
  bool hot_water_on = symbol_flags & symbol_mask(SYM_HOT_WATER);
  bool hot_water_a = symbol_flags & symbol_mask(SYM_HOT_WATER_A);
  bool hot_water_b = symbol_flags & symbol_mask(SYM_HOT_WATER_B);
  bool pump_on = symbol_flags & symbol_mask(SYM_PUMP);
  bool heat_on = symbol_flags & symbol_mask(SYM_HEATING);
  bool defrost_on = symbol_flags & symbol_mask(SYM_DEFROST);
  // addition heater I/II/III bits remain unmapped and stay dim

  // row 4: split "menu        clock" into left/right values
  std::string row4_left, row4_right;
  size_t double_space_pos = row4.find("  ");
  if (double_space_pos == std::string::npos) {
    row4_left = row4;
  } else {
    row4_left = row4.substr(0, double_space_pos);
    size_t end = row4.find_last_not_of(' ');
    size_t start = row4.find_first_not_of(' ', double_space_pos);
    if (start != std::string::npos && end != std::string::npos &&
        end >= start) {
      row4_right = row4.substr(start, end - start + 1);
    }
  }

  std::string page;
  page.reserve(5400);
  page +=
      "<!doctype html><html><head><meta charset=\"utf-8\">"
      "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
      "<title>VVM300</title><style>"
      "body{background:#191919;color:#bbb;font-family:sans-serif;display:flex;"
      "flex-direction:column;align-items:center;padding-top:24px;margin:0}"
      ".lcd{background:#04140a;border:16px solid #333;border-radius:20px;"
      "padding:20px 28px 24px;width:40ch;box-shadow:0 0 24px #000}"
      ".lcd *{font-family:monospace}"
      ".syms{display:grid;grid-template-columns:repeat(6,1fr);font-size:26px;"
      "margin-bottom:12px;text-shadow:0 0 10px #3aff5e66}"
      ".syms>div{display:flex;flex-direction:column;align-items:center}"
      ".ann{font-size:15px;font-weight:bold;min-height:18px;margin-bottom:3px;"
      "letter-spacing:2px;white-space:nowrap}"
      ".ann .lit{color:#ffdf3a}.ann .dim{color:#153a15}"
      ".on{color:#3aff5e}.off{opacity:.16;filter:grayscale(1)}"
      ".row1{font:bold 52px monospace;color:#3aff5e;text-align:center;"
      "margin:12px 0;min-height:68px;text-shadow:0 0 16px "
      "#3aff5e55;white-space:pre}"
      ".row2{font:bold 30px monospace;color:#3aff5e;text-align:left;"
      "margin:4px 0;min-height:40px;text-shadow:0 0 12px "
      "#3aff5e44;white-space:pre}"
      ".row3{font:bold 30px monospace;color:#3aff5e;display:flex;"
      "justify-content:space-between;margin:4px 0;min-height:40px;"
      "text-shadow:0 0 12px #3aff5e44;white-space:pre}"
      ".hex{margin-top:28px;font:26px monospace;color:#8ab}"
      ".hex b{color:#fff}"
      "table{margin-top:20px;border-collapse:collapse;font:24px monospace}"
      "td{padding:4px 20px;color:#7a8;border-bottom:1px solid "
      "#222;text-align:left}"
      "td.bit{color:#9bd}"
      "tr.on td{color:#3aff5e}"
      "td.unk{color:#e55}"
      // ---- button bank: three columns, width fit-content (a fixed 40ch
      // overflowed rightward) ----
      ".bank{display:flex;justify-content:space-between;"
      "margin-top:28px;gap:12px}"
      ".bcol{display:flex;flex-direction:column;align-items:center;gap:10px}"
      ".btn{display:flex;align-items:center;justify-content:center;width:92px;"
      "height:56px;font:bold 24px monospace;color:#dfdfdf;background:#2a2a2a;"
      "border:3px solid #444;border-radius:12px;text-decoration:none;"
      "user-select:none;box-shadow:0 3px 0 #111}"
      ".btn:active{background:#3a3a3a;transform:translateY(2px);box-shadow:0 "
      "1px 0 #111}"
      ".btn.idle{color:#666;border-style:dashed;background:#202020;box-shadow:"
      "none}"
      ".knobwrap{display:flex;align-items:center;gap:8px}"
      ".knobbtn{width:52px;height:52px;font-size:26px;border-radius:50%}"
      ".knob{width:84px;height:84px;border-radius:50%;background:radial-"
      "gradient("
      "circle at 35% 35%,#3c3c3c,#181818);border:4px solid "
      "#555;position:relative;"
      "box-shadow:0 0 0 4px #101010,0 4px 10px #000}"
      ".knob .marker{position:absolute;left:50%;top:6px;width:6px;height:24px;"
      "background:#9fdca6;border-radius:3px;transform-origin:3px 36px}"
      ".banknote{margin-top:14px;font:16px sans-serif;color:#667}"
      "</style></head><body><div class=lcd>"

      // ---- symbol strip: annotation line above each symbol ----
      "<div class=syms>"
      // Kompressorsymbol A/B
      "<div class=col><div class=ann><span id=cA class=";
  page += fan_a ? "'lit'>A</span>" : "'dim'>A</span>";
  page += " <span id=cB class=";
  page += fan_b ? "'lit'>B</span>" : "'dim'>B</span>";
  page += "</div><div data-sym='compressor_running' class=";
  page +=
      running ? "'on'>&#127744;</div></div>" : "'off'>&#127744;</div></div>";

  // Tillsatssymbol I/II/III (bits unmapped: annotations stay dim)
  page +=
      "<div class=col><div class=ann><span class='dim'>I II III</span>"
      "</div><div class='off'>&#9889;</div></div>";

  // Varmvattensymbol A/B
  page += "<div class=col><div class=ann><span id=hA class=";
  page += hot_water_a ? "'lit'>A</span>" : "'dim'>A</span>";
  page += " <span id=hB class=";
  page += hot_water_b ? "'lit'>B</span>" : "'dim'>B</span>";
  page += "</div><div data-sym='hot_water' class=";
  page += hot_water_on ? "'on'>&#128703;</div></div>"
                       : "'off'>&#128703;</div></div>";

  // Cirkulationspumpsymbol
  page +=
      "<div class=col><div class=ann>&nbsp;</div><div data-sym='pump' class=";
  page +=
      pump_on ? "'on'>&#128260;</div></div>" : "'off'>&#128260;</div></div>";

  // Värmesystemsymbol
  page +=
      "<div class=col><div class=ann>&nbsp;</div><div data-sym='heating' "
      "class=";
  page +=
      heat_on ? "'on'>&#127968;</div></div>" : "'off'>&#127968;</div></div>";

  // Avfrostningssymbol (b2.0, decoded)
  page +=
      "<div class=col><div class=ann>&nbsp;</div><div data-sym='defrost' "
      "class=";
  page +=
      defrost_on ? "'on'>&#10052;</div></div>" : "'off'>&#10052;</div></div>";
  page += "</div>";
  // row 2: value — centered, larger
  page += "<div class=row1 id=rv>";
  web_append_escaped(page, row2.c_str());
  // row 3: label — left
  page += "</div><div class=row2 id=rl>";
  web_append_escaped(page, row3.c_str());
  // row 4: menu left, clock right
  page += "</div><div class=row3><span id=rm>";
  web_append_escaped(page, row4_left.c_str());
  page += "</span><span id=rc>";
  web_append_escaped(page, row4_right.c_str());
  page += "</span></div></div>";

  // Both node profiles have the same physical button bank. Key visibility is
  // an explicit opt-in; the selected firmware supplies the knob's center and
  // command semantics rather than changing the hardware rendering.
  if (snapshot.allow_key_controls) {
    // ---- button bank: col 1 placeholders, col 2 knob, col 3 plus/minus/enter
    // (fetch() actions) ---- one detent (12 placements) = 9 degrees
    char knob_rotation_css[48];
    int knob_degrees = static_cast<int>(snapshot.knob()) -
                       static_cast<int>(snapshot.knob_center);
    knob_degrees = knob_degrees * 3 / 4;
    snprintf(knob_rotation_css, sizeof(knob_rotation_css),
             "\"transform:rotate(%ddeg)\"", knob_degrees);
    page +=
        "<div class=bank>"
        "<div class=bcol>"
        "<div class=\"btn idle\" onclick=\"k('b1')\">&mdash;</div>"
        "<div class=\"btn idle\" onclick=\"k('b2')\">&mdash;</div>"
        "<div class=\"btn idle\" onclick=\"k('b3')\">&mdash;</div>"
        "</div>"
        "<div class=bcol><div class=knobwrap>"
        "<div class=\"btn knobbtn\" onclick=\"k('kl')\">&#10226;</div>"
        "<div class=knob><div class=marker style=";
    page += knob_rotation_css;
    page +=
        "></div></div>"
        "<div class=\"btn knobbtn\" onclick=\"k('kr')\">&#10227;</div>"
        "</div></div>"
        "<div class=bcol>"
        "<div class=btn onclick=\"k('plus')\">&plus;</div>"
        "<div class=btn onclick=\"k('minus')\">&minus;</div>"
        "<div class=btn onclick=\"k('enter')\">OK</div>"
        "</div>"
        "</div>"
        "<div class=banknote>keys deliver on the next bus poll; the display "
        "updates as content changes</div>";
  }

  page += "<div class=hex>symbol strip raw: <b id=hx>";
  // raw bytes
  if (snapshot.symbols_len() == 0) {
    page += "-- no display data yet --";
  } else {
    append_symbol_hex_(page, snapshot);
  }
  page += "</b></div>";

  // Raw experiments are separately gated: the room-unit profile never exposes
  // this path.
  if (snapshot.allow_raw_experiments) {
    // frame experiment: the page strips non-hex and sends pairs; the device
    // appends the XOR-8.
    page +=
        "<div class=hex>frame (hex, XOR added) <input id=raw size=24 "
        "placeholder='72 00 F9 02 05 11'> "
        "<button onclick=r()>send</button></div>";
  }

  // bit table for matching yet-unknown symbols
  page += "<table>";
  char text_buffer[64];
  for (size_t symbol_index = 0; symbol_index < SYMBOL_BIT_COUNT;
       symbol_index++) {
    const SymbolBit& entry = SYMBOL_BITS[symbol_index];
    bool is_on = (snapshot.symbol(entry.byte) >> entry.bit) & 1;
    bool confirmed_unmapped = !entry.confirmed && entry.label[0] == '?';
    snprintf(text_buffer, sizeof(text_buffer),
             "<tr class=%s data-b='%u.%u'><td class=bit>b%u.%u</td><td",
             is_on ? "on" : "off", static_cast<unsigned>(entry.byte),
             static_cast<unsigned>(entry.bit),
             static_cast<unsigned>(entry.byte),
             static_cast<unsigned>(entry.bit));
    page += text_buffer;
    if (confirmed_unmapped) {
      page += " class=unk";
    }
    page += ">";
    web_append_escaped(page, entry.label);
    page += is_on ? " &lt;ON&gt;</td></tr>" : "</td></tr>";
  }
  page += "</table>";
  page +=
      "<div class=hex>&#9889; I/II/III and &#10052; are shown dim until their "
      "bits are mapped — "
      "watch the red ? bits and report which panel symbol lit up</div>";

  // ---- live update: /j poll every 1000 ms; any press switches to 2 s of 120
  // ms fast polling ----
  page +=
      "<script>"
      "var busy=false,fastUntil=0;"
      "function k(a){fetch('/?k='+a);fastUntil=Date.now()+2000;tick();}"
      "function r(){var e=document.getElementById('raw');"
      "var v=e.value.replace(/[^0-9a-fA-F]/g,'');"
      "if(v.length&&v.length%2===0){fetch('/?k=frame&hex='+v);e.value='';}}"
      "function s(i,v){var "
      "e=document.getElementById(i);if(e&&e.textContent!=v)e.textContent=v;}"
      "function loop(){"
      "if(busy)return;"
      "var wait=(Date.now()<fastUntil)?120:1000;"
      "setTimeout(tick,wait);"
      "}"
      "function tick(){"
      "if(busy){loop();return;}"
      "busy=true;"
      "fetch('/j').then(function(r){return r.json();}).then(function(d){"
      "s('rv',d.v);s('rl',d.l);s('rm',d.m);s('rc',d.c);s('hx',d.hx);"
      "var st=document.querySelector('.marker');"
      "if(st)st.style.transform='rotate('+((d.k-d.kc)*3/4)+'deg)';"
      "function sym(n){return d.sym&&d.sym[n];}"
      "function cls(i,on){var "
      "e=document.getElementById(i);if(e)e.className=on?'lit':'dim';}"
      "cls('cA',sym('fan_speed_a'));cls('cB',sym('fan_speed_b'));cls('hA',sym('"
      "hot_water_a'));cls('hB',sym('hot_water_b'));"
      "var sn=document.querySelectorAll('[data-sym]');"
      "for(var "
      "i=0;i<sn.length;i++){sn[i].className=sym(sn[i].getAttribute('data-sym'))"
      "?'on':'off';}"
      "var b=d.hx.split(' ');var by=[];"
      "for(var i=0;i<b.length;i++)by[i]=parseInt(b[i],16)||0;"
      "function bit(o,m){return by.length>o&&(by[o]&m)!=0;}"
      "var nodes=document.querySelectorAll('[data-b]');"
      "for(var i=0;i<nodes.length;i++){"
      "var p=nodes[i].getAttribute('data-b').split('.');"
      "var o=parseInt(p[0],10),t=parseInt(p[1],10);"
      "nodes[i].className=(by.length>o&&((by[o]>>t)&1)==1)?'on':'off';"
      "}"
      "busy=false;loop();"
      "}).catch(function(){busy=false;loop();});"
      "}"
      "loop();"
      "</script>";
  page += "</body></html>";
  return page;
}

}  // namespace esphome::nibe
