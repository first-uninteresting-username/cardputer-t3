// Streaming JSON reader. T3 Code snapshots can be hundreds of kilobytes, more than the
// Cardputer's free RAM, so nothing is buffered except the values the handler asks for.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>

enum class JType { String, Number, True, False, Null, Raw };

struct JsonHandler {
  virtual ~JsonHandler() = default;
  // Most bytes to keep of the string or number at `path`; 0 skips it.
  virtual size_t want(const char* path) = 0;
  // Return true to receive the whole object or array at `path` as one Raw value.
  virtual bool raw(const char*) { return false; }
  // `units` is the full length in UTF-16 units, even when `text` was cut.
  virtual void value(const char* path, JType type, std::string& text, uint32_t units, bool cut) = 0;
  virtual void begin(const char*) {}
  virtual void end(const char*) {}
};

// Paths look like "values.[].event.type". A top-level array is transparent, because the
// server may batch several RPC frames into one.
class JsonStream {
 public:
  explicit JsonStream(JsonHandler& handler) : h_(handler) { reset(); }
  void reset();
  // Returns false once the input is malformed; reset() starts over.
  bool feed(const char* data, size_t n);
  bool idle() const { return depth_ == 0 && lex_ == Lex::None; }

 private:
  static constexpr int kMaxDepth = 40;
  static constexpr size_t kRawCap = 2048;
  enum class Lex : uint8_t { None, Str, Esc, Uni, Lit };

  bool step(char c);
  void push(bool array);
  bool pop(bool array);
  void enterChild();
  void leaveChild();
  void append(const char* s, size_t n);
  void codeUnit(uint32_t unit);
  void putCode(uint32_t cp);
  void finishString();
  void finishLiteral();
  void emit(JType type);

  JsonHandler& h_;
  char path_[192];
  uint16_t pathLen_;
  uint16_t restore_[kMaxDepth + 1];
  bool array_[kMaxDepth + 1];
  bool pushed_[kMaxDepth + 1];
  int depth_;
  Lex lex_;
  bool isKey_, expectKey_, ok_;
  std::string buf_;
  size_t cap_;
  bool cut_;
  uint32_t units_;
  uint32_t uni_;
  uint8_t uniDigits_;
  uint16_t high_;
  int rawDepth_;
};
