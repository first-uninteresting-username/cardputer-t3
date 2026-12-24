// Host tests for src/core with invented data. Run test/run.sh.
#include <cstdio>
#include <cstdlib>

#include "core/model.h"
#include "core/text.h"

static int failed = 0;
#define CHECK(x) ((x) ? (void)0 : (void)(failed++, printf("line %d: %s\n", __LINE__, #x)))

static void feed(Model& m, const std::string& frame, size_t step) {
  m.stream.reset();
  for (size_t i = 0; i < frame.size(); i += step)
    CHECK(m.stream.feed(frame.data() + i, std::min(step, frame.size() - i)));
  CHECK(m.stream.idle());
}
static std::string chunk(int rpc, const std::string& values) {
  return "{\"_tag\":\"Chunk\",\"requestId\":\"" + std::to_string(rpc) + "\",\"values\":[" + values + "]}";
}

static void shell(size_t step) {
  Model m;
  m.shellRpc = 1;
  feed(m, chunk(1, R"({"kind":"snapshot","snapshot":{"projects":[{"id":"p","title":"Demo"}],"threads":[
    {"id":"a","title":"Old","projectId":"p","status":"completed","latestUserMessageAt":"2026-01-01T00:00:00Z","settledAt":null,"modelSelection":{"instanceId":"x","model":"m-1"}},
    {"id":"b","title":"New","projectId":"p","status":"running","latestUserMessageAt":"2026-01-02T00:00:00Z"}]}})"), step);
  CHECK(m.shellReady && m.threads.size() == 2 && m.projects.size() == 1 && m.acks.size() == 1);
  CHECK(m.threads[0].id == "b" && m.threads[0].state == RunState::Busy);
  CHECK(m.models.size() == 1 && modelName(m.models[0]) == "m-1");
  // Later snapshots carry project metadata only and must not empty the list.
  feed(m, chunk(1, R"({"kind":"snapshot","snapshot":{"projects":[{"id":"p","title":"Demo 2"}],"threads":[]}})"), step);
  CHECK(m.threads.size() == 2 && m.projects[0].title == "Demo 2");
  feed(m, chunk(1, R"({"kind":"thread.patched","threadId":"a","patch":{"pendingRuntimeRequest":{"kind":"command"}}})"), step);
  CHECK(m.threads[0].id == "a" && m.threads[0].request == "command" && m.threads[0].title == "Old");
  feed(m, chunk(1, R"({"kind":"thread.patched","threadId":"a","patch":{"pendingRuntimeRequest":null}})"), step);
  CHECK(m.find("a")->request.empty());
  feed(m, chunk(1, R"({"kind":"thread.removed","threadId":"b","location":"active"})"), step);
  CHECK(m.threads.size() == 1);
  // A new subscription starts over.
  m.shellRpc = 2;
  feed(m, chunk(2, R"({"kind":"snapshot","snapshot":{"projects":[],"threads":[]}})"), step);
  CHECK(m.threads.empty());
}

static void thread(size_t step) {
  Model m;
  m.threadRpc = 3;
  m.open("t");
  feed(m, chunk(3, R"({"kind":"snapshot","projection":{"visibleTurnItems":[
    {"item":{"id":"u","type":"user_message","status":"completed","text":"Cześć"}},
    {"item":{"id":"r","type":"assistant_message","status":"running","text":"ż😀"}}]}})"), step);
  CHECK(m.threadReady && m.items.size() == 2 && m.items[1].units == 3);  // the emoji is two units
  auto delta = [&](int at, const char* text) {
    feed(m, chunk(3, R"({"kind":"text-delta","target":"message","id":"x","mirrorItemId":"r","offset":)" +
                         std::to_string(at) + ",\"chunk\":\"" + text + "\"}"), step);
  };
  delta(3, "\\u0142a");
  CHECK(m.items[1].units == 5 && m.items[1].text.find("ła") != std::string::npos && !m.resync);
  std::string before = m.items[1].text;
  delta(3, "ła");  // repeated
  CHECK(m.items[1].text == before && !m.resync);
  delta(9, "gap");
  CHECK(m.items[1].text == before && m.resync);

  feed(m, chunk(3, R"({"kind":"event","event":{"type":"turn-item.updated","payload":{"id":"q","type":"approval_request","status":"waiting","requestId":"r1","requestKind":"command","prompt":"ls","options":[{"decision":"accept","label":"Allow"},{"decision":"decline","label":"Deny"}]}}})"), step);
  CHECK(m.requests.size() == 1 && m.requests[0].decisions.size() == 2 && m.requests[0].decisions[1].value == "decline");
  feed(m, chunk(3, R"({"kind":"event","event":{"type":"runtime-request.updated","payload":{"id":"r1","status":"resolved"}}})"), step);
  CHECK(m.requests.empty());
  feed(m, chunk(3, R"({"kind":"event","event":{"type":"turn-item.updated","payload":{"id":"q2","type":"user_input_request","status":"waiting","requestId":"r2","questions":[{"id":"c","question":"Tea?","multiSelect":false,"options":[{"label":"Yes"},{"label":"No","value":"n"}]}]}}})"), step);
  CHECK(m.requests.size() == 1 && m.requests[0].question);
  CHECK(m.requests[0].questions[0].options[0].value == "Yes" && m.requests[0].questions[0].options[1].value == "n");

  m.textBudget = 2000;
  for (int i = 0; i < 40; i++)
    feed(m, chunk(3, "{\"kind\":\"event\",\"event\":{\"type\":\"turn-item.updated\",\"payload\":{\"id\":\"n" + std::to_string(i) +
                         "\",\"type\":\"assistant_message\",\"status\":\"completed\",\"text\":\"" + std::string(300, 'x') + "\"}}}"), step);
  CHECK(m.textBytes() <= 2000 && m.earlierHidden);
  feed(m, R"({"_tag":"Exit","requestId":"9","exit":{"_tag":"Failure","cause":[{"_tag":"Fail","error":{"message":"Nope"}}]}})", step);
  CHECK(m.results.size() == 1 && !m.results[0].ok && m.results[0].message == "Nope");
}

int main() {
  for (size_t step : {1, 7, 1400}) shell(step), thread(step);
  // The reader is lenient about missing values and commas, but reports damaged frames.
  for (const char* bad : {"}", "[1,}", "{\"a\":[}", "{\"a\":?}", "\"\\q\"", "\"\\u12x4\""}) {
    Model m;
    CHECK(!m.stream.feed(bad, strlen(bad)));
  }
  Model cut;
  CHECK(cut.stream.feed("{\"a\":[1", 7) && !cut.stream.idle());
  puts(failed ? "FAILED" : "ok");
  return failed != 0;
}
