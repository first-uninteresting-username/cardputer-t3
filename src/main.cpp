#include "app.h"
#ifdef T3_DEBUG
#include "debug.h"
#endif

static App app;

void setup() {
  auto cfg = M5.config();
  M5Cardputer.begin(cfg, true);
  if (M5Cardputer.Display.width() < M5Cardputer.Display.height())
    M5Cardputer.Display.setRotation(M5Cardputer.Display.getRotation() ^ 1);
  Serial.begin(115200);
  app.begin();
}

void loop() {
  M5Cardputer.update();
#ifdef T3_DEBUG
  debugPoll(app);
#endif
  app.loop();
  delay(5);
}
