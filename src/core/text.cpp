#include "text.h"

uint32_t utf8Next(const std::string& s, size_t& i) {
  unsigned char c = s[i++];
  if (c < 0x80) return c;
  int extra = c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 ? 2 : c >= 0xC2 ? 1 : 0;
  if (!extra || c >= 0xF8) return 0xFFFD;
  uint32_t cp = c & (0x3F >> extra);
  while (extra--) {
    if (i >= s.size() || (s[i] & 0xC0) != 0x80) return 0xFFFD;
    cp = cp << 6 | (s[i++] & 0x3F);
  }
  return cp;
}

void utf8Append(std::string& o, uint32_t cp) {
  if (cp < 0x80) {
    o += (char)cp;
  } else if (cp < 0x800) {
    o += (char)(0xC0 | cp >> 6);
    o += (char)(0x80 | (cp & 63));
  } else if (cp < 0x10000) {
    o += (char)(0xE0 | cp >> 12);
    o += (char)(0x80 | (cp >> 6 & 63));
    o += (char)(0x80 | (cp & 63));
  } else {
    o += (char)(0xF0 | cp >> 18);
    o += (char)(0x80 | (cp >> 12 & 63));
    o += (char)(0x80 | (cp >> 6 & 63));
    o += (char)(0x80 | (cp & 63));
  }
}

void utf8Pop(std::string& s) {
  while (!s.empty() && (s.back() & 0xC0) == 0x80) s.pop_back();
  if (!s.empty()) s.pop_back();
}

size_t utf8Length(const std::string& s) {
  size_t n = 0;
  for (char c : s) n += (c & 0xC0) != 0x80;
  return n;
}

std::string ellipsize(const std::string& s, size_t n) {
  if (utf8Length(s) <= n) return s;
  std::string out;
  size_t i = 0;
  for (size_t k = 0; k + 2 < n && i < s.size(); k++) utf8Append(out, utf8Next(s, i));
  return out + "..";
}

std::string drawable(const std::string& s) {
  std::string o;
  o.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    uint32_t cp = utf8Next(s, i);
    if (cp == '\n' || cp == '\t' || (cp >= 0x20 && cp < 0x7F) || (cp >= 0xA1 && cp <= 0x17F && cp != 0xAD) ||
        (cp >= 0x386 && cp <= 0x3CE) || (cp >= 0x401 && cp <= 0x45F)) {
      utf8Append(o, cp);
      continue;
    }
    switch (cp) {
      case 0xA0: case 0x2002: case 0x2003: case 0x2009: case 0x202F: o += ' '; break;
      case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212: case 0x2500: o += '-'; break;
      case 0x2018: case 0x2019: case 0x201A: o += '\''; break;
      case 0x201C: case 0x201D: case 0x201E: o += '"'; break;
      case 0x2022: case 0x25CF: case 0x25AA: o += '*'; break;
      case 0x2026: o += "..."; break;
      case 0x2190: o += "<-"; break;
      case 0x2192: case 0x279C: o += "->"; break;
      case 0x21D2: o += "=>"; break;
      case 0x2191: o += '^'; break;
      case 0x2193: o += 'v'; break;
      case 0x2264: o += "<="; break;
      case 0x2265: o += ">="; break;
      case 0x2260: o += "!="; break;
      case 0x2248: o += '~'; break;
      case 0x221A: o += "sqrt"; break;
      case 0x20AC: o += "EUR"; break;
      case 0x2713: case 0x2714: case 0x2705: o += "[ok]"; break;
      case 0x2717: case 0x2718: case 0x274C: o += "[x]"; break;
      case 0x2502: case 0x2503: o += '|'; break;
      case 0x250C: case 0x2510: case 0x2514: case 0x2518: case 0x251C: case 0x2524: case 0x253C: o += '+'; break;
      default:
        // Letters of other scripts show as '?'; emoji, joiners and control codes vanish.
        if (cp < 0x20 || cp == 0x7F || cp == 0xAD || (cp >= 0x200B && cp <= 0x200F) ||
            (cp >= 0x2600 && cp <= 0x27BF) || cp == 0xFE0F || cp == 0xFFFD || cp >= 0x1F000)
          break;
        o += '?';
    }
  }
  return o;
}

std::string oneLine(const std::string& s, size_t maxChars) {
  std::string flat;
  bool gap = false;
  for (char c : s) {
    if (c == '\n' || c == '\t' || c == ' ' || c == '\r') {
      gap = !flat.empty();
      continue;
    }
    if (gap) flat += ' ';
    gap = false;
    flat += c;
  }
  return ellipsize(drawable(flat), maxChars);
}

uint32_t polishLetter(char c) {
  switch (c) {
    case 'a': return 0x105; case 'A': return 0x104;
    case 'c': return 0x107; case 'C': return 0x106;
    case 'e': return 0x119; case 'E': return 0x118;
    case 'l': return 0x142; case 'L': return 0x141;
    case 'n': return 0x144; case 'N': return 0x143;
    case 'o': return 0xF3;  case 'O': return 0xD3;
    case 's': return 0x15B; case 'S': return 0x15A;
    case 'x': return 0x17A; case 'X': return 0x179;
    case 'z': return 0x17C; case 'Z': return 0x17B;
  }
  return 0;
}

// Skips a Markdown marker at `i`, updating the style. Never crosses `limit`.
bool Wrapper::marker(size_t& i, Style& s, size_t limit) const {
  if (!md_ || s.block || i >= limit) return false;
  if (!s.code && t_[i] == '*' && i + 1 < limit && t_[i + 1] == '*') {
    s.bold = !s.bold;
    i += 2;
    return true;
  }
  if (t_[i] == '`') {
    s.code = !s.code;
    i++;
    return true;
  }
  return false;
}

bool Wrapper::measure(size_t& end, size_t& resume) {
  for (;;) {
    if (pos_ >= t_.size()) return false;
    if (!lineStart_ || !md_) break;
    // Fence lines and heading hashes change the style and are not drawn.
    if (t_.compare(pos_, 3, "```") == 0) {
      style_ = Style{false, false, !style_.block, false};
      size_t nl = t_.find('\n', pos_);
      if (nl == std::string::npos) {
        pos_ = t_.size();
        return false;
      }
      pos_ = nl + 1;
      continue;
    }
    style_.heading = false;
    if (!style_.block && t_[pos_] == '#') {
      size_t p = pos_;
      while (p < t_.size() && t_[p] == '#') p++;
      if (p < t_.size() && t_[p] == ' ') {
        style_.heading = true;
        pos_ = p + 1;
      }
    }
    break;
  }
  lineStart_ = false;
  size_t i = pos_, space = std::string::npos;
  Style s = style_;
  int col = 0;
  while (i < t_.size() && t_[i] != '\n') {
    if (marker(i, s, t_.size())) continue;
    if (col == cols_) {
      if (t_[i] == ' ') {
        end = i;
        resume = i + 1;
      } else if (space != std::string::npos && space > pos_) {
        end = space;
        resume = space + 1;
      } else {
        end = resume = i;
      }
      return true;
    }
    if (t_[i] == ' ') space = i;
    utf8Next(t_, i);
    col++;
  }
  end = i;
  resume = i < t_.size() ? i + 1 : i;
  return true;
}

void Wrapper::finishRow(size_t resume) {
  if (resume > 0 && t_[resume - 1] == '\n') {
    lineStart_ = true;
    // Unbalanced markers must not colour the rest of the message.
    style_.bold = style_.code = false;
  }
  pos_ = resume;
}

int Wrapper::rows(const std::string& text, int columns, bool markdown) {
  Wrapper w(text, columns, markdown);
  int n = 0;
  while (w.next([](int, uint32_t, const Style&) {})) n++;
  return n;
}
