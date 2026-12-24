// Connection to one T3 Code server: Wi-Fi, pairing, token renewal and the RPC socket.
#pragma once
#include <Arduino.h>

#include <deque>
#include <string>
#include <vector>

#include "core/model.h"

enum class NetState : uint8_t { NoWifi, WifiConnecting, NeedPairing, Connecting, Online, Retrying };

class Net {
 public:
  // Starts the network task. `model` may only be touched while holding lock().
  void begin(Model* model);

  void lock() { xSemaphoreTakeRecursive(mutex_, portMAX_DELAY); }
  void unlock() { xSemaphoreGiveRecursive(mutex_); }

  NetState state() const { return state_; }
  std::string message();  // last error, for the user
  std::string serverLabel();
  std::string host();
  uint32_t now() const;  // server time in unix seconds, 0 until known

  void setWifi(const std::string& ssid, const std::string& password);
  void pair(const std::string& host, const std::string& code);
  void forget();

  // Opens or closes the live view of one thread.
  void watch(const std::string& threadId);
  // Queues a request. It is sent again after a reconnect until the server answers; command ids
  // make that safe.
  uint32_t request(const char* tag, const std::string& payload);

  static std::string uuid();
#ifdef T3_DEBUG
  void testRenew() { tokenExpiry_ = 0; restart_ = true; }
#endif

 private:
  struct Pending {
    uint32_t id;
    std::string text;
    bool sent;
  };
  static void taskMain(void* self);
  void run();
  bool joinWifi();
  bool connect();
  bool session();
  bool subscribe();
  void fail(const std::string& message);

  Model* model_ = nullptr;
  SemaphoreHandle_t mutex_ = nullptr;
  volatile NetState state_ = NetState::NoWifi;
  std::string message_, label_, host_, code_, token_, ssid_, password_;
  uint32_t tokenExpiry_ = 0;
  uint32_t nextId_ = 1;
  std::deque<Pending> outbox_;
  bool newWifi_ = false;  // details just typed in, not yet known to work
  bool watchChanged_ = false, restart_ = false, wifiChanged_ = false;
  std::string watched_;
};
