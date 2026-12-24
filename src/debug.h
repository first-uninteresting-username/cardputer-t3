// Serial console for testing on the device: press keys and read the screen back.
// Only in the `debug` build, because it can also read and answer threads.
#pragma once
#include <esp_heap_caps.h>
#include <WiFi.h>
#include <mbedtls/base64.h>

#include "app.h"

inline void debugLine(App& app, const std::string& l) {
  size_t sp = l.find(' ');
  std::string cmd = l.substr(0, sp), arg = sp == std::string::npos ? "" : l.substr(sp + 1);
  if (cmd == "type") {
    for (size_t i = 0; i < arg.size();) {
      Key k;
      k.ch = utf8Next(arg, i);
      app.press(k);
    }
  } else if (cmd == "key") {
    Key k;
    if (arg.compare(0, 5, "ctrl+") == 0) k.ctrl = true, k.ch = arg[5];
    else if (arg == "fn+tab") k.fn = true, k.code = KeyCode::Tab;
    else {
      static const char* const names[] = {"char", "enter", "back", "tab", "esc", "up", "down", "pgup", "pgdn"};
      for (int i = 1; i < 9; i++)
        if (arg == names[i]) k.code = (KeyCode)i;
    }
    app.press(k);
  } else if (cmd == "pair") {
    size_t s = arg.find(' ');
    app.net.pair(arg.substr(0, s), arg.substr(s + 1));
  } else if (cmd == "renew") {
    app.net.testRenew();
  } else if (cmd == "drop") {
    WiFi.disconnect();
  } else if (cmd == "shot") {
    const uint8_t* p = (const uint8_t*)app.canvas().getBuffer();
    Serial.println("SHOT 240 135");
    for (int y = 0; y < 135; y++) {
      unsigned char b[330];
      size_t n = 0;
      mbedtls_base64_encode(b, sizeof b, &n, p + y * 240, 240);
      b[n++] = '\n';
      // The USB console drops what does not fit its buffer.
      for (size_t at = 0; at < n;) {
        size_t w = Serial.write(b + at, min<size_t>(n - at, 64));
        at += w;
        if (!w) delay(1);
      }
    }
    Serial.println("END");
    return;
  } else if (cmd == "stat") {
    app.net.lock();
    Serial.printf("STAT board=%d lcd=%dx%d bright=%d rot=%d state=%d heap=%u min=%u block=%u threads=%u items=%u text=%u req=%u ready=%d/%d up=%lu msg=%s\n",
                  (int)M5.getBoard(), (int)M5.Display.width(), (int)M5.Display.height(), (int)M5.Display.getBrightness(), (int)M5.Display.getRotation(),
                  (int)app.net.state(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                  (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), (unsigned)app.model.threads.size(),
                  (unsigned)app.model.items.size(), (unsigned)app.model.textBytes(), (unsigned)app.model.requests.size(),
                  app.model.shellReady, app.model.threadReady, millis() / 1000, app.net.message().c_str());
    app.net.unlock();
    return;
  }
  Serial.println("OK");
}


inline void debugPoll(App& app) {
  static std::string l;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n') {
      debugLine(app, l);
      l.clear();
    } else if (c != '\r' && l.size() < 4000) {
      l += c;
    }
  }
}
