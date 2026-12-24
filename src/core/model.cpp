#include "model.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "text.h"

namespace {
constexpr size_t kMaxThreads = 80;
constexpr size_t kMaxModels = 24;
constexpr size_t kMaxItems = 300;
constexpr size_t kBodyCap = 8 * 1024;

// The rest of `path` after `prefix`, or null.
const char* after(const char* path, const char* prefix) {
  size_t n = strlen(prefix);
  return strncmp(path, prefix, n) == 0 ? path + n : nullptr;
}
bool is(const char* a, const char* b) { return a && strcmp(a, b) == 0; }

enum ThreadFieldBit : uint32_t {
  kTitle = 1, kProject = 2, kStatus = 4, kSettled = 8, kRequest = 16, kActivity = 32,
  kModel = 64, kMode = 128, kSubagent = 256, kArchived = 512,
};
}  // namespace

const char* const kRuntimeModes[4] = {"approval-required", "auto-accept-edits", "auto", "full-access"};

uint64_t hashId(const std::string& s) {
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
  return h;
}

uint32_t parseIsoTime(const std::string& s) {
  int y, mo, d, h, mi, se;
  if (sscanf(s.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) != 6) return 0;
  // Days from civil, so this does not depend on the C library's time zone.
  y -= mo <= 2;
  int era = y / 400, yoe = y - era * 400;
  int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  int64_t days = (int64_t)era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
  return (uint32_t)(days * 86400 + h * 3600 + mi * 60 + se);
}

std::string modelName(const std::string& selection) {
  size_t at = selection.find("\"model\":\"");
  if (at == std::string::npos) return "?";
  at += 9;
  return selection.substr(at, selection.find('"', at) - at);
}

RunState parseRunState(const std::string& s) {
  if (s == "running" || s == "preparing" || s == "queued" || s == "starting") return RunState::Busy;
  if (s == "waiting" || s == "pending") return RunState::Waiting;
  if (s == "completed") return RunState::Done;
  if (s == "failed") return RunState::Failed;
  if (s == "interrupted" || s == "cancelled" || s == "rolled_back") return RunState::Stopped;
  return RunState::Idle;
}

Model::Model() = default;

void Model::open(const std::string& threadId) {
  if (openThread != threadId) {
    items.clear();
    requests.clear();
    textBytes_ = 0;
  }
  openThread = threadId;
  threadReady = resync = false;
  earlierHidden = false;
  threadRev++;
}

void Model::close() {
  open("");
  threadRpc = 0;
}

Thread* Model::find(const std::string& id) {
  for (auto& t : threads)
    if (t.id == id) return &t;
  return nullptr;
}

const Project* Model::project(const std::string& id) const {
  for (auto& p : projects)
    if (p.id == id) return &p;
  return nullptr;
}

const char* Model::threadField(const char* p) const {
  if (rpc_ != shellRpc || !rpc_) return nullptr;
  if (auto f = after(p, "values.[].snapshot.threads.[].")) return f;
  if (auto f = after(p, "values.[].thread.")) return f;
  return after(p, "values.[].patch.");
}

const char* Model::projectField(const char* p) const {
  if (rpc_ != shellRpc || !rpc_) return nullptr;
  if (auto f = after(p, "values.[].snapshot.projects.[].")) return f;
  return after(p, "values.[].project.");
}

const char* Model::itemField(const char* p) const {
  if (rpc_ != threadRpc || !rpc_) return nullptr;
  if (auto f = after(p, "values.[].projection.visibleTurnItems.[].item.")) return f;
  if (event_ == "turn-item.updated") return after(p, "values.[].event.payload.");
  return nullptr;
}

size_t Model::want(const char* p) {
  if (!*p) return 0;
  if (is(p, "_tag")) return 16;
  if (is(p, "requestId")) return 16;
  if (is(p, "values.[].kind")) return 32;
  if (after(p, "exit.")) {
    if (is(p, "exit._tag")) return 16;
    size_t n = strlen(p);
    return n > 8 && strcmp(p + n - 8, ".message") == 0 ? 300 : 0;
  }
  if (const char* f = itemField(p)) {
    if (is(f, "text") || is(f, "markdown")) return kBodyCap;
    if (is(f, "input") || is(f, "message") || is(f, "failure.message") || is(f, "summary")) return 400;
    if (is(f, "prompt") || is(f, "reason")) return 1000;
    static const char* const small[] = {
        "id", "type", "status", "title", "toolName", "description", "fileName", "additions",
        "deletions", "exitCode", "pattern", "patterns.[]", "requestId", "requestKind", "streaming",
        "label", "steps.[].text", "steps.[].status", "options.[].decision", "options.[].label",
        "questions.[].id", "questions.[].header", "questions.[].question", "questions.[].multiSelect",
        "questions.[].allowCustomAnswer", "questions.[].required", "questions.[].options.[].label",
        "questions.[].options.[].value"};
    for (auto s : small)
      if (is(f, s)) return 512;
    return 0;
  }
  if (const char* f = threadField(p)) {
    static const char* const fields[] = {
        "id", "title", "projectId", "status", "settledAt", "archivedAt", "deletedAt", "updatedAt",
        "latestUserMessageAt", "latestRunCompletedAt", "runtimeMode", "lineage.relationshipToParent",
        "pendingRuntimeRequest", "pendingRuntimeRequest.kind"};
    for (auto s : fields)
      if (is(f, s)) return 200;
    return 0;
  }
  if (const char* f = projectField(p))
    return is(f, "id") || is(f, "title") || is(f, "archivedAt") ? 120 : 0;
  if (rpc_ && rpc_ == shellRpc)
    return is(p, "values.[].threadId") || is(p, "values.[].projectId") || is(p, "values.[].location") ? 120 : 0;
  if (rpc_ && rpc_ == threadRpc) {
    static const char* const fields[] = {
        "values.[].event.type", "values.[].target", "values.[].id", "values.[].mirrorItemId",
        "values.[].offset", "values.[].done", "values.[].hasMoreHistory"};
    for (auto s : fields)
      if (is(p, s)) return 400;
    if (is(p, "values.[].chunk")) return kBodyCap;
    if (event_ == "runtime-request.updated" &&
        (is(p, "values.[].event.payload.id") || is(p, "values.[].event.payload.status")))
      return 512;
  }
  return 0;
}

bool Model::raw(const char* p) { return is(threadField(p), "modelSelection"); }

void Model::begin(const char* p) {
  if (!*p) {
    tag_.clear();
    exitTag_.clear();
    exitMessage_.clear();
    rpc_ = 0;
    return;
  }
  if (is(p, "values.[]")) {
    kind_.clear();
    event_.clear();
    removedId_.clear();
    location_ = "active";
    delta_ = DeltaDraft();
    item_ = ItemDraft();
    return;
  }
  if (rpc_ && rpc_ == shellRpc) {
    if (is(p, "values.[].snapshot")) {
      // Later snapshots only refresh project metadata and leave `threads` empty.
      if (loadedShell_ != rpc_) {
        threads.clear();
        projects.clear();
      }
      loadedShell_ = rpc_;
      return;
    }
    if (is(p, "values.[].snapshot.threads.[]") || is(p, "values.[].thread") || is(p, "values.[].patch")) {
      thread_ = Thread();
      seenFields_ = 0;
      threadDeleted_ = false;
      return;
    }
    if (is(p, "values.[].snapshot.projects.[]") || is(p, "values.[].project")) project_ = Project();
    return;
  }
  if (rpc_ && rpc_ == threadRpc) {
    if (is(p, "values.[].projection")) {
      items.clear();
      requests.clear();
      textBytes_ = 0;
      earlierHidden = false;
      return;
    }
    if (is(p, "values.[].projection.visibleTurnItems.[]")) {
      item_ = ItemDraft();
      return;
    }
    const char* f = itemField(p);
    if (is(f, "options.[]")) item_.request.decisions.emplace_back();
    else if (is(f, "questions.[]")) item_.request.questions.emplace_back();
    else if (is(f, "questions.[].options.[]") && !item_.request.questions.empty())
      item_.request.questions.back().options.emplace_back();
  }
}

void Model::value(const char* p, JType t, std::string& s, uint32_t units, bool cut) {
  if (is(p, "_tag")) {
    tag_ = s;
  } else if (is(p, "requestId")) {
    rpc_ = strtoul(s.c_str(), nullptr, 10);
  } else if (is(p, "values.[].kind")) {
    kind_ = s;
  } else if (is(p, "exit._tag")) {
    exitTag_ = s;
  } else if (after(p, "exit.")) {
    if (exitMessage_.empty() && t == JType::String) exitMessage_ = s;
  } else if (const char* f = itemField(p)) {
    itemValue(f, t, s, units, cut);
  } else if (const char* f = threadField(p)) {
    threadValue(f, t, s);
  } else if (const char* f = projectField(p)) {
    if (is(f, "id")) project_.id = s;
    else if (is(f, "title")) project_.title = drawable(s);
    else if (is(f, "archivedAt")) project_.archived = t == JType::String;
  } else if (is(p, "values.[].threadId") || is(p, "values.[].projectId")) {
    removedId_ = s;
  } else if (is(p, "values.[].location")) {
    location_ = s;
  } else if (is(p, "values.[].event.type")) {
    event_ = s;
  } else if (is(p, "values.[].target")) {
    delta_.target = s;
  } else if (is(p, "values.[].id")) {
    delta_.id = s;
  } else if (is(p, "values.[].mirrorItemId")) {
    delta_.mirror = s;
  } else if (is(p, "values.[].offset")) {
    delta_.offset = strtoul(s.c_str(), nullptr, 10);
  } else if (is(p, "values.[].chunk")) {
    delta_.chunk = std::move(s);
    delta_.units = units;
  } else if (is(p, "values.[].done")) {
    delta_.done = t == JType::True;
  } else if (is(p, "values.[].hasMoreHistory")) {
    if (t == JType::True) earlierHidden = true;
  } else if (is(p, "values.[].event.payload.id")) {
    item_.requestId = s;
  } else if (is(p, "values.[].event.payload.status")) {
    item_.status = s;
  }
}

void Model::threadValue(const char* f, JType t, std::string& s) {
  bool str = t == JType::String;
  if (is(f, "id")) {
    thread_.id = s;
  } else if (is(f, "title")) {
    thread_.title = drawable(s);
    seenFields_ |= kTitle;
  } else if (is(f, "projectId")) {
    thread_.projectId = s;
    seenFields_ |= kProject;
  } else if (is(f, "status")) {
    thread_.state = parseRunState(s);
    seenFields_ |= kStatus;
  } else if (is(f, "settledAt")) {
    thread_.settled = str;
    seenFields_ |= kSettled;
  } else if (is(f, "archivedAt")) {
    thread_.archived = str;
    seenFields_ |= kArchived;
  } else if (is(f, "deletedAt")) {
    threadDeleted_ = str;
  } else if (is(f, "pendingRuntimeRequest")) {
    seenFields_ |= kRequest;  // null
  } else if (is(f, "pendingRuntimeRequest.kind")) {
    thread_.request = s;
    seenFields_ |= kRequest;
  } else if (is(f, "lineage.relationshipToParent")) {
    thread_.subagent = str && s == "subagent";
    seenFields_ |= kSubagent;
  } else if (is(f, "runtimeMode")) {
    for (int i = 0; i < 4; i++)
      if (s == kRuntimeModes[i]) thread_.runtimeMode = i;
    seenFields_ |= kMode;
  } else if (is(f, "modelSelection")) {
    auto it = std::find(models.begin(), models.end(), s);
    if (it == models.end() && models.size() < kMaxModels) it = models.insert(models.end(), s);
    thread_.model = it == models.end() ? -1 : it - models.begin();
    seenFields_ |= kModel;
  } else if (str && (is(f, "latestUserMessageAt") || is(f, "latestRunCompletedAt") ||
                     (is(f, "updatedAt") && !thread_.activity))) {
    // updatedAt also moves on housekeeping, so it only stands in for threads never used.
    uint32_t at = parseIsoTime(s);
    if (at > thread_.activity) thread_.activity = at;
    seenFields_ |= kActivity;
  }
}

void Model::commitThread() {
  if (thread_.id.empty()) thread_.id = removedId_;  // thread.patched names it outside the patch
  if (thread_.id.empty()) return;
  if (threadDeleted_ || location_ == "archive" || thread_.archived) {
    removeThread(thread_.id);
    return;
  }
  Thread* t = find(thread_.id);
  if (!t) {
    if (kind_ == "thread.patched" || threads.size() >= kMaxThreads) return;
    threads.push_back(std::move(thread_));
    return;
  }
  if (seenFields_ & kTitle) t->title = std::move(thread_.title);
  if (seenFields_ & kProject) t->projectId = std::move(thread_.projectId);
  if (seenFields_ & kStatus) t->state = thread_.state;
  if (seenFields_ & kSettled) t->settled = thread_.settled;
  if (seenFields_ & kRequest) t->request = std::move(thread_.request);
  if (seenFields_ & kModel) t->model = thread_.model;
  if (seenFields_ & kMode) t->runtimeMode = thread_.runtimeMode;
  if (seenFields_ & kSubagent) t->subagent = thread_.subagent;
  if (seenFields_ & kActivity) t->activity = std::max(t->activity, thread_.activity);
}

void Model::removeThread(const std::string& id) {
  threads.erase(std::remove_if(threads.begin(), threads.end(), [&](const Thread& t) { return t.id == id; }),
                threads.end());
}

void Model::removeRequest(const std::string& id) {
  for (auto it = requests.begin(); it != requests.end(); ++it)
    if (it->id == id) {
      requests.erase(it);
      return;
    }
}

void Model::sortThreads() {
  auto rank = [](const Thread& t) {
    if (!t.request.empty() || t.state == RunState::Waiting) return 0;
    if (t.state == RunState::Busy) return 1;
    return t.settled ? 3 : 2;
  };
  std::stable_sort(threads.begin(), threads.end(), [&](const Thread& a, const Thread& b) {
    int ra = rank(a), rb = rank(b);
    return ra != rb ? ra < rb : a.activity > b.activity;
  });
}

void Model::itemValue(const char* f, JType t, std::string& s, uint32_t units, bool cut) {
  ItemDraft& d = item_;
  bool yes = t == JType::True;
  if (t == JType::Null) return;
  if (is(f, "id")) d.id = s;
  else if (is(f, "type")) d.type = s;
  else if (is(f, "status")) d.status = s;
  else if (is(f, "text") || is(f, "markdown")) {
    d.text = std::move(s);
    d.units = units;
    d.cut = cut;
  } else if (is(f, "input") || is(f, "message") || is(f, "failure.message") || is(f, "summary") ||
             is(f, "pattern") || is(f, "fileName") || is(f, "label")) {
    if (t == JType::String && d.extra.empty()) d.extra = s;
  } else if (is(f, "patterns.[]")) {
    d.extra += (d.extra.empty() ? "" : ", ") + s;
  } else if (is(f, "title")) d.title = s;
  else if (is(f, "toolName")) d.tool = s;
  else if (is(f, "description")) d.description = s;
  else if (is(f, "additions")) d.adds = atoi(s.c_str());
  else if (is(f, "deletions")) d.dels = atoi(s.c_str());
  else if (is(f, "exitCode")) d.exitCode = atoi(s.c_str());
  else if (is(f, "streaming")) d.streaming = yes;
  else if (is(f, "requestId")) d.request.id = s;
  else if (is(f, "requestKind")) d.request.kind = s;
  else if (is(f, "prompt")) d.request.prompt = drawable(s) + (cut ? " [cut]" : "");
  else if (is(f, "reason")) d.request.reason = drawable(s);
  else if (is(f, "steps.[].text")) d.text += (d.text.empty() ? "" : "\n") + s;
  else if (is(f, "steps.[].status")) d.text += s == "completed" ? " [ok]" : s == "running" ? " [..]" : "";
  else if (is(f, "options.[].decision") && !d.request.decisions.empty()) d.request.decisions.back().value = s;
  else if (is(f, "options.[].label") && !d.request.decisions.empty()) d.request.decisions.back().label = drawable(s);
  else if (!d.request.questions.empty()) {
    Question& q = d.request.questions.back();
    if (is(f, "questions.[].id")) q.id = s;
    else if (is(f, "questions.[].question")) q.text = drawable(s);
    else if (is(f, "questions.[].multiSelect")) q.multi = yes;
    else if (is(f, "questions.[].allowCustomAnswer")) q.custom = yes;
    else if (is(f, "questions.[].required")) q.required = yes;
    else if (!q.options.empty()) {
      Choice& c = q.options.back();
      if (is(f, "questions.[].options.[].label")) {
        c.label = drawable(s);
        if (c.value.empty()) c.value = s;
      } else if (is(f, "questions.[].options.[].value")) {
        c.value = s;
      }
    }
  }
}

void Model::commitItem() {
  ItemDraft d;
  std::swap(d, item_);
  if (d.id.empty() || d.type.empty()) return;
  RunState state = parseRunState(d.status);

  if (d.type == "approval_request" || d.type == "user_input_request") {
    // A cancelled or answered request must stop asking.
    bool pending = d.status == "waiting" || d.status == "pending" || d.status == "running";
    removeRequest(d.request.id);
    if (pending && !d.request.id.empty()) {
      d.request.question = d.type == "user_input_request";
      requests.push_back(std::move(d.request));
      return;
    }
    if (d.type == "user_input_request" || pending) return;
  }

  Item it;
  it.key = hashId(d.id);
  it.state = state;
  it.units = d.units;
  it.cut = d.cut;
  const std::string& what = d.extra;
  if (d.type == "user_message") {
    it.kind = ItemKind::User;
    it.text = drawable(d.text);
  } else if (d.type == "assistant_message") {
    it.kind = ItemKind::Assistant;
    it.text = drawable(d.text);
  } else if (d.type == "proposed_plan" || d.type == "todo_list") {
    it.kind = ItemKind::Plan;
    it.text = drawable(d.text);
  } else if (d.type == "reasoning") {
    it.kind = ItemKind::Thinking;
    it.units = 0;
  } else if (d.type == "command_execution") {
    it.kind = ItemKind::Tool;
    it.text = "$ " + oneLine(d.description.empty() ? what : d.description, 150);
    if (d.exitCode) it.text += " (exit " + std::to_string(d.exitCode) + ")";
  } else if (d.type == "file_change") {
    it.kind = ItemKind::Tool;
    it.text = "edit " + oneLine(what, 120);
    if (d.adds >= 0) it.text += " +" + std::to_string(d.adds);
    if (d.dels >= 0) it.text += " -" + std::to_string(d.dels);
  } else if (d.type == "file_search" || d.type == "web_search") {
    it.kind = ItemKind::Tool;
    it.text = (d.type == "web_search" ? "web " : "search ") + oneLine(what, 120);
  } else if (d.type == "dynamic_tool") {
    it.kind = ItemKind::Tool;
    it.text = oneLine(d.title.empty() || d.title == d.tool ? d.tool : d.tool + ": " + d.title, 150);
  } else if (d.type == "subagent") {
    it.kind = ItemKind::Tool;
    it.text = "agent: " + oneLine(d.title.empty() ? d.request.prompt : d.title, 120);
  } else if (d.type == "error") {
    it.kind = ItemKind::Error;
    it.text = drawable(what);
  } else if (d.type == "approval_request") {
    it.kind = ItemKind::Notice;
    it.text = oneLine((state == RunState::Done ? "answered: " : "not answered: ") + d.request.prompt, 150);
  } else if (d.type == "compaction") {
    it.kind = ItemKind::Notice;
    it.text = "context compacted";
  } else if (d.type == "secret_request" || d.type == "link_request") {
    it.kind = ItemKind::Notice;
    it.text = oneLine("Asks for " + what + ". Answer it in the T3 Code app.", 200);
  } else if (!what.empty() && (d.type == "notification" || d.type == "system_notice" ||
                               d.type == "run_interrupt_result")) {
    it.kind = ItemKind::Notice;
    it.text = oneLine(what, 300);
  }

  textBytes_ += it.text.size();
  for (auto old = items.rbegin(); old != items.rend(); ++old) {
    if (old->key != it.key) continue;
    textBytes_ -= old->text.size();
    *old = std::move(it);
    trim();
    return;
  }
  if (it.kind == ItemKind::Hidden) {
    textBytes_ -= it.text.size();
    return;
  }
  items.push_back(std::move(it));
  trim();
}

void Model::commitDelta() {
  // Message deltas repeat the text of the turn item they mirror.
  const std::string& id = delta_.target == "message" ? delta_.mirror : delta_.id;
  if (id.empty() || delta_.target == "plan") return;
  uint64_t key = hashId(id);
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    if (it->key != key) continue;
    if (it->kind != ItemKind::Assistant && it->kind != ItemKind::User) return;
    if (it->units != delta_.offset) {
      if (it->units > delta_.offset) return;  // already applied
      resync = true;
      return;
    }
    it->units += delta_.units;
    std::string text = drawable(delta_.chunk);
    if (it->text.size() + text.size() > kBodyCap) {
      it->cut = true;
    } else {
      it->text += text;
      textBytes_ += text.size();
      it->rows = -1;
    }
    if (delta_.done) it->state = RunState::Done;
    trim();
    return;
  }
}

void Model::trim() {
  while (items.size() > 1 && (textBytes_ > textBudget || items.size() > kMaxItems)) {
    textBytes_ -= items.front().text.size();
    items.pop_front();
    earlierHidden = true;
  }
}

void Model::end(const char* p) {
  if (!*p) {
    if (tag_ == "Chunk") {
      acks.push_back(rpc_);
    } else if (tag_ == "Exit") {
      results.push_back({rpc_, exitTag_ == "Success", drawable(exitMessage_)});
    }
    tag_.clear();
    return;
  }
  if (rpc_ && rpc_ == shellRpc) {
    if (is(p, "values.[].snapshot.threads.[]")) {
      commitThread();
    } else if (is(p, "values.[].snapshot.projects.[]") || is(p, "values.[].project")) {
      auto it = std::find_if(projects.begin(), projects.end(), [&](const Project& q) { return q.id == project_.id; });
      if (it != projects.end()) *it = project_;
      else if (!project_.id.empty()) projects.push_back(project_);
    } else if (is(p, "values.[]")) {
      if (kind_ == "thread.updated" || kind_ == "thread.patched") commitThread();
      else if (kind_ == "thread.removed" && location_ == "active") removeThread(removedId_);
      else if (kind_ == "project.removed")
        projects.erase(std::remove_if(projects.begin(), projects.end(),
                                      [&](const Project& q) { return q.id == removedId_; }),
                       projects.end());
      else if (kind_ == "snapshot") shellReady = true;
      sortThreads();
      shellRev++;
    }
    return;
  }
  if (rpc_ && rpc_ == threadRpc) {
    if (is(p, "values.[].projection.visibleTurnItems.[]")) {
      commitItem();
    } else if (is(p, "values.[]")) {
      if (kind_ == "snapshot") {
        threadReady = true;
        resync = false;
      } else if (kind_ == "text-delta") {
        commitDelta();
      } else if (event_ == "turn-item.updated") {
        commitItem();
      } else if (event_ == "runtime-request.updated" && item_.status != "pending") {
        removeRequest(item_.requestId);
      }
      threadRev++;
    }
  }
}
