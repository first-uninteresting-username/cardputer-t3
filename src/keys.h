#pragma once
#include <cstdint>
#include <vector>

enum class KeyCode : uint8_t { Char, Enter, Back, Tab, Esc, Up, Down, PageUp, PageDown };

struct Key {
  KeyCode code = KeyCode::Char;
  uint32_t ch = 0;
  bool ctrl = false, fn = false;
};

// Turns the keyboard matrix into key presses, with repeat for held keys.
class Keys {
 public:
  void poll(std::vector<Key>& out);

 private:
  std::vector<uint16_t> held_;
  Key repeat_;
  uint16_t repeatPos_ = 0xFFFF;
  uint32_t repeatAt_ = 0;
};
