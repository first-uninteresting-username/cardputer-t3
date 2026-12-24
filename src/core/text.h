#pragma once
#include <cstdint>
#include <string>

// Decodes the code point at `i` and moves past it. Broken bytes decode as U+FFFD.
uint32_t utf8Next(const std::string& s, size_t& i);
void utf8Append(std::string& out, uint32_t cp);
// Removes the last code point.
void utf8Pop(std::string& s);
size_t utf8Length(const std::string& s);
// The first `n` code points, ending in ".." when something was cut.
std::string ellipsize(const std::string& s, size_t n);

// Rewrites text to what the bundled font can draw: Latin with diacritics, Greek and Cyrillic
// stay, typographic punctuation becomes ASCII, and emoji are dropped.
std::string drawable(const std::string& s);
std::string oneLine(const std::string& s, size_t maxChars);

// Polish letter for AltGr-style input, or 0.
uint32_t polishLetter(char c);

struct Style {
  bool bold = false;
  bool code = false;
  bool block = false;    // inside a ``` fence
  bool heading = false;  // current source line only
};

// Walks Markdown-flavoured text one wrapped row at a time.
class Wrapper {
 public:
  Wrapper(const std::string& text, int columns, bool markdown)
      : t_(text), cols_(columns), md_(markdown) {}
  // Calls `draw(column, codepoint, style)` for each visible character of the next row.
  template <class F>
  bool next(F&& draw) {
    size_t end, resume;
    if (!measure(end, resume)) return false;
    int col = 0;
    while (pos_ < end) {
      if (marker(pos_, style_, end)) continue;
      uint32_t cp = utf8Next(t_, pos_);
      if (cp == '\t') cp = ' ';
      draw(col++, cp, style_);
    }
    finishRow(resume);
    return true;
  }
  static int rows(const std::string& text, int columns, bool markdown);

 private:
  bool measure(size_t& end, size_t& resume);
  bool marker(size_t& i, Style& s, size_t limit) const;
  void finishRow(size_t resume);

  const std::string& t_;
  int cols_;
  bool md_;
  size_t pos_ = 0;
  bool lineStart_ = true;
  Style style_;
};
