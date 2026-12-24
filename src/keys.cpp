#include "keys.h"

#include <M5Cardputer.h>

#include <algorithm>

#include "core/text.h"

void Keys::poll(std::vector<Key>& out) {
  auto& kb = M5Cardputer.Keyboard;
  bool shift = false, fn = false, ctrl = false, alt = false;
  std::vector<uint16_t> now;
  for (auto& at : kb.keyList()) {
    uint8_t v = kb.getKeyValue(at).value_first;
    if (v == KEY_FN) fn = true;
    else if (v == KEY_LEFT_SHIFT) shift = true;
    else if (v == KEY_LEFT_CTRL) ctrl = true;
    else if (v == KEY_LEFT_ALT || v == KEY_OPT) alt = true;
    else now.push_back(at.y << 8 | at.x);
  }
  uint32_t t = millis();
  for (uint16_t pos : now) {
    if (std::find(held_.begin(), held_.end(), pos) != held_.end()) continue;
    Point2D_t at;
    at.x = pos & 255;
    at.y = pos >> 8;
    auto kv = kb.getKeyValue(at);
    Key k;
    k.ctrl = ctrl;
    k.fn = fn;
    uint8_t v = kv.value_first;
    if (v == KEY_ENTER) k.code = KeyCode::Enter;
    else if (v == KEY_BACKSPACE) k.code = KeyCode::Back;
    else if (v == KEY_TAB) k.code = KeyCode::Tab;
    else if (fn && v == '`') k.code = KeyCode::Esc;
    else if (fn && v == ';') k.code = KeyCode::Up;
    else if (fn && v == '.') k.code = KeyCode::Down;
    else if (fn && v == ',') k.code = KeyCode::PageUp;
    else if (fn && v == '/') k.code = KeyCode::PageDown;
    else {
      char c = shift ? kv.value_second : kv.value_first;
      uint32_t pl = alt ? polishLetter(c) : 0;
      k.ch = pl ? pl : (uint8_t)c;
    }
    out.push_back(k);
    repeat_ = k;
    repeatPos_ = pos;
    repeatAt_ = t + 400;
  }
  held_ = now;
  bool still = std::find(now.begin(), now.end(), repeatPos_) != now.end();
  // Enter must never repeat: it sends messages.
  if (still && (int32_t)(t - repeatAt_) >= 0 && repeat_.code != KeyCode::Enter && repeat_.code != KeyCode::Esc &&
      repeat_.code != KeyCode::Tab && !repeat_.ctrl) {
    out.push_back(repeat_);
    repeatAt_ = t + 60;
  }
}
