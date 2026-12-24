#include "net.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_random.h>

#include "conn.h"
#include "core/proto.h"
#include "core/text.h"
#include "dpop.h"

namespace {
Conn conn;
int64_t clockOffset = 0;  // server unix time minus uptime, in seconds

const char* kBootstrapType = "urn:t3:params:oauth:token-type:environment-bootstrap";
const char* kAccessType = "urn:ietf:params:oauth:token-type:access_token";

// Reads a few flat string or number fields out of a small reply.
struct Fields : JsonHandler {
  std::vector<std::pair<std::string, std::string>> got;
  size_t want(const char*) override { return 1024; }
  void value(const char* p, JType, std::string& s, uint32_t, bool) override { got.emplace_back(p, s); }
  explicit Fields(const std::string& json) {
    JsonStream(*this).feed(json.data(), json.size());
  }
  std::string operator[](const char* k) const {
    for (auto& g : got)
      if (g.first == k) return g.second;
    return "";
  }
};

std::string formEncode(const std::string& s) {
  std::string o;
  char b[4];
  for (unsigned char c : s) {
    if (isalnum(c) || c == '-' || c == '.' || c == '_') {
      o += (char)c;
    } else {
      snprintf(b, sizeof b, "%%%02X", c);
      o += b;
    }
  }
  return o;
}

void savePref(const char* k, const std::string& v) {
  Preferences p;
  if (!p.begin("t3", false)) return;
  p.putString(k, v.c_str());
  p.end();
}
std::string loadPref(const char* k) {
  Preferences p;
  if (!p.begin("t3", true)) return "";
  std::string v = p.isKey(k) ? p.getString(k).c_str() : "";
  p.end();
  return v;
}
}  // namespace

std::string Net::uuid() {
  uint8_t r[16];
  esp_fill_random(r, 16);
  r[6] = (r[6] & 15) | 0x40;
  r[8] = (r[8] & 63) | 0x80;
  char b[37];
  snprintf(b, sizeof b, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", r[0], r[1], r[2],
           r[3], r[4], r[5], r[6], r[7], r[8], r[9], r[10], r[11], r[12], r[13], r[14], r[15]);
  return b;
}

uint32_t Net::now() const { return clockOffset ? (uint32_t)(clockOffset + esp_timer_get_time() / 1000000) : 0; }

std::string Net::message() {
  lock();
  std::string m = message_;
  unlock();
  return m;
}
std::string Net::serverLabel() {
  lock();
  std::string m = label_;
  unlock();
  return m;
}
std::string Net::host() {
  lock();
  std::string m = host_;
  unlock();
  return m;
}
void Net::fail(const std::string& m) {
  lock();
  message_ = m;
  unlock();
}

void Net::begin(Model* model) {
  model_ = model;
  mutex_ = xSemaphoreCreateRecursiveMutex();
  host_ = loadPref("host");
  token_ = loadPref("token");
  ssid_ = loadPref("ssid");
  password_ = loadPref("pass");
  tokenExpiry_ = strtoul(loadPref("exp").c_str(), nullptr, 10);
  if (!dpop::begin()) message_ = "Cannot create the device key";
  xTaskCreatePinnedToCore(taskMain, "net", 10240, this, 5, nullptr, 0);
}

void Net::setWifi(const std::string& ssid, const std::string& password) {
  lock();
  ssid_ = ssid;
  password_ = password;
  newWifi_ = wifiChanged_ = restart_ = true;
  message_.clear();
  unlock();
  savePref("ssid", ssid);
  savePref("pass", password);
}

void Net::pair(const std::string& host, const std::string& code) {
  std::string origin = host;
  while (!origin.empty() && (origin.back() == '/' || origin.back() == ' ')) origin.pop_back();
  if (origin.compare(0, 7, "http://") != 0 && origin.compare(0, 8, "https://") != 0) origin = "https://" + origin;
  size_t path = origin.find('/', 8);
  if (path != std::string::npos) origin.resize(path);
  for (char& c : origin) c = tolower(c);
  std::string clean;
  for (char c : code)
    if (isalnum((unsigned char)c)) clean += toupper(c);
  lock();
  host_ = origin;
  code_ = clean;
  message_.clear();
  restart_ = true;
  unlock();
  savePref("host", origin);
}

void Net::forget() {
  lock();
  token_.clear();
  code_.clear();
  restart_ = true;
  unlock();
  savePref("token", "");
  dpop::rotate();
}

void Net::watch(const std::string& id) {
  lock();
  if (id.empty()) model_->close();
  else model_->open(id);
  watched_ = id;
  watchChanged_ = true;
  unlock();
}

uint32_t Net::request(const char* tag, const std::string& payload) {
  lock();
  uint32_t id = nextId_++;
  outbox_.push_back({id, rpcRequest(id, tag, payload), false});
  unlock();
  return id;
}

void Net::taskMain(void* self) { static_cast<Net*>(self)->run(); }

void Net::run() {
  static const int waits[] = {1, 2, 5, 10, 30};
  size_t attempt = 0;
  for (;;) {
    restart_ = false;
    bool ok = joinWifi() && connect();
    if (ok) {
      attempt = 0;
      ok = session();
    }
    conn.close();
    lock();
    model_->shellReady = false;
    unlock();
    if (restart_) {
      attempt = 0;
      continue;
    }
    if (state_ != NetState::NoWifi && state_ != NetState::NeedPairing) state_ = NetState::Retrying;
    // Without Wi-Fi details or a pairing there is nothing to retry until the user acts.
    uint32_t until = millis() + waits[attempt] * 1000;
    if (attempt + 1 < sizeof waits / sizeof *waits) attempt++;
    bool waitForUser = state_ == NetState::NeedPairing || ssid_.empty();
    while (!restart_ && (waitForUser || (int32_t)(until - millis()) > 0)) delay(50);
  }
}

bool Net::joinWifi() {
  if (WiFi.status() == WL_CONNECTED && !wifiChanged_) return true;
  lock();
  std::string ssid = ssid_, password = password_;
  wifiChanged_ = false;
  unlock();
  if (ssid.empty()) {
    state_ = NetState::NoWifi;
    return false;
  }
  state_ = NetState::WifiConnecting;
  WiFi.mode(WIFI_STA);
  WiFi.setHostname("t3-cardputer");
  WiFi.disconnect();
  delay(100);
  WiFi.begin(ssid.c_str(), password.c_str());
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (restart_) return false;
    if (millis() - start > 15000) {
      fail("Cannot join " + drawable(ssid) + (newWifi_ ? ". Check the password." : ""));
      // A network that worked before is only out of reach: keep the user where they are.
      if (newWifi_) state_ = NetState::NoWifi;
      return false;
    }
    delay(50);
  }
  newWifi_ = false;
  return true;
}

bool Net::connect() {
  lock();
  std::string host = host_, code = code_, token = token_;
  unlock();
  if (host.empty() || (code.empty() && token.empty())) {
    state_ = NetState::NeedPairing;
    return false;
  }
  state_ = NetState::Connecting;
  auto broken = [&] {
    fail(conn.error);
    return false;
  };
  if (!conn.open(host)) return broken();

  HttpReply r;
  if (!conn.http("GET", "/.well-known/t3/environment", "", "", r)) return broken();
  if (r.date) clockOffset = (int64_t)r.date - esp_timer_get_time() / 1000000;
  if (r.status != 200) {
    fail("Not a T3 Code server (HTTP " + std::to_string(r.status) + ")");
    if (!code.empty()) state_ = NetState::NeedPairing;
    return false;
  }
  lock();
  label_ = drawable(Fields(r.body)["label"]);
  unlock();
  uint32_t t = now();
  if (!t) {
    fail("The server sent no date");
    return false;
  }

  // Tokens last an hour. Renewing also moves the 30-day end of the session.
  if (!code.empty() || tokenExpiry_ < t + 900) {
    if (!code.empty() && !dpop::rotate()) {
      fail("Cannot create the device key");
      return false;
    }
    std::string body = std::string("grant_type=") + formEncode("urn:ietf:params:oauth:grant-type:token-exchange") +
                       "&subject_token=" + formEncode(code.empty() ? token : code) +
                       "&subject_token_type=" + formEncode(code.empty() ? kAccessType : kBootstrapType) +
                       "&requested_token_type=" + formEncode(kAccessType);
    if (!code.empty())
      body += "&scope=orchestration%3Aread+orchestration%3Aoperate&client_label=Cardputer&client_device_type=mobile";
    if (!conn.http("POST", "/oauth/token",
                   "Content-Type: application/x-www-form-urlencoded\r\nDPoP: " +
                       dpop::proof("POST", host + "/oauth/token", t, "") + "\r\n",
                   body, r))
      return broken();
    Fields f(r.body);
    if (r.status != 200) {
      bool refused = r.status == 400 || r.status == 401;
      lock();
      code_.clear();
      if (refused && code.empty()) token_.clear();
      message_ = !refused          ? "Sign-in failed (HTTP " + std::to_string(r.status) + ")"
                 : !code.empty() ? "Pairing code refused or expired"
                                 : "This device was signed out. Pair it again.";
      unlock();
      if (refused || !code.empty()) state_ = NetState::NeedPairing;
      return false;
    }
    if (f["token_type"] != "DPoP" || f["access_token"].empty()) {
      fail("The server does not support key-bound sign-in");
      state_ = NetState::NeedPairing;
      return false;
    }
    token = f["access_token"];
    lock();
    token_ = token;
    code_.clear();
    tokenExpiry_ = t + strtoul(f["expires_in"].c_str(), nullptr, 10);
    unlock();
    savePref("token", token);
    savePref("exp", std::to_string(tokenExpiry_));
  }

  if (!conn.upgrade("/ws?orchestrationProtocol=2",
                    "Authorization: DPoP " + token + "\r\nDPoP: " + dpop::proof("GET", host + "/ws", t, token) +
                        "\r\n",
                    r))
    return broken();
  if (r.status == 101) return true;
  if (r.status == 426) {
    fail("This server needs a newer client");
  } else if (r.status == 401) {
    // The token may have been cut short on the server; renew it on the next attempt.
    tokenExpiry_ = 0;
    fail("Sign-in refused");
  } else {
    fail("Server error (HTTP " + std::to_string(r.status) + ")");
  }
  return false;
}

bool Net::subscribe() {
  lock();
  bool changed = watchChanged_ || (model_->resync && model_->threadRpc);
  std::string stop, start;
  if (changed) {
    watchChanged_ = false;
    model_->resync = false;
    if (model_->threadRpc) stop = "{\"_tag\":\"Interrupt\",\"requestId\":\"" + std::to_string(model_->threadRpc) + "\"}";
    model_->threadRpc = 0;
    if (!watched_.empty()) {
      model_->threadRpc = nextId_++;
      start = rpcRequest(model_->threadRpc, "orchestration.subscribeThread", payload::subscribeThread(watched_));
    }
  }
  unlock();
  return (stop.empty() || conn.sendText(stop)) && (start.empty() || conn.sendText(start));
}

bool Net::session() {
  lock();
  model_->stream.reset();
  model_->acks.clear();
  model_->threadRpc = 0;
  watchChanged_ = !watched_.empty();
  uint32_t shell = model_->shellRpc = nextId_++;
  for (auto& p : outbox_) p.sent = false;
  message_.clear();
  unlock();
  if (!conn.sendText(rpcRequest(shell, "orchestration.subscribeShell", payload::subscribeShell()))) return false;
  state_ = NetState::Online;

  uint32_t lastHeard = millis(), lastPing = millis();
  bool parseError = false;
  auto onData = [&](const char* d, size_t n, bool last) {
    lastHeard = millis();
    lock();
    if (!model_->stream.feed(d, n)) parseError = true;
    if (last) {
      if (!model_->stream.idle()) parseError = true;
      model_->stream.reset();
    }
    unlock();
  };
  while (!restart_) {
    if (!conn.poll(40, onData)) {
      fail("Connection lost");
      return false;
    }
    if (parseError) {
      fail("Unreadable data from the server");
      return false;
    }
    if (!subscribe()) return false;

    std::vector<uint32_t> acks;
    std::vector<std::string> out;
    bool streamEnded = false;
    lock();
    acks.swap(model_->acks);
    for (auto& r : model_->results) {
      if (r.id == model_->shellRpc) streamEnded = true;
      if (r.id == model_->threadRpc && !r.ok) message_ = r.message;
      for (auto it = outbox_.begin(); it != outbox_.end(); ++it)
        if (it->id == r.id) {
          outbox_.erase(it);
          break;
        }
    }
    for (auto& p : outbox_)
      if (!p.sent) {
        p.sent = true;
        out.push_back(p.text);
      }
    unlock();
    if (streamEnded) {
      fail("The server ended the session");
      return false;
    }
    for (uint32_t id : acks)
      if (!conn.sendText("{\"_tag\":\"Ack\",\"requestId\":\"" + std::to_string(id) + "\"}")) return false;
    for (auto& text : out)
      if (!conn.sendText(text)) return false;

    if (millis() - lastPing > 20000) {
      lastPing = millis();
      if (!conn.sendText("{\"_tag\":\"Ping\"}")) return false;
    }
    if (millis() - lastHeard > 50000) {
      fail("The server stopped answering");
      return false;
    }
  }
  return true;
}
