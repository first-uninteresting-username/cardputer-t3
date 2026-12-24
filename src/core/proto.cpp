#include "proto.h"

#include <cstdio>

#include "text.h"

std::string jsonQuote(const std::string& s) {
  std::string o = "\"";
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') {
      o += '\\';
      o += (char)c;
    } else if (c == '\n') {
      o += "\\n";
    } else if (c < 0x20) {
      char b[8];
      snprintf(b, sizeof b, "\\u%04x", c);
      o += b;
    } else {
      o += (char)c;
    }
  }
  return o + "\"";
}

std::string rpcRequest(uint32_t id, const char* tag, const std::string& payload) {
  return "{\"_tag\":\"Request\",\"id\":\"" + std::to_string(id) + "\",\"tag\":\"" + tag +
         "\",\"payload\":" + payload + ",\"headers\":[]}";
}

namespace payload {
static std::string command(const char* type, const std::string& threadId, const std::string& commandId) {
  return std::string("{\"type\":\"") + type + "\",\"commandId\":" + jsonQuote(commandId) +
         ",\"threadId\":" + jsonQuote(threadId);
}

std::string subscribeShell() {
  return "{\"omitIdleSubagents\":true,\"omitOlderSettled\":true}";
}

std::string subscribeThread(const std::string& threadId) {
  return "{\"threadId\":" + jsonQuote(threadId) +
         ",\"acceptBoundedSnapshot\":true,\"acceptDeferredWork\":true,\"acceptDeferredTurns\":true"
         ",\"acceptCompactTurnItems\":true,\"acceptTextDeltas\":true,\"acceptCompactItemBodies\":true"
         ",\"acceptPrunedOffWindowMessages\":true}";
}

std::string sendMessage(const std::string& threadId, const std::string& text,
                        const std::string& commandId, const std::string& messageId) {
  return command("message.dispatch", threadId, commandId) +
         ",\"createdBy\":\"user\",\"creationSource\":\"mobile\",\"messageId\":" + jsonQuote(messageId) +
         ",\"text\":" + jsonQuote(text) +
         ",\"attachments\":[],\"deliveryIntent\":\"auto\",\"dispatchMode\":{\"type\":\"start_immediately\"}}";
}

std::string launchThread(const std::string& projectId, const std::string& threadId,
                         const std::string& text, const std::string& modelSelection,
                         const char* runtimeMode, const std::string& commandId,
                         const std::string& messageId) {
  return "{\"commandId\":" + jsonQuote(commandId) + ",\"creationSource\":\"mobile\",\"threadId\":" +
         jsonQuote(threadId) + ",\"projectId\":" + jsonQuote(projectId) + ",\"title\":" +
         jsonQuote(oneLine(text, 60)) + ",\"generateTitle\":true,\"modelSelection\":" + modelSelection +
         ",\"runtimeMode\":\"" + runtimeMode +
         "\",\"interactionMode\":\"default\",\"workspaceStrategy\":{\"type\":\"root\"}"
         ",\"initialMessage\":{\"messageId\":" +
         jsonQuote(messageId) + ",\"text\":" + jsonQuote(text) + ",\"attachments\":[]}}";
}

std::string stopThread(const std::string& threadId, const std::string& commandId) {
  return command("thread.stop", threadId, commandId) + "}";
}

std::string settleThread(const std::string& threadId, const std::string& commandId) {
  return command("thread.settle", threadId, commandId) + "}";
}

std::string decide(const std::string& threadId, const std::string& requestId,
                   const std::string& decision, const std::string& commandId) {
  return command("runtime-request.respond", threadId, commandId) + ",\"requestId\":" +
         jsonQuote(requestId) + ",\"decision\":" + jsonQuote(decision) + "}";
}

std::string answer(const std::string& threadId, const std::string& requestId,
                   const std::string& answers, const std::string& commandId) {
  return command("runtime-request.respond", threadId, commandId) + ",\"requestId\":" +
         jsonQuote(requestId) + ",\"answers\":" + answers + "}";
}
}  // namespace payload
