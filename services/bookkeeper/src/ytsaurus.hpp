#pragma once

#include <stdexcept>
#include <string>
#include <string_view>
#include <userver/clients/http/client.hpp>
#include <userver/formats/json/value.hpp>

namespace bookkeeper {
using Json = userver::formats::json::Value;

class StorageError : public std::runtime_error {
 public:
  explicit StorageError(bool conflict = false)
      : std::runtime_error("notes storage unavailable"), conflict(conflict) {}
  const bool conflict;
};

// Tablet transactions are sticky to one physical HTTP proxy. Do not point this
// client at a load balancer or enable automatic retries of writes/commits.
class Ytsaurus final {
 public:
  Ytsaurus(userver::clients::http::Client& http, std::string proxy,
           std::string token, std::string table);
  Json Call(std::string_view command, Json params, const Json* rows = nullptr,
            bool write = false) const;
  Json Lookup(std::string_view owner, std::string_view id,
              std::string_view tx = {}) const;
  Json Page(std::string_view owner, std::string_view after, int limit) const;
  void Put(Json row, std::string_view tx = {}) const;
  void Delete(std::string_view owner, std::string_view id,
              std::string_view tx) const;
  std::string Begin() const;
  void Commit(std::string_view tx) const;
  void Abort(std::string_view tx) const;
  void Ready() const;

 private:
  userver::clients::http::Client& http_;
  std::string proxy_, token_, table_;
};

class Transaction final {
 public:
  explicit Transaction(const Ytsaurus& client)
      : client_(client), id_(client.Begin()) {}
  ~Transaction();
  Transaction(const Transaction&) = delete;
  Transaction& operator=(const Transaction&) = delete;
  const std::string& Id() const {
    return id_;
  }
  void Commit();

 private:
  const Ytsaurus& client_;
  std::string id_;
  bool committed_{false};
};
}  // namespace bookkeeper
