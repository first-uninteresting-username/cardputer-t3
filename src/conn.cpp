#include "conn.h"

#include <Arduino.h>
#include <esp_crt_bundle.h>
#include <esp_random.h>
#include <sys/select.h>

#include "core/model.h"

bool Conn::open(const std::string& origin) {
  close();
  error.clear();
  bool plain = origin.compare(0, 7, "http://") == 0;
  host_ = origin.substr(plain ? 7 : 8);
  std::string name = host_;
  int port = plain ? 80 : 443;
  size_t colon = name.rfind(':');
  if (colon != std::string::npos) {
    port = atoi(name.c_str() + colon + 1);
    name.resize(colon);
  }
  esp_tls_cfg_t cfg = {};
  cfg.timeout_ms = 15000;
  cfg.is_plain_tcp = plain;
  if (!plain) cfg.crt_bundle_attach = esp_crt_bundle_attach;
  tls_ = esp_tls_init();
  if (!tls_) {
    error = "Out of memory";
    return false;
  }
  if (esp_tls_conn_new_sync(name.c_str(), name.size(), port, &cfg, tls_) != 1 ||
      esp_tls_get_conn_sockfd(tls_, &fd_) != ESP_OK) {
    int code = 0, flags = 0;
    esp_tls_error_handle_t h = nullptr;
    if (esp_tls_get_error_handle(tls_, &h) == ESP_OK && h) esp_tls_get_and_clear_last_error(h, &code, &flags);
    char b[80];
    if (flags) snprintf(b, sizeof b, "Certificate of %.30s rejected", name.c_str());
    else snprintf(b, sizeof b, "Cannot reach %.30s (%x)", name.c_str(), (unsigned)-code);
    error = b;
    close();
    return false;
  }
  at_ = have_ = 0;
  return true;
}

void Conn::close() {
  if (tls_) esp_tls_conn_destroy(tls_);
  tls_ = nullptr;
  fd_ = -1;
  at_ = have_ = 0;
}

bool Conn::writeAll(const char* d, size_t n) {
  uint32_t start = millis();
  while (n) {
    ssize_t w = tls_ ? esp_tls_conn_write(tls_, d, n) : -1;
    if (w == ESP_TLS_ERR_SSL_WANT_READ || w == ESP_TLS_ERR_SSL_WANT_WRITE) {
      if (millis() - start > 15000) return false;
      delay(5);
      continue;
    }
    if (w <= 0) return false;
    d += w;
    n -= w;
  }
  return true;
}

bool Conn::readable(int waitMs) {
  if (at_ < have_) return true;
  if (!tls_) return false;
  if (esp_tls_get_bytes_avail(tls_) > 0) return true;
  fd_set set;
  FD_ZERO(&set);
  FD_SET(fd_, &set);
  timeval tv = {waitMs / 1000, (waitMs % 1000) * 1000};
  return select(fd_ + 1, &set, nullptr, nullptr, &tv) > 0;
}

bool Conn::fill() {
  uint32_t start = millis();
  while (tls_) {
    if (millis() - start > 20000) return false;
    if (!readable(1000)) continue;
    ssize_t r = esp_tls_conn_read(tls_, buf_, sizeof buf_);
    if (r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE) {
      delay(2);
      continue;
    }
    if (r <= 0) return false;
    at_ = 0;
    have_ = r;
    return true;
  }
  return false;
}

int Conn::get() {
  if (at_ >= have_ && !fill()) return -1;
  return (unsigned char)buf_[at_++];
}

bool Conn::line(std::string& out) {
  out.clear();
  for (;;) {
    int c = get();
    if (c < 0) return false;
    if (c == '\n') break;
    if (c != '\r' && out.size() < 512) out += (char)c;
  }
  return true;
}

bool Conn::sendRequest(const char* method, const std::string& path, const std::string& headers,
                       const std::string& body) {
  std::string r = std::string(method) + " " + path + " HTTP/1.1\r\nHost: " + host_ +
                  "\r\nUser-Agent: t3-cardputer\r\nAccept: application/json\r\n" + headers;
  if (strcmp(method, "POST") == 0) r += "Content-Length: " + std::to_string(body.size()) + "\r\n";
  r += "\r\n" + body;
  return writeAll(r.data(), r.size());
}

bool Conn::readHead(HttpReply& reply, long& length, bool& chunked) {
  std::string l;
  if (!line(l) || l.size() < 12) return false;
  reply.status = atoi(l.c_str() + 9);
  length = -1;
  chunked = false;
  while (line(l) && !l.empty()) {
    size_t colon = l.find(':');
    if (colon == std::string::npos) continue;
    std::string k = l.substr(0, colon);
    for (char& c : k) c = tolower(c);
    size_t v = l.find_first_not_of(' ', colon + 1);
    const char* value = v == std::string::npos ? "" : l.c_str() + v;
    if (k == "content-length") length = atol(value);
    if (k == "transfer-encoding") chunked = strstr(value, "chunked") != nullptr;
    if (k == "date") {
      // "Thu, 24 Dec 2026 17:09:17 GMT"
      static const char* months = "JanFebMarAprMayJunJulAugSepOctNovDec";
      int d, y, h, m, s;
      char mon[4];
      if (sscanf(value, "%*[^,], %d %3s %d %d:%d:%d", &d, mon, &y, &h, &m, &s) == 6)
        if (const char* at = strstr(months, mon)) {
          char iso[24];
          snprintf(iso, sizeof iso, "%04d-%02d-%02dT%02d:%02d:%02d", y, (int)(at - months) / 3 + 1, d, h, m, s);
          reply.date = parseIsoTime(iso);
        }
    }
  }
  return l.empty();
}

bool Conn::http(const char* method, const std::string& path, const std::string& headers,
                const std::string& body, HttpReply& reply) {
  long length;
  bool chunked;
  reply = HttpReply();
  if (!sendRequest(method, path, headers, body) || !readHead(reply, length, chunked)) {
    if (error.empty()) error = "Connection lost";
    return false;
  }
  auto take = [&](long n) {
    while (n-- > 0) {
      int c = get();
      if (c < 0) return false;
      if (reply.body.size() < kBodyCap) reply.body += (char)c;
    }
    return true;
  };
  if (!chunked) return length <= 0 || take(length);
  std::string l;
  for (;;) {
    if (!line(l)) return false;
    long n = strtol(l.c_str(), nullptr, 16);
    if (n > 0 && !take(n)) return false;
    if (!line(l)) return false;  // CRLF after the chunk, or the empty trailer
    if (n <= 0) return true;
  }
}

bool Conn::upgrade(const std::string& path, const std::string& headers, HttpReply& reply) {
  long length;
  bool chunked;
  reply = HttpReply();
  if (!sendRequest("GET", path,
                   headers + "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
                             "Sec-WebSocket-Key: dDMtY2FyZHB1dGVyLWtleQ==\r\n",
                   "") ||
      !readHead(reply, length, chunked)) {
    error = "Connection lost";
    return false;
  }
  return true;
}

bool Conn::sendFrame(uint8_t opcode, const std::string& p) {
  uint8_t h[14];
  size_t n = 2;
  h[0] = 0x80 | opcode;
  if (p.size() < 126) {
    h[1] = 0x80 | p.size();
  } else if (p.size() < 65536) {
    h[1] = 0x80 | 126;
    h[2] = p.size() >> 8;
    h[3] = p.size();
    n = 4;
  } else {
    return false;
  }
  uint8_t mask[4];
  esp_fill_random(mask, 4);
  memcpy(h + n, mask, 4);
  n += 4;
  std::string f((char*)h, n);
  f.reserve(n + p.size());
  for (size_t i = 0; i < p.size(); i++) f += (char)(p[i] ^ mask[i & 3]);
  return writeAll(f.data(), f.size());
}

bool Conn::fillWs(uint8_t* out, size_t n) {
  while (n--) {
    int c = get();
    if (c < 0) return false;
    *out++ = c;
  }
  return true;
}

bool Conn::poll(int waitMs, const std::function<void(const char*, size_t, bool)>& data) {
  if (!tls_) return false;
  if (!readable(waitMs)) return true;
  uint8_t h[8];
  if (!fillWs(h, 2)) return false;
  bool fin = h[0] & 0x80;
  uint8_t op = h[0] & 15;
  uint64_t n = h[1] & 127;
  if (h[1] & 0x80) return false;  // servers never mask
  if (n == 126) {
    if (!fillWs(h, 2)) return false;
    n = h[0] << 8 | h[1];
  } else if (n == 127) {
    if (!fillWs(h, 8)) return false;
    n = 0;
    for (int i = 0; i < 8; i++) n = n << 8 | h[i];
  }
  if (op >= 8) {
    if (n > 125) return false;
    std::string p;
    while (n--) {
      int c = get();
      if (c < 0) return false;
      p += (char)c;
    }
    if (op == 9) return sendFrame(10, p);
    return op != 8;
  }
  while (n) {
    if (at_ >= have_ && !fill()) return false;
    size_t k = have_ - at_;
    if (k > n) k = n;
    n -= k;
    data(buf_ + at_, k, fin && n == 0);
    at_ += k;
  }
  return true;
}
