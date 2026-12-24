// Builds the RPC requests this client sends. See "Protocol" in README.md.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

std::string jsonQuote(const std::string& s);
std::string rpcRequest(uint32_t id, const char* tag, const std::string& payload);

namespace payload {
std::string subscribeShell();
std::string subscribeThread(const std::string& threadId);
std::string sendMessage(const std::string& threadId, const std::string& text,
                        const std::string& commandId, const std::string& messageId);
std::string launchThread(const std::string& projectId, const std::string& threadId,
                         const std::string& text, const std::string& modelSelection,
                         const char* runtimeMode, const std::string& commandId,
                         const std::string& messageId);
std::string stopThread(const std::string& threadId, const std::string& commandId);
std::string settleThread(const std::string& threadId, const std::string& commandId);
std::string decide(const std::string& threadId, const std::string& requestId,
                   const std::string& decision, const std::string& commandId);
// `answers` is a JSON object keyed by question id.
std::string answer(const std::string& threadId, const std::string& requestId,
                   const std::string& answers, const std::string& commandId);
}  // namespace payload
