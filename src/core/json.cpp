#include "json.h"

#include <cstdio>
#include <cstdlib>

void JsonStream::reset() {
  path_[0] = 0;
  pathLen_ = 0;
  depth_ = 0;
  lex_ = Lex::None;
  isKey_ = expectKey_ = false;
  ok_ = true;
  std::string().swap(buf_);
  cap_ = 0;
  cut_ = false;
  units_ = 0;
  high_ = 0;
  rawDepth_ = 0;
}

bool JsonStream::feed(const char* data, size_t n) {
  size_t i = 0;
  while (i < n && ok_) {
    // Most bytes sit inside strings nobody asked for, so take plain runs in one go.
    if (lex_ == Lex::Str && !high_) {
      size_t start = i;
      while (i < n && data[i] != '"' && data[i] != '\\') {
        unsigned char c = data[i++];
        if ((c & 0xC0) != 0x80) units_ += c >= 0xF0 ? 2 : 1;
      }
      if (i > start) append(data + start, i - start);
      if (i >= n) break;
    }
    ok_ = step(data[i++]);
  }
  return ok_;
}

void JsonStream::append(const char* s, size_t n) {
  if (buf_.size() >= cap_) {
    cut_ = true;
    return;
  }
  size_t room = cap_ - buf_.size();
  if (n > room) {
    n = room;
    cut_ = true;
  }
  buf_.append(s, n);
}

void JsonStream::putCode(uint32_t cp) {
  char o[4];
  size_t n;
  if (cp < 0x80) {
    o[0] = cp;
    n = 1;
  } else if (cp < 0x800) {
    o[0] = 0xC0 | cp >> 6;
    o[1] = 0x80 | (cp & 63);
    n = 2;
  } else if (cp < 0x10000) {
    o[0] = 0xE0 | cp >> 12;
    o[1] = 0x80 | (cp >> 6 & 63);
    o[2] = 0x80 | (cp & 63);
    n = 3;
  } else {
    o[0] = 0xF0 | cp >> 18;
    o[1] = 0x80 | (cp >> 12 & 63);
    o[2] = 0x80 | (cp >> 6 & 63);
    o[3] = 0x80 | (cp & 63);
    n = 4;
  }
  append(o, n);
}

void JsonStream::codeUnit(uint32_t u) {
  units_++;
  if (high_) {
    uint32_t high = high_;
    high_ = 0;
    if (u >= 0xDC00 && u < 0xE000) {
      putCode(0x10000 + ((high - 0xD800) << 10) + (u - 0xDC00));
      return;
    }
    putCode('?');
  }
  if (u >= 0xD800 && u < 0xDC00) {
    high_ = u;
  } else {
    putCode(u >= 0xDC00 && u < 0xE000 ? '?' : u);
  }
}

void JsonStream::enterChild() {
  // Object members were named by their key already; array elements get "[]".
  if (depth_ == 0 || !array_[depth_]) return;
  restore_[depth_] = pathLen_;
  pushed_[depth_] = false;
  if (depth_ == 1) return;  // transparent top-level array
  if (pathLen_ + size_t{4} < sizeof path_) {
    if (pathLen_) path_[pathLen_++] = '.';
    path_[pathLen_++] = '[';
    path_[pathLen_++] = ']';
    path_[pathLen_] = 0;
  }
  pushed_[depth_] = true;
}

void JsonStream::leaveChild() {
  if (depth_ == 0) return;
  if (array_[depth_] ? pushed_[depth_] : true) {
    pathLen_ = restore_[depth_];
    path_[pathLen_] = 0;
  }
}

void JsonStream::push(bool array) {
  enterChild();
  if (!rawDepth_) {
    if (h_.raw(path_)) {
      rawDepth_ = depth_ + 1;
      buf_.clear();
      cap_ = kRawCap;
      cut_ = false;
    } else {
      h_.begin(path_);
    }
  }
  depth_++;
  array_[depth_] = array;
  pushed_[depth_] = false;
  restore_[depth_] = pathLen_;
  expectKey_ = !array;
}

bool JsonStream::pop(bool array) {
  if (depth_ == 0 || array_[depth_] != array) return false;
  bool rawDone = rawDepth_ == depth_;
  depth_--;
  if (rawDone) {
    rawDepth_ = 0;
    h_.value(path_, JType::Raw, buf_, 0, cut_);
    std::string().swap(buf_);
  } else if (!rawDepth_) {
    h_.end(path_);
  }
  leaveChild();
  expectKey_ = false;
  return true;
}

void JsonStream::emit(JType type) {
  if (cap_) h_.value(path_, type, buf_, units_, cut_);
  if (buf_.capacity() > 256) std::string().swap(buf_);
  else buf_.clear();
}

void JsonStream::finishString() {
  if (high_) {
    high_ = 0;
    putCode('?');
  }
  lex_ = Lex::None;
  if (rawDepth_) {
    if (isKey_) return;
    leaveChild();
    return;
  }
  if (isKey_) {
    // A key too long for the path is cut; it then matches no handler path.
    size_t room = sizeof path_ - 2 - pathLen_;
    size_t n = buf_.size() < room ? buf_.size() : room;
    restore_[depth_] = pathLen_;
    if (pathLen_) path_[pathLen_++] = '.';
    memcpy(path_ + pathLen_, buf_.data(), n);
    pathLen_ += n;
    path_[pathLen_] = 0;
    buf_.clear();
    return;
  }
  emit(JType::String);
  leaveChild();
}

void JsonStream::finishLiteral() {
  lex_ = Lex::None;
  if (!rawDepth_) {
    JType t = JType::Number;
    if (buf_ == "true") t = JType::True;
    else if (buf_ == "false") t = JType::False;
    else if (buf_ == "null") t = JType::Null;
    emit(t);
  }
  leaveChild();
}

bool JsonStream::step(char c) {
  // Raw capture copies the source bytes as they are.
  auto keep = [&](char ch) {
    if (rawDepth_) {
      if (buf_.size() < kRawCap) buf_.push_back(ch);
      else cut_ = true;
    }
  };
  switch (lex_) {
    case Lex::Str:
      if (c == '"') {
        keep(c);
        finishString();
      } else if (c == '\\') {
        keep(c);
        lex_ = Lex::Esc;
      } else {
        // Only reached with a pending high surrogate.
        high_ = 0;
        if (!rawDepth_) putCode('?');
        append(&c, 1);
        if ((c & 0xC0) != 0x80) units_ += (unsigned char)c >= 0xF0 ? 2 : 1;
      }
      return true;
    case Lex::Esc: {
      if (c == 'u') {
        keep(c);
        lex_ = Lex::Uni;
        uni_ = 0;
        uniDigits_ = 0;
        return true;
      }
      lex_ = Lex::Str;
      if (rawDepth_) {
        keep(c);
        return true;
      }
      const char* from = "\"\\/bfnrt";
      const char* at = c ? strchr(from, c) : nullptr;
      if (!at) return false;
      codeUnit((unsigned char)"\"\\/\b\f\n\r\t"[at - from]);
      return true;
    }
    case Lex::Uni: {
      int d = c >= '0' && c <= '9'   ? c - '0'
              : c >= 'a' && c <= 'f' ? c - 'a' + 10
              : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                     : -1;
      if (d < 0) return false;
      keep(c);
      uni_ = uni_ << 4 | d;
      if (++uniDigits_ == 4) {
        lex_ = Lex::Str;
        if (!rawDepth_) codeUnit(uni_);
      }
      return true;
    }
    case Lex::Lit:
      if (strchr(",]} \t\r\n", c) == nullptr || c == 0) {
        if (rawDepth_) keep(c);
        else if (buf_.size() < 40) buf_.push_back(c);
        return true;
      }
      finishLiteral();
      break;  // the delimiter still has to be handled
    case Lex::None:
      break;
  }
  switch (c) {
    case ' ':
    case '\t':
    case '\r':
    case '\n':
      return true;
    case '{':
    case '[':
      if (depth_ >= kMaxDepth) return false;
      push(c == '[');
      keep(c);
      return true;
    case '}':
    case ']':
      keep(c);
      return pop(c == ']');
    case ',':
      keep(c);
      if (depth_ == 0) return false;
      expectKey_ = !array_[depth_];
      return true;
    case ':':
      keep(c);
      expectKey_ = false;
      return true;
    case '"':
      isKey_ = expectKey_;
      units_ = 0;
      if (rawDepth_) {
        if (!isKey_) enterChild();
        else restore_[depth_] = pathLen_;
        keep(c);
      } else if (isKey_) {
        buf_.clear();
        cap_ = 64;
        cut_ = false;
      } else {
        enterChild();
        buf_.clear();
        cap_ = h_.want(path_);
        cut_ = false;
      }
      lex_ = Lex::Str;
      return true;
    default:
      if (strchr("-0123456789tfn", c) == nullptr || c == 0) return false;
      enterChild();
      if (rawDepth_) {
        keep(c);
      } else {
        buf_.assign(1, c);
        cap_ = h_.want(path_);
        cut_ = false;
        units_ = 0;
      }
      lex_ = Lex::Lit;
      return true;
  }
}
