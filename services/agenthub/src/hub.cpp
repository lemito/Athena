#include "hub.hpp"
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <library/cpp/auth/bearer_token.hpp>
#include <userver/clients/http/component.hpp>
#include <userver/components/component_config.hpp>
#include <userver/components/component_context.hpp>
#include <userver/crypto/random.hpp>
#include <userver/formats/json.hpp>
#include <userver/http/common_headers.hpp>
#include <userver/server/http/http_response.hpp>
#include <userver/utils/encoding/hex.hpp>
#include <userver/utils/text.hpp>
#include <userver/yaml_config/merge_schemas.hpp>
#include <userver/ydb/component.hpp>

namespace agenthub {
namespace {
using Json = userver::formats::json::Value;
using Builder = userver::formats::json::ValueBuilder;
using Utf8 = userver::ydb::Utf8;
using Tx = userver::ydb::TxActor;
using Query = userver::ydb::Query;
using Action = userver::ydb::TxAction;
using Method = userver::server::http::HttpMethod;
constexpr int64_t kMaxSequence = 9'000'000'000'000'000;
struct Error : std::exception {
  Error(int status, const char* code) : status(status), code(code) {}
  int status;
  const char* code;
};
void Require(bool condition, int status = 400,
             const char* code = "invalid_request") {
  if (!condition) {
    throw Error(status, code);
  }
}
void Id(std::string_view value) {
  Require(value.size() == 32 &&
          std::all_of(value.begin(), value.end(), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
          }));
}
std::string Text(const Json& value, std::size_t max) {
  auto text = value.As<std::string>();
  Require(!text.empty() && text.size() <= max &&
          userver::utils::text::IsUtf8(text));
  return text;
}
void Fields(const Json& value, std::initializer_list<std::string_view> fields) {
  Require(value.IsObject());
  for (auto it = value.begin(); it != value.end(); ++it) {
    Require(std::find(fields.begin(), fields.end(), it.GetName()) !=
            fields.end());
  }
}
std::string Hash(std::string_view value) {
  std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
  unsigned int size = 0;
  if (EVP_Digest(value.data(), value.size(), digest.data(), &size, EVP_sha256(),
                 nullptr) != 1) {
    throw std::runtime_error("device token hashing failed");
  }
  return userver::utils::encoding::ToHex(digest.data(), size);
}
std::string Get(userver::ydb::Row& row, const char* field) {
  return std::string(
      row.Get<std::optional<Utf8>>(field).value().GetUnderlying());
}
int64_t Now() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}
int64_t After(std::string_view text) {
  if (text.empty()) {
    return 0;
  }
  int64_t value = 0;
  auto [end, ec] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  Require(ec == std::errc{} && end == text.data() + text.size() && value >= 0 &&
          value <= kMaxSequence);
  return value;
}
void Device(Tx& tx, const std::string& workspace, const std::string& id,
            const std::string& token_hash) {
  auto result =
      tx.Execute(Query("DECLARE $w AS Utf8; DECLARE $id AS Utf8; "
                       "SELECT token_hash, revoked FROM `agenthub_devices` "
                       "WHERE workspace_id=$w AND id=$id"),
                 "$w", Utf8{workspace}, "$id", Utf8{id});
  auto cursor = result.GetCursor(0);
  Require(!cursor.empty(), 404, "device_not_found");
  auto row = cursor.GetFirstRow();
  Require(!row.Get<std::optional<bool>>("revoked").value_or(true), 403,
          "device_revoked");
  const auto stored = Get(row, "token_hash");
  Require(
      stored.size() == token_hash.size() &&
          CRYPTO_memcmp(stored.data(), token_hash.data(), stored.size()) == 0,
      403, "invalid_device_token");
}
}  // namespace

Hub::Hub(const userver::components::ComponentConfig& config,
         const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      verifier_({config["issuer"].As<std::string>(),
                 config["audience"].As<std::string>(),
                 config["public-key"].As<std::string>()}),
      http_(context.FindComponent<userver::components::HttpClient>()
                .GetHttpClient()),
      auth_url_(config["auth-url"].As<std::string>()),
      table_(context.FindComponent<userver::ydb::YdbComponent>().GetTableClient(
          "sampledb")) {}
userver::yaml_config::Schema Hub::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<userver::components::ComponentBase>(
      R"(
type: object
description: Personal AgentHub registry and session event storage
additionalProperties: false
properties:
    issuer:
        type: string
        description: JWT issuer
    audience:
        type: string
        description: JWT audience
    public-key:
        type: string
        description: JWT verification key
    auth-url:
        type: string
        description: Workspace authority URL
)");
}

Json Hub::Handle(const userver::server::http::HttpRequest& request,
                 int& status) const {
  const auto bearer =
      ::auth::ParseBearerToken(request.GetHeader("Authorization"));
  Require(bearer.ok(), 401, "unauthorized");
  const auto verified = verifier_.Verify(bearer.token());
  Require(verified.ok(), 401, "unauthorized");
  // No membership cache. Auth owns workspace tables and decides access on every
  // request.
  auto access =
      http_.CreateRequest()
          .get(auth_url_ + "/auth/workspace")
          .headers({{"Authorization", request.GetHeader("Authorization")}})
          .timeout(std::chrono::milliseconds{1500})
          .retry(1)
          .follow_redirects(false)
          .perform();
  if (access->status_code() == 401 || access->status_code() == 403) {
    throw Error(access->status_code(), "workspace_access_denied");
  }
  Require(access->status_code() == 200, 503, "workspace_unavailable");
  std::string workspace;
  try {
    const auto info = userver::formats::json::FromString(access->body());
    Require(info["owner_id"].As<std::string>() == verified.context().user_id &&
                info["role"].As<std::string>() == "Owner" &&
                info["kind"].As<std::string>() == "personal",
            403, "workspace_access_denied");
    workspace = info["id"].As<std::string>();
  } catch (const userver::formats::json::Exception&) {
    throw Error(503, "workspace_unavailable");
  }
  const auto device = request.GetPathArg("device");
  const auto session = request.GetPathArg("session");
  const auto path = request.GetRequestPath();
  const bool devices = path == "/api/v1/devices";
  const bool sessions = path == "/api/v1/sessions";
  const bool events = path.ends_with("/events");
  const auto method = request.GetMethod();
  Builder output(userver::formats::json::Type::kObject);
  status = 200;
  if (method == Method::kGet && (devices || sessions)) {
    auto after = request.GetArg("after");
    if (!after.empty()) {
      Id(after);
    }
    const auto query =
        devices ? "DECLARE $w AS Utf8; DECLARE $after AS Utf8; SELECT id, "
                  "name, platform, agent_version, revoked, created_at FROM "
                  "`agenthub_devices` WHERE workspace_id=$w AND id > $after "
                  "ORDER BY id LIMIT 50"
                : "DECLARE $w AS Utf8; DECLARE $after AS Utf8; SELECT id, "
                  "device_id, title, provider, last_sequence, created_at FROM "
                  "`agenthub_sessions` WHERE workspace_id=$w AND id > $after "
                  "ORDER BY id LIMIT 50";
    auto result = table_->ExecuteDataQuery(Query(query), "$w", Utf8{workspace},
                                           "$after", Utf8{after});
    auto cursor = result.GetCursor(0);
    Builder items(userver::formats::json::Type::kArray);
    std::string last;
    for (auto row : cursor) {
      Builder item;
      last = Get(row, "id");
      item["id"] = last;
      item["workspace_id"] = workspace;
      item["created_at"] =
          row.Get<std::optional<int64_t>>("created_at").value();
      if (devices) {
        item["name"] = Get(row, "name");
        item["platform"] = Get(row, "platform");
        item["agent_version"] = Get(row, "agent_version");
        item["revoked"] = row.Get<std::optional<bool>>("revoked").value();
      } else {
        item["device_id"] = Get(row, "device_id");
        item["title"] = Get(row, "title");
        item["provider"] = Get(row, "provider");
        item["last_sequence"] =
            row.Get<std::optional<int64_t>>("last_sequence").value();
      }
      items.PushBack(item.ExtractValue());
    }
    output["next_after"] = items.GetSize() == 50 ? last : "";
    output["items"] = items.ExtractValue();
    return output.ExtractValue();
  }
  Json body;
  if (method == Method::kPost) {
    Require(request.RequestBody().size() <= 32768, 413, "event_too_large");
    body = userver::formats::json::FromString(request.RequestBody());
  }
  if (devices && method == Method::kPost) {
    Fields(body, {"id", "name", "platform", "agent_version"});
    const auto id = Text(body["id"], 32);
    Id(id);
    const auto name = Text(body["name"], 200);
    const auto platform = Text(body["platform"], 100);
    const auto version = Text(body["agent_version"], 100);
    const auto token = userver::utils::encoding::ToHex(
        userver::crypto::GenerateRandomBlock(32));
    table_->RetryTx("agenthub_register_device", {.retries = 3}, [&](Tx& tx) {
      output = Builder(userver::formats::json::Type::kObject);
      status = 200;
      auto result = tx.Execute(
          Query("DECLARE $w AS Utf8; DECLARE $id AS Utf8; SELECT name, "
                "platform, agent_version, revoked FROM `agenthub_devices` "
                "WHERE workspace_id=$w AND id=$id"),
          "$w", Utf8{workspace}, "$id", Utf8{id});
      auto cursor = result.GetCursor(0);
      if (cursor.empty()) {
        tx.Execute(Query("DECLARE $w AS Utf8; DECLARE $id AS Utf8; DECLARE "
                         "$name AS Utf8; DECLARE $platform AS Utf8; DECLARE "
                         "$version AS Utf8; DECLARE $hash AS Utf8; DECLARE "
                         "$now AS Int64; INSERT INTO `agenthub_devices` "
                         "(workspace_id,id,name,platform,agent_version,token_"
                         "hash,revoked,created_at) VALUES "
                         "($w,$id,$name,$platform,$version,$hash,false,$now)"),
                   "$w", Utf8{workspace}, "$id", Utf8{id}, "$name", Utf8{name},
                   "$platform", Utf8{platform}, "$version", Utf8{version},
                   "$hash", Utf8{Hash(token)}, "$now", Now());
        output["device_token"] = token;
        status = 201;
      } else {
        auto row = cursor.GetFirstRow();
        Require(!row.Get<std::optional<bool>>("revoked").value(), 409,
                "device_revoked");
        Require(Get(row, "name") == name && Get(row, "platform") == platform &&
                    Get(row, "agent_version") == version,
                409, "idempotency_conflict");
      }
      output["id"] = id;
      output["workspace_id"] = workspace;
      return Action::kCommit;
    });
    return output.ExtractValue();
  }
  if (!device.empty() && method == Method::kDelete) {
    Id(device);
    table_->RetryTx("agenthub_revoke_device", {.retries = 3}, [&](Tx& tx) {
      auto result = tx.Execute(
          Query("DECLARE $w AS Utf8; DECLARE $id AS Utf8; SELECT id FROM "
                "`agenthub_devices` WHERE workspace_id=$w AND id=$id"),
          "$w", Utf8{workspace}, "$id", Utf8{device});
      Require(!result.GetCursor(0).empty(), 404, "device_not_found");
      tx.Execute(Query("DECLARE $w AS Utf8; DECLARE $id AS Utf8; UPDATE "
                       "`agenthub_devices` SET revoked=true WHERE "
                       "workspace_id=$w AND id=$id"),
                 "$w", Utf8{workspace}, "$id", Utf8{device});
      return Action::kCommit;
    });
    status = 204;
    return output.ExtractValue();
  }
  if (sessions && method == Method::kPost) {
    Fields(body, {"id", "device_id", "title", "provider"});
    const auto id = Text(body["id"], 32);
    Id(id);
    const auto device_id = Text(body["device_id"], 32);
    Id(device_id);
    const auto title = Text(body["title"], 200);
    const auto provider = Text(body["provider"], 40);
    Require(provider == "codex" || provider == "claude-code");
    const auto token = request.GetHeader("X-Device-Token");
    Require(token.size() == 64, 403, "invalid_device_token");
    table_->RetryTx("agenthub_create_session", {.retries = 3}, [&](Tx& tx) {
      status = 200;
      Device(tx, workspace, device_id, Hash(token));
      auto result =
          tx.Execute(Query("DECLARE $w AS Utf8; DECLARE $id AS Utf8; SELECT "
                           "device_id,title,provider FROM `agenthub_sessions` "
                           "WHERE workspace_id=$w AND id=$id"),
                     "$w", Utf8{workspace}, "$id", Utf8{id});
      auto cursor = result.GetCursor(0);
      if (cursor.empty()) {
        tx.Execute(
            Query(
                "DECLARE $w AS Utf8; DECLARE $id AS Utf8; DECLARE $device AS "
                "Utf8; DECLARE $title AS Utf8; DECLARE $provider AS Utf8; "
                "DECLARE $now AS Int64; INSERT INTO `agenthub_sessions` "
                "(workspace_id,id,device_id,title,provider,last_sequence,"
                "created_at) VALUES ($w,$id,$device,$title,$provider,0,$now)"),
            "$w", Utf8{workspace}, "$id", Utf8{id}, "$device", Utf8{device_id},
            "$title", Utf8{title}, "$provider", Utf8{provider}, "$now", Now());
        status = 201;
      } else {
        auto row = cursor.GetFirstRow();
        Require(Get(row, "device_id") == device_id &&
                    Get(row, "title") == title &&
                    Get(row, "provider") == provider,
                409, "idempotency_conflict");
      }
      return Action::kCommit;
    });
    output["id"] = id;
    output["workspace_id"] = workspace;
    return output.ExtractValue();
  }
  if (!session.empty() && events) {
    Id(session);
    if (method == Method::kGet) {
      const auto after = After(request.GetArg("after"));
      table_->RetryTx("agenthub_read_events", {.retries = 3}, [&](Tx& tx) {
        auto parent = tx.Execute(
            Query("DECLARE $w AS Utf8; DECLARE $s AS Utf8; SELECT id FROM "
                  "`agenthub_sessions` WHERE workspace_id=$w AND id=$s"),
            "$w", Utf8{workspace}, "$s", Utf8{session});
        Require(!parent.GetCursor(0).empty(), 404, "session_not_found");
        auto result = tx.Execute(
            Query("DECLARE $w AS Utf8; DECLARE $s AS Utf8; DECLARE $after AS "
                  "Int64; SELECT sequence,event_id,kind,payload FROM "
                  "`agenthub_events` WHERE workspace_id=$w AND session_id=$s "
                  "AND sequence>$after ORDER BY sequence LIMIT 50"),
            "$w", Utf8{workspace}, "$s", Utf8{session}, "$after", after);
        Builder items(userver::formats::json::Type::kArray);
        int64_t last = after;
        for (auto row : result.GetCursor(0)) {
          Builder event;
          last = row.Get<std::optional<int64_t>>("sequence").value();
          event["sequence"] = last;
          event["id"] = Get(row, "event_id");
          event["kind"] = Get(row, "kind");
          event["payload"] =
              userver::formats::json::FromString(Get(row, "payload"));
          items.PushBack(event.ExtractValue());
        }
        output = Builder(userver::formats::json::Type::kObject);
        output["items"] = items.ExtractValue();
        output["next_after"] = last;
        return Action::kCommit;
      });
      return output.ExtractValue();
    }
    if (method == Method::kPost) {
      Fields(body, {"id", "sequence", "kind", "payload"});
      const auto id = Text(body["id"], 32);
      Id(id);
      const auto sequence = body["sequence"].As<int64_t>();
      Require(sequence > 0 && sequence <= kMaxSequence);
      const auto kind = Text(body["kind"], 40);
      Require(kind == "message" || kind == "tool_call" ||
              kind == "tool_result" || kind == "status" || kind == "error" ||
              kind == "usage");
      Require(body["payload"].IsObject());
      const auto payload = userver::formats::json::ToString(body["payload"]);
      Require(payload.size() <= 16384, 413, "event_too_large");
      const auto token = request.GetHeader("X-Device-Token");
      Require(token.size() == 64, 403, "invalid_device_token");
      table_->RetryTx("agenthub_append_event", {.retries = 3}, [&](Tx& tx) {
        status = 200;
        auto parent =
            tx.Execute(Query("DECLARE $w AS Utf8; DECLARE $s AS Utf8; SELECT "
                             "device_id,last_sequence FROM `agenthub_sessions` "
                             "WHERE workspace_id=$w AND id=$s"),
                       "$w", Utf8{workspace}, "$s", Utf8{session});
        auto cursor = parent.GetCursor(0);
        Require(!cursor.empty(), 404, "session_not_found");
        auto row = cursor.GetFirstRow();
        Device(tx, workspace, Get(row, "device_id"), Hash(token));
        const auto last =
            row.Get<std::optional<int64_t>>("last_sequence").value();
        Require(sequence <= last + 1, 409, "sequence_gap");
        if (sequence <= last) {
          auto previous = tx.Execute(
              Query(
                  "DECLARE $w AS Utf8; DECLARE $s AS Utf8; DECLARE $seq AS "
                  "Int64; SELECT event_id,kind,payload FROM `agenthub_events` "
                  "WHERE workspace_id=$w AND session_id=$s AND sequence=$seq"),
              "$w", Utf8{workspace}, "$s", Utf8{session}, "$seq", sequence);
          auto events_cursor = previous.GetCursor(0);
          Require(!events_cursor.empty(), 409, "sequence_conflict");
          auto event = events_cursor.GetFirstRow();
          Require(Get(event, "event_id") == id && Get(event, "kind") == kind &&
                      Get(event, "payload") == payload,
                  409, "sequence_conflict");
          return Action::kCommit;
        }
        auto duplicate = tx.Execute(
            Query("DECLARE $w AS Utf8; DECLARE $s AS Utf8; DECLARE $id AS "
                  "Utf8; SELECT sequence FROM `agenthub_event_ids` WHERE "
                  "workspace_id=$w AND session_id=$s AND event_id=$id"),
            "$w", Utf8{workspace}, "$s", Utf8{session}, "$id", Utf8{id});
        Require(duplicate.GetCursor(0).empty(), 409, "event_id_conflict");
        tx.Execute(
            Query("DECLARE $w AS Utf8; DECLARE $s AS Utf8; DECLARE $seq AS "
                  "Int64; DECLARE $id AS Utf8; DECLARE $kind AS Utf8; DECLARE "
                  "$payload AS Utf8; INSERT INTO `agenthub_events` "
                  "(workspace_id,session_id,sequence,event_id,kind,payload) "
                  "VALUES ($w,$s,$seq,$id,$kind,$payload); INSERT INTO "
                  "`agenthub_event_ids` "
                  "(workspace_id,session_id,event_id,sequence) VALUES "
                  "($w,$s,$id,$seq); UPDATE `agenthub_sessions` SET "
                  "last_sequence=$seq WHERE workspace_id=$w AND id=$s"),
            "$w", Utf8{workspace}, "$s", Utf8{session}, "$seq", sequence, "$id",
            Utf8{id}, "$kind", Utf8{kind}, "$payload", Utf8{payload});
        status = 201;
        return Action::kCommit;
      });
      output["id"] = id;
      output["sequence"] = sequence;
      return output.ExtractValue();
    }
  }
  throw Error(404, "not_found");
}

Handler::Handler(const userver::components::ComponentConfig& config,
                 const userver::components::ComponentContext& context)
    : HttpHandlerBase(config, context), hub_(context.FindComponent<Hub>()) {}
std::string Handler::HandleRequestThrow(
    const userver::server::http::HttpRequest& request,
    userver::server::request::RequestContext&) const {
  auto& response = request.GetHttpResponse();
  response.SetHeader(userver::http::headers::kCacheControl, "no-store");
  response.SetContentType("application/json");
  int status = 200;
  Builder error;
  try {
    auto body = hub_.Handle(request, status);
    response.SetStatus(static_cast<userver::http::StatusCode>(status));
    return status == 204 ? std::string{}
                         : userver::formats::json::ToString(body);
  } catch (const Error& e) {
    status = e.status;
    error["code"] = e.code;
  } catch (const userver::formats::json::Exception&) {
    status = 400;
    error["code"] = "invalid_request";
  } catch (const std::exception&) {
    status = 503;
    error["code"] = "unavailable";
  }
  response.SetStatus(static_cast<userver::http::StatusCode>(status));
  return userver::formats::json::ToString(error.ExtractValue());
}
}  // namespace agenthub
