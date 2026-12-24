// Client state, filled directly from the server's JSON stream.
#pragma once
#include <deque>
#include <string>
#include <vector>

#include "json.h"

enum class RunState : uint8_t { Idle, Busy, Waiting, Done, Failed, Stopped };
RunState parseRunState(const std::string& s);

extern const char* const kRuntimeModes[4];

struct Thread {
  std::string id, title, projectId;
  RunState state = RunState::Idle;
  bool settled = false, subagent = false, archived = false;
  std::string request;  // kind of the pending request, empty when none
  uint32_t activity = 0;  // unix seconds
  int8_t model = -1;      // index into Model::models
  uint8_t runtimeMode = 3;
};

struct Project {
  std::string id, title;
  bool archived = false;
};

enum class ItemKind : uint8_t { User, Assistant, Tool, Notice, Error, Plan, Thinking, Hidden };

struct Item {
  uint64_t key = 0;
  ItemKind kind = ItemKind::Hidden;
  RunState state = RunState::Idle;
  bool cut = false;
  uint32_t units = 0;  // UTF-16 length of the full text; text deltas name it as their offset
  std::string text;
  int16_t rows = -1;  // wrapped height, cached by the UI; -1 after a text change
};

struct Choice {
  std::string value, label;
};

struct Question {
  std::string id, text;
  std::vector<Choice> options;
  bool multi = false, custom = true, required = false;
};

struct Request {
  std::string id, kind, prompt, reason;
  bool question = false;
  std::vector<Choice> decisions;
  std::vector<Question> questions;
};

struct RpcResult {
  uint32_t id = 0;
  bool ok = false;
  std::string message;
};

class Model : public JsonHandler {
 public:
  Model();

  std::vector<Thread> threads;  // sorted for display
  std::vector<Project> projects;
  std::vector<std::string> models;  // distinct model selections, as JSON
  std::deque<Item> items;
  std::deque<Request> requests;
  std::string openThread;
  bool shellReady = false, threadReady = false;
  bool earlierHidden = false;  // older messages exist but are not held
  bool resync = false;         // a text delta did not fit; subscribe again
  uint32_t shellRev = 0, threadRev = 0;

  // Which RPC ids carry the two streams.
  uint32_t shellRpc = 0, threadRpc = 0;
  std::vector<uint32_t> acks;  // Chunk frames to acknowledge
  std::vector<RpcResult> results;

  void open(const std::string& threadId);
  void close();
  Thread* find(const std::string& id);
  const Project* project(const std::string& id) const;
  size_t textBytes() const { return textBytes_; }
  size_t textBudget = 40 * 1024;

  JsonStream stream{*this};

  size_t want(const char* path) override;
  bool raw(const char* path) override;
  void value(const char* path, JType, std::string&, uint32_t units, bool cut) override;
  void begin(const char* path) override;
  void end(const char* path) override;

 private:
  struct ItemDraft {
    std::string id, type, status, text, tool, title, description, extra, requestId;
    uint32_t units = 0;
    bool cut = false, streaming = false;
    int adds = -1, dels = -1, exitCode = 0;
    Request request;
  };
  struct DeltaDraft {
    std::string target, id, mirror, chunk;
    uint32_t offset = 0, units = 0;
    bool done = false;
  };

  const char* itemField(const char* path) const;
  const char* threadField(const char* path) const;
  const char* projectField(const char* path) const;
  void itemValue(const char* f, JType, std::string&, uint32_t units, bool cut);
  void threadValue(const char* f, JType, std::string&);
  void commitItem();
  void commitThread();
  void commitDelta();
  void removeThread(const std::string& id);
  void removeRequest(const std::string& id);
  void sortThreads();
  void trim();

  std::string tag_, kind_, event_, removedId_, exitTag_, exitMessage_, location_;
  uint32_t rpc_ = 0;
  uint32_t loadedShell_ = 0;  // subscription whose first snapshot arrived
  Thread thread_;
  bool threadPatch_ = false, threadDeleted_ = false;
  uint32_t seenFields_ = 0;
  Project project_;
  ItemDraft item_;
  DeltaDraft delta_;
  size_t textBytes_ = 0;
};

uint64_t hashId(const std::string& s);
uint32_t parseIsoTime(const std::string& s);
// "claude-opus-5-5" out of a model selection's JSON.
std::string modelName(const std::string& selection);
