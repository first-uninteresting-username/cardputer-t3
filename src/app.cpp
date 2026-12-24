#include "app.h"

#include <Preferences.h>
#include <WiFi.h>

#include <algorithm>

#include "core/proto.h"
#include "font_6x12.h"

namespace {
const lgfx::U8g2font kFont(u8g2_font_6x12_te);
constexpr int kCw = 6, kRow = 12, kW = 240, kH = 135, kHeader = 14;
constexpr int kBase = 9;  // the font draws from its baseline
constexpr int kCols = (kW - 6) / kCw;  // transcript columns, after the left bar

constexpr uint16_t rgb(int r, int g, int b) { return (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3; }
constexpr uint16_t kText = rgb(235, 235, 235), kDim = rgb(130, 130, 140), kFaint = rgb(70, 70, 85),
                   kAccent = rgb(120, 170, 255), kGood = rgb(90, 210, 120), kWarn = rgb(255, 190, 60),
                   kBad = rgb(255, 90, 90), kCode = rgb(250, 190, 140), kPanel = rgb(36, 36, 85),
                   kSelect = rgb(36, 73, 170);

uint16_t stateColor(RunState s) {
  switch (s) {
    case RunState::Busy: return kAccent;
    case RunState::Waiting: return kWarn;
    case RunState::Failed: return kBad;
    case RunState::Done: return kGood;
    default: return kDim;
  }
}

const char* modeLabel(int m) {
  static const char* const labels[] = {"ask first", "auto-accept edits", "auto", "full access"};
  return labels[m & 3];
}

std::vector<Choice> decisionsOf(const Request& r) {
  if (!r.decisions.empty()) return r.decisions;
  return {{"accept", "Allow once"}, {"acceptForSession", "Allow for this session"}, {"decline", "Deny"}};
}
}  // namespace

// ---- lifecycle ----

void App::begin() {
  c_.setColorDepth(8);
  c_.createSprite(kW, kH);
  c_.setFont(&kFont);
  c_.setTextWrap(false);
  Preferences p;
  if (p.begin("t3", true)) {
    muted_ = p.getBool("mute", false);
    p.end();
  }
  lastInput_ = millis();
  net.begin(&model);
}

void App::loop() {
  std::vector<Key> keys;
  keys_.poll(keys);
  for (auto& k : keys) press(k);

  NetState s = net.state();
  if (s != lastState_) {
    lastState_ = s;
    dirty_ = true;
    if (s == NetState::NoWifi && !net.message().empty()) toast(net.message());
    if (s == NetState::NoWifi && screen_ != Screen::Wifi && screen_ != Screen::WifiPassword) go(Screen::Wifi);
    if (s == NetState::NeedPairing && screen_ != Screen::Host && screen_ != Screen::Code) go(Screen::Host);
    if (s == NetState::Online && (screen_ == Screen::Host || screen_ == Screen::Code || screen_ == Screen::Wifi ||
                                  screen_ == Screen::WifiPassword))
      go(Screen::List);
  }
  if (scanning_) {
    int n = WiFi.scanComplete();
    if (n >= 0) {
      scanning_ = false;
      ssids_.clear();
      for (int i = 0; i < n; i++) {
        std::string name = WiFi.SSID(i).c_str();
        if (!name.empty() && std::find(ssids_.begin(), ssids_.end(), name) == ssids_.end()) ssids_.push_back(name);
      }
      WiFi.scanDelete();
      dirty_ = true;
    } else if (n == WIFI_SCAN_FAILED) {
      WiFi.scanNetworks(true);
    }
  }

  net.lock();
  checkResults();
  if (model.shellRev != shellRev_) {
    shellRev_ = model.shellRev;
    watchThreads();
    dirty_ = true;
  }
  if (model.threadRev != threadRev_) {
    threadRev_ = model.threadRev;
    dirty_ = true;
  }
  net.unlock();

  power();
  uint32_t t = millis();
  // Once a second for ages, the battery and the activity dots.
  if (t - lastDraw_ > (dirty_ ? 40u : 1000u) && brightness_ != 0) {
    dirty_ = false;
    lastDraw_ = t;
    net.lock();
    draw();
    net.unlock();
      c_.pushSprite(&M5Cardputer.Display, 0, 0);
  }
}

void App::power() {
  uint32_t idle = millis() - lastInput_;
  // A dark screen during setup looks like a dead device.
  bool setup = screen_ == Screen::Wifi || screen_ == Screen::WifiPassword || screen_ == Screen::Host ||
               screen_ == Screen::Code;
  int want = idle < 60000 ? 110 : idle < 180000 || setup ? 40 : 0;
  if (want == brightness_) return;
  if (brightness_ == 0) dirty_ = true;
  brightness_ = want;
  M5Cardputer.Display.setBrightness(want);
}

void App::beep(bool attention) {
  if (muted_) return;
  M5Cardputer.Speaker.setVolume(70);
  M5Cardputer.Speaker.tone(attention ? 1400 : 900, 90);
  if (attention) {
    delay(120);
    M5Cardputer.Speaker.tone(1900, 90);
  }
}

void App::toast(const std::string& s) {
  toast_ = s;
  toastUntil_ = millis() + 4000;
  dirty_ = true;
}

// Reports threads that finished or need an answer since the last update.
void App::watchThreads() {
  if (!model.shellReady) return;
  for (auto& t : model.threads) {
    if (t.subagent) continue;
    uint8_t now = !t.request.empty() || t.state == RunState::Waiting ? 2 : t.state == RunState::Busy ? 1 : 0;
    uint64_t key = hashId(t.id);
    auto seen = lastSeen_.find(key);
    uint8_t before = seen == lastSeen_.end() ? 0 : seen->second;
    lastSeen_[key] = now;
    if (!seeded_ || now == before || now == 1 || (now == 0 && before == 0)) continue;
    bool visible = screen_ == Screen::Thread && threadId_ == t.id && brightness_ != 0;
    beep(now == 2);
    lastInput_ = std::max(lastInput_, millis() - 30000);  // light the screen for a moment
    if (!visible) toast((now == 2 ? "Needs you: " : t.state == RunState::Failed ? "Failed: " : "Done: ") + t.title);
  }
  seeded_ = true;
}

void App::checkResults() {
  for (auto& r : model.results) {
    auto it = sent_.find(r.id);
    if (it == sent_.end()) continue;
    if (!r.ok) {
      toast(r.message.empty() ? "The server refused that" : r.message);
      // Give the text back instead of losing it.
      if (!it->second.text.empty() && input_.empty()) {
        if (it->second.launch && screen_ == Screen::Thread) go(Screen::Compose);
        if (screen_ == Screen::Compose || (screen_ == Screen::Thread && threadId_ == it->second.thread))
          input_ = it->second.text;
      }
    } else if (it->second.launch && screen_ == Screen::Thread && threadId_ == it->second.thread) {
      net.watch(threadId_);  // it exists now
    }
    sent_.erase(it);
  }
  model.results.clear();
}

void App::go(Screen s) {
  drafts_[screen_] = input_;
  input_.clear();
  screen_ = s;
  cursor_ = top_ = 0;
  scroll_ = 0;
  if (s == Screen::Wifi) {
    ssids_.clear();
    scanning_ = true;
    WiFi.mode(WIFI_STA);
    WiFi.scanDelete();
    WiFi.scanNetworks(true);
  }
  if (s == Screen::Host) input_ = pairHost_.empty() ? net.host() : pairHost_;
  if (s == Screen::Compose) input_ = drafts_[s];
  if (s == Screen::List) {
    auto rows = visibleThreads();
    for (size_t i = 0; i < rows.size(); i++)
      if (model.threads[rows[i]].id == selectedId_) cursor_ = i;
  }
  dirty_ = true;
}

void App::openThread(const std::string& id) {
  go(Screen::Thread);
  threadId_ = selectedId_ = id;
  requestId_.clear();
  net.watch(id);
}

// ---- input ----

bool App::edit(const Key& k, size_t limit) {
  if (k.code == KeyCode::Back) {
    if (k.fn || k.ctrl) input_.clear();
    else utf8Pop(input_);
    return true;
  }
  if (k.code == KeyCode::Char && !k.ctrl && !k.fn && k.ch >= 32 && input_.size() < limit) {
    utf8Append(input_, k.ch);
    return true;
  }
  return false;
}

void App::press(const Key& raw) {
  bool wasDark = brightness_ == 0;
  lastInput_ = millis();
  dirty_ = true;
  if (wasDark) return;  // the first press only wakes the screen
  Key k = raw;
  bool typing = screen_ == Screen::WifiPassword || screen_ == Screen::Host || screen_ == Screen::Code ||
                screen_ == Screen::Thread || screen_ == Screen::Compose;
  if (k.code == KeyCode::Char && !k.ctrl) {
    if (k.ch == '`' && (!typing || input_.empty())) k.code = KeyCode::Esc;
    if (!typing && k.ch == ';') k.code = KeyCode::Up;
    if (!typing && k.ch == '.') k.code = KeyCode::Down;
    if (!typing && k.ch == ',') k.code = KeyCode::PageUp;
    if (!typing && k.ch == '/') k.code = KeyCode::PageDown;
  }
  net.lock();
  switch (screen_) {
    case Screen::Wifi:
      if (k.code == KeyCode::Enter && cursor_ < (int)ssids_.size()) {
        ssid_ = ssids_[cursor_];
        go(Screen::WifiPassword);
      } else if (k.ch == 'r') {
        go(Screen::Wifi);
      } else if (k.code == KeyCode::Esc && net.state() != NetState::NoWifi) {
        go(Screen::List);
      } else {
        keyList(k);
      }
      break;
    case Screen::WifiPassword:
      if (k.code == KeyCode::Enter) {
        net.setWifi(ssid_, input_);
        input_.clear();
        go(Screen::List);
      } else if (k.code == KeyCode::Esc) {
        go(Screen::Wifi);
      } else {
        edit(k, 63);
      }
      break;
    case Screen::Host:
      if (k.code == KeyCode::Enter && !input_.empty()) {
        pairHost_ = input_;
        go(Screen::Code);
      } else if (k.code == KeyCode::Esc && net.state() != NetState::NeedPairing) {
        go(Screen::List);
      } else {
        edit(k, 120);
      }
      break;
    case Screen::Code:
      if (k.code == KeyCode::Enter && !input_.empty()) {
        net.pair(pairHost_, input_);
        input_.clear();
        toast("Pairing...");
      } else if (k.code == KeyCode::Esc) {
        go(Screen::Host);
      } else {
        edit(k, 24);
      }
      break;
    case Screen::Thread: keyThread(k); break;
    case Screen::Compose: keyCompose(k); break;
    case Screen::List:
    case Screen::Project:
    case Screen::Menu: keyList(k); break;
  }
  net.unlock();
}

std::vector<int> App::visibleThreads() const {
  std::vector<int> v;
  for (size_t i = 0; i < model.threads.size(); i++)
    if (!model.threads[i].subagent) v.push_back(i);
  return v;
}

void App::keyList(const Key& k) {
  std::vector<int> threads;
  std::vector<int> projects;
  int count = 0;
  if (screen_ == Screen::List) {
    threads = visibleThreads();
    count = threads.size();
  } else if (screen_ == Screen::Project) {
    for (size_t i = 0; i < model.projects.size(); i++)
      if (!model.projects[i].archived) projects.push_back(i);
    count = projects.size();
  } else if (screen_ == Screen::Menu) {
    count = 4;
  } else {
    count = ssids_.size();
  }
  if (k.code == KeyCode::Up) cursor_--;
  if (k.code == KeyCode::Down) cursor_++;
  if (k.code == KeyCode::PageUp) cursor_ -= 8;
  if (k.code == KeyCode::PageDown) cursor_ += 8;
  cursor_ = std::max(0, std::min(cursor_, count - 1));

  if (screen_ == Screen::List) {
    if (cursor_ < count) selectedId_ = model.threads[threads[cursor_]].id;
    if (k.code == KeyCode::Enter && count) {
      openThread(std::string(selectedId_));
    } else if (k.code == KeyCode::Char && k.ch == 'n') {
      go(Screen::Project);
    } else if (k.code == KeyCode::Tab || (k.code == KeyCode::Char && k.ch == 'm')) {
      go(Screen::Menu);
    } else if (k.code == KeyCode::Char && k.ch == 's' && count) {
      uint32_t id = net.request("orchestration.dispatchCommand", payload::settleThread(selectedId_, Net::uuid()));
      sent_[id] = {"", selectedId_, false};
      toast("Settling the thread");
    }
  } else if (screen_ == Screen::Project) {
    if (k.code == KeyCode::Esc) go(Screen::List);
    if (k.code == KeyCode::Enter && count) {
      std::string id = model.projects[projects[cursor_]].id;
      // Start from what was last used in this project, or anywhere.
      const Thread* last = nullptr;
      for (int own = 1; own >= 0 && !last; own--)
        for (auto& t : model.threads)
          if (t.model >= 0 && !t.subagent && (!own || t.projectId == id) && (!last || t.activity > last->activity))
            last = &t;
      if (!last) {
        toast("Start the first thread in the T3 Code app");
        return;
      }
      projectId_ = id;
      modelJson_ = model.models[last->model];
      mode_ = last->runtimeMode;
      go(Screen::Compose);
    }
  } else if (screen_ == Screen::Menu) {
    if (k.code == KeyCode::Esc) go(Screen::List);
    if (k.code == KeyCode::Enter) {
      if (cursor_ == 0) {
        muted_ = !muted_;
        Preferences p;
        if (p.begin("t3", false)) {
          p.putBool("mute", muted_);
          p.end();
        }
      } else if (cursor_ == 1) {
        go(Screen::Wifi);
      } else if (cursor_ == 2) {
        go(Screen::Host);
      } else {
        net.forget();
        pairHost_.clear();
        go(Screen::Host);
      }
    }
  }
}

void App::keyCompose(const Key& k) {
  if (k.code == KeyCode::Esc) {
    go(Screen::Project);
  } else if (k.code == KeyCode::Tab) {
    if (k.fn) {
      mode_ = (mode_ + 1) % 4;
    } else {
      auto it = std::find(model.models.begin(), model.models.end(), modelJson_);
      if (it == model.models.end() || ++it == model.models.end()) it = model.models.begin();
      if (it != model.models.end()) modelJson_ = *it;
    }
  } else if (k.code == KeyCode::Enter) {
    if (oneLine(input_, 10).empty()) return;
    std::string id = Net::uuid(), body = input_;
    uint32_t rpc = net.request("orchestration.launchThread",
                               payload::launchThread(projectId_, id, body, modelJson_, kRuntimeModes[mode_],
                                                     Net::uuid(), Net::uuid()));
    sent_[rpc] = {body, id, true};
    input_.clear();
    go(Screen::Thread);
    drafts_[Screen::Compose].clear();
    threadId_ = selectedId_ = id;
    requestId_.clear();
    net.watch("");  // watched once the server confirms it
  } else {
    edit(k);
  }
}

void App::sendMessage() {
  if (oneLine(input_, 10).empty()) return;
  uint32_t id = net.request("orchestration.dispatchCommand",
                            payload::sendMessage(threadId_, input_, Net::uuid(), Net::uuid()));
  sent_[id] = {input_, threadId_, false};
  input_.clear();
  scroll_ = 0;
}

void App::keyThread(const Key& k) {
  if (k.code == KeyCode::Esc) {
    net.watch("");
    go(Screen::List);
    return;
  }
  if (k.code == KeyCode::Up) scroll_ += kRow * 2;
  if (k.code == KeyCode::Down) scroll_ -= kRow * 2;
  if (k.code == KeyCode::PageUp) scroll_ += 84;
  if (k.code == KeyCode::PageDown) scroll_ -= 84;
  scroll_ = std::max(0, std::min(scroll_, maxScroll_));
  if (k.ctrl && k.ch == 'c') {
    uint32_t id = net.request("orchestration.dispatchCommand", payload::stopThread(threadId_, Net::uuid()));
    sent_[id] = {"", threadId_, false};
    toast("Stopping...");
    return;
  }
  if (k.ctrl && k.ch == 't') {
    toolsFull_ = !toolsFull_;
    for (auto& i : model.items) i.rows = -1;
    return;
  }
  if (!model.requests.empty() && model.openThread == threadId_) {
    keyRequest(k, model.requests.front());
    return;
  }
  if (k.code == KeyCode::Enter) sendMessage();
  else edit(k);
}

void App::submitAnswer(const Request& r, const std::string& json) {
  uint32_t id = net.request("orchestration.dispatchCommand", json);
  sent_[id] = {"", threadId_, false};
  // Hide it now; the server sends it again if the answer does not go through.
  std::string gone = r.id;
  for (auto it = model.requests.begin(); it != model.requests.end(); ++it)
    if (it->id == gone) {
      model.requests.erase(it);
      break;
    }
  requestId_.clear();
  input_.clear();
  scroll_ = 0;
}

void App::keyRequest(const Key& k, const Request& r) {
  if (requestId_ != r.id) {
    // Keys pressed before the request was drawn must not answer it.
    requestId_ = r.id;
    question_ = choice_ = 0;
    picked_ = 0;
    answers_ = "{";
    return;
  }
  int digit = k.code == KeyCode::Char && k.ch >= '1' && k.ch <= '9' && input_.empty() ? k.ch - '1' : -1;
  if (!r.question) {
    auto choices = decisionsOf(r);
    if (k.code == KeyCode::Tab) choice_ = (choice_ + 1) % choices.size();
    if (digit >= 0 && digit < (int)choices.size())
      submitAnswer(r, payload::decide(threadId_, r.id, choices[digit].value, Net::uuid()));
    else if (k.code == KeyCode::Enter)
      toast("Press a number to answer");
    return;
  }
  if (question_ >= r.questions.size()) return;
  const Question& q = r.questions[question_];
  std::string value;
  if (k.code == KeyCode::Tab && !q.options.empty()) {
    choice_ = (choice_ + 1) % q.options.size();
  } else if (digit >= 0 && digit < (int)q.options.size()) {
    if (q.multi) picked_ ^= 1u << digit;
    else value = jsonQuote(q.options[digit].value);
  } else if (k.code == KeyCode::Enter) {
    if (!input_.empty() && q.custom) {
      value = jsonQuote(input_);
    } else if (q.multi && (picked_ || !q.required)) {
      value = "[";
      for (size_t i = 0; i < q.options.size() && i < 32; i++)
        if (picked_ >> i & 1) value += (value.size() > 1 ? "," : "") + jsonQuote(q.options[i].value);
      value += "]";
    } else {
      toast(q.custom ? "Pick a number or type an answer" : "Pick a number");
    }
  } else if (q.custom) {
    edit(k);
  }
  if (value.empty()) return;
  answers_ += (answers_.size() > 1 ? "," : "") + jsonQuote(q.id) + ":" + value;
  input_.clear();
  picked_ = 0;
  choice_ = 0;
  if (++question_ == r.questions.size())
    submitAnswer(r, payload::answer(threadId_, r.id, answers_ + "}", Net::uuid()));
}

// ---- drawing ----

void App::text(int x, int y, const std::string& s, uint16_t color) {
  c_.setTextColor(color);
  for (size_t i = 0; i < s.size() && x < kW;) {
    uint32_t cp = utf8Next(s, i);
    if (cp != ' ') c_.drawChar(cp, x, y + kBase);
    x += kCw;
  }
}

// Draws wrapped plain text and returns its height.
int App::paragraph(int x, int y, const std::string& s, uint16_t color, int maxRows, bool paint) {
  Wrapper w(s, (kW - x - 2) / kCw, false);
  c_.setTextColor(color);
  int rows = 0;
  while (rows < maxRows && w.next([&](int col, uint32_t cp, const Style&) {
    if (paint && cp != ' ') c_.drawChar(cp, x + col * kCw, y + rows * kRow + kBase);
  }))
    rows++;
  return rows * kRow;
}

std::string App::age(uint32_t t) const {
  uint32_t now = net.now();
  if (!now || !t) return "";
  uint32_t d = now > t ? now - t : 0;
  if (d < 60) return "now";
  if (d < 3600) return std::to_string(d / 60) + "m";
  if (d < 86400) return std::to_string(d / 3600) + "h";
  return std::to_string(d / 86400) + "d";
}

void App::drawHeader(const std::string& title) {
  c_.fillRect(0, 0, kW, kHeader, kPanel);
  std::string right;
  uint16_t color = kDim;
  switch (net.state()) {
    case NetState::Online: right = std::to_string(M5Cardputer.Power.getBatteryLevel()) + "%"; break;
    case NetState::NoWifi: right = "no Wi-Fi"; color = kBad; break;
    case NetState::WifiConnecting: right = "Wi-Fi..."; color = kWarn; break;
    case NetState::NeedPairing: right = "not paired"; color = kWarn; break;
    case NetState::Connecting: right = "connecting"; color = kWarn; break;
    case NetState::Retrying: right = "offline"; color = kBad; break;
  }
  text(kW - 3 - right.size() * kCw, 1, right, color);
  text(3, 1, ellipsize(title, (kW - 12) / kCw - right.size()), kText);
}

void App::draw() {
  c_.fillScreen(TFT_BLACK);
  switch (screen_) {
    case Screen::List: drawList(); break;
    case Screen::Thread: drawThread(); break;
    case Screen::Wifi:
      drawHeader("Choose Wi-Fi");
      if (ssids_.empty()) text(4, 30, scanning_ ? "Scanning..." : "No networks found", kDim);
      {
        std::vector<std::string> rows;
        for (auto& s : ssids_) rows.push_back(drawable(s));
        drawRows(rows, kHeader + 2, kH - 13);
      }
      text(3, kH - 12, "Enter select   r rescan", kFaint);
      break;
    case Screen::WifiPassword: drawPrompt("Password for " + drawable(ssid_), "Empty for an open network", false); break;
    case Screen::Host: drawPrompt("T3 Code server", "Address, for example t3.example.com", false); break;
    case Screen::Code: drawPrompt("Pairing code", "On the server, run: t3 pair", false); break;
    case Screen::Project: {
      drawHeader("New thread in...");
      std::vector<std::string> rows;
      for (auto& p : model.projects)
        if (!p.archived) rows.push_back(p.title);
      drawRows(rows, kHeader + 2, kH);
      break;
    }
    case Screen::Menu:
      drawHeader("Menu");
      drawRows({muted_ ? "Sound: off" : "Sound: on", "Change Wi-Fi", "Pair with a server", "Sign out and forget key"},
               kHeader + 2, kH - 28);
      text(3, kH - 25, ellipsize(net.serverLabel() + "  " + net.host(), 39), kDim);
      text(3, kH - 12, "T3 Cardputer " T3_VERSION, kFaint);
      break;
    case Screen::Compose: {
      const Project* p = model.project(projectId_);
      drawHeader("New: " + (p ? p->title : ""));
      text(3, 18, ellipsize(modelName(modelJson_), 38), kAccent);
      size_t effort = modelJson_.find("\"effort\",\"value\":\"");
      if (effort != std::string::npos) {
        effort += 18;
        text(3, 30, "effort " + modelJson_.substr(effort, modelJson_.find('"', effort) - effort), kDim);
      }
      text(3, 42, modeLabel(mode_), mode_ == 3 ? kWarn : kDim);
      text(3, 58, "Tab model   Fn+Tab access", kFaint);
      drawInput("What should the agent do?", kH, 5);
      break;
    }
  }
  if ((int32_t)(toastUntil_ - millis()) > 0) {
    int h = paragraph(8, 0, toast_, kText, 3, false);
    c_.fillRoundRect(3, kHeader + 3, kW - 6, h + 6, 3, kSelect);
    paragraph(8, kHeader + 6, toast_, kText, 3);
  }
}

void App::drawPrompt(const std::string& title, const std::string& hint, bool secret) {
  drawHeader(title);
  text(4, 22, hint, kDim);
  std::string m = net.message();
  if (!m.empty()) paragraph(4, 44, m, kBad, 3);
  drawInput("", kH, 3, secret);
}

void App::drawRows(const std::vector<std::string>& rows, int top, int bottom) {
  int fit = (bottom - top) / kRow, n = rows.size();
  cursor_ = std::max(0, std::min(cursor_, n - 1));
  top_ = std::max(std::min(top_, cursor_), cursor_ - fit + 1);
  for (int i = top_; i < n && i < top_ + fit; i++) {
    int y = top + (i - top_) * kRow;
    if (i == cursor_) c_.fillRect(0, y, kW, kRow, kSelect);
    text(4, y, ellipsize(rows[i], 38), kText);
  }
}

void App::drawList() {
  drawHeader(net.serverLabel().empty() ? "T3 Code" : "T3 Code - " + net.serverLabel());
  auto rows = visibleThreads();
  int top = kHeader + 1, bottom = kH - 13, fit = (bottom - top) / kRow, n = rows.size();
  if (!n) {
    std::string m = net.message();
    paragraph(4, 40, !m.empty() ? m : net.state() == NetState::Online ? (model.shellReady ? "No threads. Press n to start one." : "Loading...") : "Connecting...",
              m.empty() ? kDim : kBad, 4);
  }
  // Keep the selection on the same thread when the order changes.
  for (int i = 0; i < n; i++)
    if (model.threads[rows[i]].id == selectedId_) cursor_ = i;
  cursor_ = std::max(0, std::min(cursor_, n - 1));
  top_ = std::max(std::min(top_, cursor_), cursor_ - fit + 1);
  for (int i = top_; i < n && i < top_ + fit; i++) {
    const Thread& t = model.threads[rows[i]];
    int y = top + (i - top_) * kRow;
    if (i == cursor_) c_.fillRect(0, y, kW, kRow, kSelect);
    bool asks = !t.request.empty();
    uint16_t dot = asks ? kWarn : stateColor(t.state);
    if (t.settled && !asks) c_.drawCircle(6, y + 6, 2, kFaint);
    else c_.fillCircle(6, y + 6, 3, dot);
    std::string a = asks ? "asks" : t.state == RunState::Busy ? "runs" : age(t.activity);
    text(kW - 3 - a.size() * kCw, y, a, asks ? kWarn : kDim);
    text(14, y, ellipsize(t.title, 32), t.settled && i != cursor_ ? kDim : kText);
  }
  if (n) {
    const Thread& t = model.threads[rows[cursor_]];
    const Project* p = model.project(t.projectId);
    std::string m = t.model >= 0 ? modelName(model.models[t.model]) : "";
    text(3, kH - 12, ellipsize((p ? p->title : "?") + " | " + m, 28), kDim);
  }
  text(kW - 3 - 10 * kCw, kH - 12, "n new Tab=", kFaint);
}

int App::drawInput(const std::string& hint, int bottom, int maxRows, bool) {
  std::string shown = input_ + "_";
  int cols = (kW - 8) / kCw;
  int rows = Wrapper::rows(shown, cols, false);
  int used = std::min(rows, maxRows);
  int top = bottom - used * kRow - 4;
  c_.fillRect(0, top, kW, bottom - top, kPanel);
  c_.drawFastHLine(0, top, kW, kFaint);
  if (input_.empty()) {
    text(4, top + 3, "_" + hint, kDim);
    return top;
  }
  Wrapper w(shown, cols, false);
  c_.setTextColor(kText);
  int row = 0;
  while (w.next([&](int col, uint32_t cp, const Style&) {
    int y = row - (rows - used);
    if (y >= 0 && cp != ' ') c_.drawChar(cp, 4 + col * kCw, top + 3 + y * kRow + kBase);
  }))
    row++;
  return top;
}

int App::itemHeight(Item& it) {
  if (it.kind == ItemKind::Thinking || it.kind == ItemKind::Hidden || it.text.empty()) return 0;
  if (it.rows < 0) {
    it.rows = it.kind == ItemKind::Tool && !toolsFull_ ? 1
                                                       : Wrapper::rows(it.text, kCols, it.kind == ItemKind::Assistant ||
                                                                                           it.kind == ItemKind::Plan);
    if (it.cut) it.rows++;
  }
  return it.rows * kRow + (it.kind == ItemKind::Tool ? 0 : 4);
}

void App::drawItem(Item& it, int y, int top, int bottom) {
  uint16_t base = kText, bar = 0;
  switch (it.kind) {
    case ItemKind::User: base = rgb(190, 215, 255); bar = kAccent; break;
    case ItemKind::Tool: base = it.state == RunState::Failed ? kBad : it.state == RunState::Busy ? kAccent : kDim; break;
    case ItemKind::Notice: base = kWarn; break;
    case ItemKind::Error: base = kBad; bar = kBad; break;
    case ItemKind::Plan: bar = kGood; break;
    default: break;
  }
  int h = it.rows * kRow;
  if (it.kind != ItemKind::Tool) y += 2;
  if (bar) c_.fillRect(0, y, 2, h, bar);
  if (it.kind == ItemKind::Tool && !toolsFull_) {
    text(5, y, ellipsize(it.text, kCols), base);
    return;
  }
  bool md = it.kind == ItemKind::Assistant || it.kind == ItemKind::Plan;
  Wrapper w(it.text, kCols, md);
  int row = y;
  uint16_t last = 0;
  bool first = true;
  while (row < bottom && w.next([&](int col, uint32_t cp, const Style& s) {
    if (row + kRow <= top || cp == ' ') return;
    uint16_t color = s.block || s.code ? kCode : s.heading ? kAccent : s.bold ? kGood : base;
    if (first || color != last) c_.setTextColor(last = color);
    first = false;
    c_.drawChar(cp, 5 + col * kCw, row + kBase);
  }))
    row += kRow;
  if (it.cut && row < bottom) text(5, row, "[cut: read the rest in the app]", kWarn);
}

int App::drawRequest(const Request& r, int bottom) {
  struct Line {
    std::string label;
    bool on;
  };
  std::vector<Line> lines;
  std::string head;
  bool typed = false, multi = false;
  if (!r.question) {
    head = (r.kind.empty() ? std::string("permission") : r.kind) + ": " + (r.prompt.empty() ? r.reason : r.prompt);
    for (auto& c : decisionsOf(r)) lines.push_back({c.label.empty() ? c.value : c.label, false});
  } else if (question_ < r.questions.size()) {
    const Question& q = r.questions[question_];
    multi = q.multi;
    if (r.questions.size() > 1)
      head = "(" + std::to_string(question_ + 1) + "/" + std::to_string(r.questions.size()) + ") ";
    head += q.text;
    for (size_t i = 0; i < q.options.size(); i++) lines.push_back({q.options[i].label, bool(picked_ >> i & 1)});
    typed = q.custom;
  }
  if (typed) bottom = drawInput(multi ? "numbers toggle, Enter sends" : "or type an answer", bottom, 2);
  int fit = std::min<int>(lines.size(), typed ? 4 : 5);
  int first = std::max(0, std::min<int>(choice_ - fit + 1, lines.size() - fit));
  int headRows = std::max(2, (bottom - kHeader - 8) / kRow - fit);
  int headH = paragraph(4, 0, head, kText, headRows, false);
  int top = bottom - headH - fit * kRow - 6;
  c_.fillRect(0, top, kW, bottom - top, kPanel);
  c_.drawFastHLine(0, top, kW, kWarn);
  paragraph(4, top + 3, head, kWarn, headRows);
  for (int i = 0; i < fit; i++) {
    const Line& l = lines[first + i];
    std::string s = std::to_string(first + i + 1) + (multi ? (l.on ? " [x] " : " [ ] ") : " ") + l.label;
    text(4, top + 4 + headH + i * kRow, ellipsize(s, 38), l.on ? kGood : kText);
  }
  if ((int)lines.size() > fit) text(kW - 4 * kCw, top + 4 + headH, "Tab", kDim);
  return top;
}

void App::drawThread() {
  Thread* t = model.find(threadId_);
  int bottom = kH;
  bool held = model.openThread == threadId_;
  if (held && !model.requests.empty()) {
    const Request& r = model.requests.front();
    if (requestId_ != r.id) {
      requestId_ = r.id;
      question_ = choice_ = 0;
      picked_ = 0;
      answers_ = "{";
    }
    bottom = drawRequest(r, kH);
  } else {
    bottom = drawInput(t && t->state == RunState::Busy ? "steer the agent..." : "message...", kH, 3);
  }
  bool busy = t && t->state == RunState::Busy;
  if (busy) {
    bottom -= kRow;
    text(5, bottom, std::string("working") + std::string(1 + millis() / 1000 % 3, '.') + "   Ctrl+C stops", kAccent);
  }

  int top = kHeader, total = 0;
  if (held)
    for (auto& i : model.items) total += itemHeight(i);
  maxScroll_ = std::max(0, total - (bottom - top));
  scroll_ = std::max(0, std::min(scroll_, maxScroll_));
  if (!total) text(5, 50, held && model.threadReady ? "No messages yet" : "Loading...", kDim);
  int y = bottom + scroll_;
  // Short threads start at the top.
  if (total < bottom - top) y = top + total;
  c_.setClipRect(0, top, kW, bottom - top);
  if (held)
    for (auto it = model.items.rbegin(); it != model.items.rend() && y > top; ++it) {
      int h = itemHeight(*it);
      y -= h;
      if (h && y < bottom) drawItem(*it, y, top, bottom);
    }
  if (scroll_ == maxScroll_ && held && model.earlierHidden && maxScroll_) {
    c_.fillRect(0, top, kW, kRow, TFT_BLACK);
    text(5, top, "older messages are in the app", kFaint);
  }
  c_.clearClipRect();
  if (maxScroll_) {
    int track = bottom - top, bar = std::max(8, track * track / std::max(1, total));
    c_.fillRect(kW - 2, top + (track - bar) * (maxScroll_ - scroll_) / maxScroll_, 2, bar, kFaint);
  }
  drawHeader(t ? t->title : "New thread");
}
