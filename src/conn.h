// One TLS (or plain TCP) connection that first speaks HTTP/1.1 and can then turn into a
// WebSocket. Sharing it keeps a single TLS session in RAM and costs a single handshake.
#pragma once
#include <esp_tls.h>

#include <functional>
#include <string>

struct HttpReply {
  int status = 0;
  std::string body;  // at most kBodyCap bytes
  uint32_t date = 0;
};

class Conn {
 public:
  static constexpr size_t kBodyCap = 4096;
  ~Conn() { close(); }
  // `origin` is "https://host[:port]" or "http://host[:port]".
  bool open(const std::string& origin);
  void close();
  bool isOpen() const { return tls_ != nullptr; }

  // Headers are "Name: value\r\n" lines. Returns false when the connection broke.
  bool http(const char* method, const std::string& path, const std::string& headers,
            const std::string& body, HttpReply& reply);
  bool upgrade(const std::string& path, const std::string& headers, HttpReply& reply);

  bool sendText(const std::string& text) { return sendFrame(1, text); }
  // Handles what arrives within `waitMs`. Text goes to `data`; `last` marks a message's end.
  // Returns false when the socket closed or failed.
  bool poll(int waitMs, const std::function<void(const char*, size_t, bool last)>& data);

  std::string error;

 private:
  bool sendRequest(const char* method, const std::string& path, const std::string& headers,
                   const std::string& body);
  bool readHead(HttpReply& reply, long& length, bool& chunked);
  bool sendFrame(uint8_t opcode, const std::string& payload);
  bool writeAll(const char* d, size_t n);
  bool readable(int waitMs);
  bool fill();
  int get();
  bool line(std::string& out);
  bool fillWs(uint8_t* out, size_t n);

  esp_tls_t* tls_ = nullptr;
  int fd_ = -1;
  std::string host_;
  char buf_[1536];
  size_t at_ = 0, have_ = 0;
};
