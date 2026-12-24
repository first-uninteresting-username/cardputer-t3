#pragma once
#include <M5Cardputer.h>

#include <map>
#include <string>
#include <vector>

#include "core/model.h"
#include "core/text.h"
#include "keys.h"
#include "net.h"

class App {
 public:
  void begin();
  void loop();
  void press(const Key& key);  // also used by the debug console
  M5Canvas& canvas() { return c_; }
  Net net;
  Model model;

 private:
  enum class Screen { Wifi, WifiPassword, Host, Code, List, Thread, Project, Compose, Menu };
  void go(Screen s);
  void openThread(const std::string& id);

  void keyList(const Key&);
  void keyThread(const Key&);
  void keyRequest(const Key&, const Request&);
  void keyCompose(const Key&);
  bool edit(const Key&, size_t limit = 4000);
  void submitAnswer(const Request&, const std::string& json);
  void sendMessage();

  void draw();
  void drawHeader(const std::string& title);
  void drawRows(const std::vector<std::string>& rows, int top, int bottom);
  void drawList();
  void drawThread();
  int drawRequest(const Request&, int bottom);
  int drawInput(const std::string& hint, int bottom, int maxRows, bool secret = false);
  void drawPrompt(const std::string& title, const std::string& hint, bool secret);
  void drawItem(Item&, int y, int top, int bottom);
  int itemHeight(Item&);
  void text(int x, int y, const std::string& s, uint16_t color);
  int paragraph(int x, int y, const std::string& s, uint16_t color, int maxRows, bool paint = true);
  void toast(const std::string& s);
  void watchThreads();
  void checkResults();
  void beep(bool attention);
  void power();
  std::string age(uint32_t t) const;
  std::vector<int> visibleThreads() const;

  M5Canvas c_;
  Keys keys_;
  Screen screen_ = Screen::List;
  std::string input_;
  std::map<Screen, std::string> drafts_;
  int cursor_ = 0, top_ = 0;
  int scroll_ = 0, maxScroll_ = 0;
  bool toolsFull_ = false;
  std::string threadId_, selectedId_;

  // Pending request being answered.
  std::string requestId_, answers_;
  size_t question_ = 0;
  uint32_t picked_ = 0;
  int choice_ = 0;

  // New thread.
  std::string projectId_, modelJson_;
  int mode_ = 0;
  std::string launchId_;

  struct Sent {
    std::string text, thread;
    bool launch;
  };
  std::map<uint32_t, Sent> sent_;

  std::vector<std::string> ssids_;
  std::string ssid_, pairHost_;
  bool scanning_ = false;

  std::map<uint64_t, uint8_t> lastSeen_;
  bool seeded_ = false;

  std::string toast_;
  uint32_t toastUntil_ = 0, lastInput_ = 0, lastDraw_ = 0;
  uint32_t shellRev_ = 0, threadRev_ = 0;
  bool dirty_ = true, muted_ = false;
  int brightness_ = -1;
  NetState lastState_ = NetState::Online;
};
