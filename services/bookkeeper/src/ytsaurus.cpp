#include "ytsaurus.hpp"

#include <chrono>
#include <userver/clients/http/request.hpp>
#include <userver/clients/http/response.hpp>
#include <userver/engine/task/cancel.hpp>
#include <userver/formats/json/serialize.hpp>
#include <userver/formats/json/value_builder.hpp>
#include <userver/formats/parse/common_containers.hpp>
#include <userver/http/predefined_header.hpp>

namespace bookkeeper {
namespace {
using Builder = userver::formats::json::ValueBuilder;
using Type = userver::formats::json::Type;
std::string Encode(const Json& value) {
  return userver::formats::json::ToString(value);
}
Json Parse(std::string_view text) {
  return userver::formats::json::FromString(text);
}
Json Format() {
  return Parse(R"({"$value":"json","$attributes":{"encode_utf8":false}})");
}
bool IsConflict(const Json& error) {
  if (error["code"].As<int>(0) == 1700) {
    return true;
  }
  for (const auto& child : error["inner_errors"].As<std::vector<Json>>({})) {
    if (IsConflict(child)) {
      return true;
    }
  }
  return false;
}
Builder Key(std::string_view owner, std::string_view id) {
  Builder key(Type::kObject);
  key["owner_id"] = std::string(owner);
  key["note_id"] = std::string(id);
  return key;
}
}  // namespace

Ytsaurus::Ytsaurus(userver::clients::http::Client& http, std::string proxy,
                   std::string token, std::string table)
    : http_(http),
      proxy_(std::move(proxy)),
      token_(std::move(token)),
      table_(std::move(table)) {
  if (proxy_.empty() || token_.empty() ||
      table_.find(']') != std::string::npos ||
      !table_.starts_with("//home/athena/")) {
    throw std::invalid_argument("invalid notes storage configuration");
  }
}

Json Ytsaurus::Call(std::string_view command, Json params, const Json* rows,
                    bool write) const {
  Builder parameters(params);
  parameters["output_format"] = Format();
  auto request = http_.CreateRequest();
  request.url(proxy_ + "/api/v4/" + std::string(command))
      .timeout(std::chrono::milliseconds{2000})
      .retry(1)
      .follow_redirects(false)
      .headers({{"Authorization", "OAuth " + token_},
                {"X-YT-Header-Format", "json"}})
      .SetUrlTemplate("/api/v4/{command}");
  if (rows) {
    parameters["input_format"] = Format();
    std::string data;
    for (const auto& row : *rows) {
      data += Encode(row) + '\n';
    }
    request.put().data(std::move(data));
    request.headers({{"X-YT-Parameters", Encode(parameters.ExtractValue())}});
  } else if (write) {
    request.post().data(Encode(parameters.ExtractValue()));
    request.headers({{"Content-Type", "application/json"}});
  } else {
    request.get();
    request.headers({{"X-YT-Parameters", Encode(parameters.ExtractValue())}});
  }
  const auto response = request.perform();
  const auto& body = response->body();
  if (body.size() > 8 * 1024 * 1024) {
    throw StorageError();
  }
  if (response->status_code() != 200) {
    try {
      throw StorageError(IsConflict(Parse(body)));
    } catch (const userver::formats::json::Exception&) {
      throw StorageError();
    }
  }
  constexpr userver::http::headers::PredefinedHeader kError{"X-YT-Error"};
  const auto error = response->headers().find(kError);
  if (error != response->headers().end()) {
    const auto parsed = Parse(error->second);
    if (parsed["code"].As<int>(0)) {
      throw StorageError(IsConflict(parsed));
    }
  }
  if (command == "lookup_rows" || command == "select_rows") {
    Builder result(Type::kArray);
    std::size_t start = 0;
    while (start < body.size()) {
      const auto end = body.find('\n', start);
      const auto line =
          body.substr(start, end == std::string::npos ? end : end - start);
      if (!line.empty()) {
        result.PushBack(Parse(line));
      }
      if (end == std::string::npos) {
        break;
      }
      start = end + 1;
    }
    return result.ExtractValue();
  }
  if (body.empty()) {
    return Builder(Type::kObject).ExtractValue();
  }
  auto result = Parse(body);
  return result.HasMember("value") ? result["value"] : result;
}
Json Ytsaurus::Lookup(std::string_view owner, std::string_view id,
                      std::string_view tx) const {
  Builder params(Type::kObject);
  params["path"] = table_;
  if (!tx.empty()) {
    params["transaction_id"] = std::string(tx);
  }
  Builder rows(Type::kArray);
  rows.PushBack(Key(owner, id));
  const auto input = rows.ExtractValue();
  return Call("lookup_rows", params.ExtractValue(), &input);
}
Json Ytsaurus::Page(std::string_view owner, std::string_view after,
                    int limit) const {
  Builder params(Type::kObject);
  // JSON string escaping is also valid for YT query string literals.
  params["query"] =
      "* from [" + table_ + "] where owner_id = " +
      Encode(Builder(std::string(owner)).ExtractValue()) + " and note_id > " +
      Encode(Builder(std::string(after)).ExtractValue()) +
      " order by owner_id, note_id limit " + std::to_string(limit);
  return Call("select_rows", params.ExtractValue());
}
void Ytsaurus::Put(Json row, std::string_view tx) const {
  Builder params(Type::kObject);
  params["path"] = table_;
  if (!tx.empty()) {
    params["transaction_id"] = std::string(tx);
  }
  Builder rows(Type::kArray);
  rows.PushBack(row);
  const auto input = rows.ExtractValue();
  Call("insert_rows", params.ExtractValue(), &input);
}
void Ytsaurus::Delete(std::string_view owner, std::string_view id,
                      std::string_view tx) const {
  Builder params(Type::kObject);
  params["path"] = table_;
  params["transaction_id"] = std::string(tx);
  Builder rows(Type::kArray);
  rows.PushBack(Key(owner, id));
  const auto input = rows.ExtractValue();
  Call("delete_rows", params.ExtractValue(), &input);
}
std::string Ytsaurus::Begin() const {
  return Call(
             "start_transaction",
             Parse(
                 R"({"type":"tablet","atomicity":"full","durability":"sync","timeout":10000})"),
             nullptr, true)["transaction_id"]
      .As<std::string>();
}
void Ytsaurus::Commit(std::string_view tx) const {
  Builder params(Type::kObject);
  params["transaction_id"] = std::string(tx);
  Call("commit_transaction", params.ExtractValue(), nullptr, true);
}
void Ytsaurus::Abort(std::string_view tx) const {
  Builder params(Type::kObject);
  params["transaction_id"] = std::string(tx);
  Call("abort_transaction", params.ExtractValue(), nullptr, true);
}
void Ytsaurus::Ready() const {
  Builder params(Type::kObject);
  params["path"] = table_ + "/@tablet_state";
  if (Call("get", params.ExtractValue()).As<std::string>() != "mounted") {
    throw StorageError();
  }
  Page("", "", 1);
}
Transaction::~Transaction() {
  if (!committed_) {
    const userver::engine::TaskCancellationBlocker blocker;
    try {
      client_.Abort(id_);
    } catch (const std::exception&) { /* Server timeout also releases locks. */
    }
  }
}
void Transaction::Commit() {
  client_.Commit(id_);
  committed_ = true;
}
}  // namespace bookkeeper
