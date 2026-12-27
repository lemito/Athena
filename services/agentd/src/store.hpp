#pragma once
#include <sqlite3.h>
#include <string>
#include <userver/formats/json/value.hpp>
#include <vector>

namespace agentd {
using Json = userver::formats::json::Value;
struct Session {
  std::string id, title, device, state;
  bool created{}, terminal{};
};
struct Event {
  std::string id, kind, payload;
  long long sequence{};
};
class Store {
 public:
  explicit Store(const std::string& directory);
  ~Store();
  Store(const Store&) = delete;
  Store& operator=(const Store&) = delete;
  std::string Get(const std::string& key);
  void Set(const std::string& key, const std::string& value);
  void Credentials(const Json& response, const std::string& server = {},
                   const std::string& ca_file = {});
  void Device(const std::string& id, const std::string& token);
  std::string Create(const std::string& title,
                     const std::string& archive_task = {});
  void Queue(const std::string& session, const std::string& kind,
             const Json& payload, bool terminal = false);
  void Finish(const std::string& session, const std::string& state);
  void Created(const std::string& session);
  std::vector<Session> Sessions();
  std::vector<Event> Pending(const std::string& session);
  void Ack(const std::string& session, long long sequence);
  long long PendingCount();

 private:
  void Exec(const char* sql);
  sqlite3* db_{};
  int lock_{-1};
};
std::string NewId();
}  // namespace agentd
