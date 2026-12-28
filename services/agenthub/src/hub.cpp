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
#include <userver/components/container.hpp>
#include <userver/crypto/random.hpp>
#include <userver/formats/json.hpp>
#include <userver/http/common_headers.hpp>
#include <userver/utils/encoding/hex.hpp>
#include <userver/utils/text.hpp>
#include <userver/yaml_config/merge_schemas.hpp>
#include <userver/ydb/component.hpp>
#include "job_queries.hpp"

namespace agenthub {
namespace {
using Json = userver::formats::json::Value;
using Builder = userver::formats::json::ValueBuilder;
using Utf8 = userver::ydb::Utf8;
using Tx = userver::ydb::TxActor;
using Query = userver::ydb::Query;
using Action = userver::ydb::TxAction;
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
std::string Text(const std::string& text, std::size_t max) {
  Require(!text.empty() && text.size() <= max &&
          userver::utils::text::IsUtf8(text));
  return text;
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
void CheckToken(userver::ydb::Row& row, const std::string& token_hash) {
  const auto stored = Get(row, "token_hash");
  Require(
      stored.size() == token_hash.size() &&
          CRYPTO_memcmp(stored.data(), token_hash.data(), stored.size()) == 0,
      403, "invalid_device_token");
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
  CheckToken(row, token_hash);
}
jobs::Job UpdateJob(userver::ydb::TableClient& table,
                    const std::string& workspace, const std::string& id,
                    userver::utils::function_ref<
                        jobs::Status(Tx&, std::optional<jobs::Job>&, int64_t)>
                        change) {
  Id(id);
  std::optional<jobs::Job> job;
  table.RetryTx(
      "agenthub_job",
      {.tx_mode = userver::ydb::TransactionMode::kSerializableRW, .retries = 3},
      [&](Tx& tx) {
        // Retries must not reuse a lease or a result from an aborted
        // transaction.
        job.reset();
        auto result =
            tx.Execute(Query(std::string(jobs::kKeyTypes) + jobs::kLoad), "$w",
                       Utf8{workspace}, "$id", Utf8{id});
        auto cursor = result.GetCursor(0);
        if (!cursor.empty()) {
          auto row = cursor.GetFirstRow();
          job = jobs::Job{
              Get(row, "input_data"),
              row.Get<std::optional<bool>>("external_action").value(),
              jobs::ParseState(Get(row, "job_state")),
              row.Get<std::optional<int64_t>>("attempt").value(),
              Get(row, "device_id"),
              row.Get<std::optional<int64_t>>("lease_until_us").value(),
              Get(row, "result_data")};
        }
        // Lease decisions use the database clock across service replicas.
        auto clock =
            tx.Execute(Query("SELECT CurrentUtcTimestamp() AS db_time"));
        const auto time =
            clock.GetCursor(0).GetFirstRow().Get<userver::ydb::Timestamp>(
                "db_time");
        const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
                             time.time_since_epoch())
                             .count();
        const auto status = change(tx, job, now);
        Require(status != jobs::Status::kMissing, 404, "job_not_found");
        Require(status != jobs::Status::kConflict, 409, "job_conflict");
        Require(status != jobs::Status::kInvalid);
        if (status == jobs::Status::kChanged) {
          Require(userver::utils::text::IsUtf8(job->input) &&
                  userver::utils::text::IsUtf8(job->result));
          tx.Execute(Query(std::string(jobs::kKeyTypes) + jobs::kValueTypes +
                           jobs::kStore),
                     "$w", Utf8{workspace}, "$id", Utf8{id}, "$input",
                     Utf8{job->input}, "$external", job->external_action,
                     "$state", Utf8{std::string(jobs::StateName(job->state))},
                     "$attempt", job->attempt, "$device", Utf8{job->device},
                     "$until", job->lease_until_us, "$result",
                     Utf8{job->result});
        }
        return Action::kCommit;
      });
  return std::move(job.value());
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
          "sampledb")) {
  auto& factories =
      context
          .FindComponent<userver::components::Container<
              userver::chaotic::openapi::server::dependencies::Factories>>()
          .Get();
  factories.Register([this]() -> const Hub& { return *this; });
}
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

std::string Hub::Workspace(std::string_view authorization) const {
  const auto bearer = ::auth::ParseBearerToken(std::string(authorization));
  Require(bearer.ok(), 401, "unauthorized");
  const auto verified = verifier_.Verify(bearer.token());
  Require(verified.ok(), 401, "unauthorized");
  // No membership cache. Auth owns workspace tables and decides access on every
  // request.
  auto access = http_.CreateRequest()
                    .get(auth_url_ + "/auth/workspace")
                    .headers({{"Authorization", std::string(authorization)}})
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
  return workspace;
}

jobs::Job Hub::OwnerJob(std::string_view authorization,
                        const std::string& request_id,
                        const jobs::OwnerCommand& command) const {
  return UpdateJob(*table_, Workspace(authorization), request_id,
                   [&](Tx&, std::optional<jobs::Job>& job, int64_t now) {
                     return jobs::Apply(job, command, now);
                   });
}

jobs::Job Hub::DeviceJob(std::string_view authorization,
                         const std::string& request_id,
                         const std::string& device, const std::string& token,
                         const std::string& session,
                         const jobs::DeviceCommand& command) const {
  const auto workspace = Workspace(authorization);
  Id(device);
  Require(token.size() == 64, 403, "invalid_device_token");
  Id(session);
  const auto hash = Hash(token);
  const bool claim = std::holds_alternative<jobs::Claim>(command);
  return UpdateJob(
      *table_, workspace, request_id,
      [&](Tx& tx, std::optional<jobs::Job>& job, int64_t now) {
        auto access = tx.Execute(
            Query(std::string(jobs::kKeyTypes) + jobs::kRunTypes +
                  "DECLARE $claim AS Bool; " + jobs::kRunAccess),
            "$w", Utf8{workspace}, "$id", Utf8{request_id}, "$session",
            Utf8{session}, "$device", Utf8{device}, "$attempt",
            job ? job->attempt : int64_t{0}, "$claim", claim);
        auto cursor = access.GetCursor(0);
        Require(!cursor.empty(), 403, "run_access_denied");
        auto row = cursor.GetFirstRow();
        CheckToken(row, hash);
        const auto status = jobs::Apply(job, command, device, now);
        if (claim && status == jobs::Status::kChanged) {
          tx.Execute(Query(std::string(jobs::kKeyTypes) + jobs::kRunTypes +
                           "DECLARE $now AS Int64; " + jobs::kBindRun),
                     "$w", Utf8{workspace}, "$id", Utf8{request_id}, "$session",
                     Utf8{session}, "$device", Utf8{device}, "$attempt",
                     job->attempt, "$now", now);
        }
        return status;
      });
}

athena::openapi::Result Hub::List(std::string_view authorization, bool devices,
                                  const std::string& after) const {
  const auto workspace = Workspace(authorization);
  Builder output(userver::formats::json::Type::kObject);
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
    item["created_at"] = row.Get<std::optional<int64_t>>("created_at").value();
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
  return {200, output.ExtractValue()};
}

athena::openapi::Result Hub::RegisterDevice(
    std::string_view authorization,
    const handlers::agenthub::DeviceRegistration& body) const {
  const auto workspace = Workspace(authorization);
  Builder output(userver::formats::json::Type::kObject);
  int status = 200;
  const auto id = Text(body.id, 32);
  Id(id);
  const auto name = Text(body.name, 200);
  const auto platform = Text(body.platform, 100);
  const auto version = Text(body.agent_version, 100);
  const auto token =
      userver::utils::encoding::ToHex(userver::crypto::GenerateRandomBlock(32));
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
  return {status, output.ExtractValue()};
}

athena::openapi::Result Hub::RevokeDevice(std::string_view authorization,
                                          const std::string& device) const {
  const auto workspace = Workspace(authorization);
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
  return {204, {}};
}

athena::openapi::Result Hub::CreateSession(
    std::string_view authorization, const std::string& token,
    const handlers::agenthub::SessionInput& body) const {
  const auto workspace = Workspace(authorization);
  Builder output(userver::formats::json::Type::kObject);
  int status = 200;
  const auto id = Text(body.id, 32);
  Id(id);
  const auto device_id = Text(body.device_id, 32);
  Id(device_id);
  const auto title = Text(body.title, 200);
  const auto provider = handlers::agenthub::ToString(body.provider);
  Require(provider == "codex" || provider == "claude-code");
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
          Query("DECLARE $w AS Utf8; DECLARE $id AS Utf8; DECLARE $device AS "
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
  return {status, output.ExtractValue()};
}

athena::openapi::Result Hub::ListEvents(std::string_view authorization,
                                        const std::string& session,
                                        int64_t after) const {
  const auto workspace = Workspace(authorization);
  Id(session);
  Require(after >= 0 && after <= kMaxSequence);
  Builder output(userver::formats::json::Type::kObject);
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
  return {200, output.ExtractValue()};
}

athena::openapi::Result Hub::AppendEvent(
    std::string_view authorization, const std::string& session,
    const std::string& token, const handlers::agenthub::Event& body) const {
  const auto workspace = Workspace(authorization);
  Id(session);
  Builder output(userver::formats::json::Type::kObject);
  int status = 200;
  const auto id = Text(body.id, 32);
  Id(id);
  const auto sequence = body.sequence;
  Require(sequence > 0 && sequence <= kMaxSequence);
  const auto kind = handlers::agenthub::ToString(body.kind);
  Require(kind == "message" || kind == "tool_call" || kind == "tool_result" ||
          kind == "status" || kind == "error" || kind == "usage");
  const auto payload =
      userver::formats::json::ToString(Builder(body.payload).ExtractValue());
  Require(payload.size() <= 16384, 413, "event_too_large");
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
    const auto last = row.Get<std::optional<int64_t>>("last_sequence").value();
    Require(sequence <= last + 1, 409, "sequence_gap");
    if (sequence <= last) {
      auto previous = tx.Execute(
          Query("DECLARE $w AS Utf8; DECLARE $s AS Utf8; DECLARE $seq AS "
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
  return {status, output.ExtractValue()};
}

athena::openapi::Result TryHub(
    userver::utils::function_ref<athena::openapi::Result()> call) {
  int status;
  Builder error;
  try {
    return call();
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
  return {status, error.ExtractValue()};
}
}  // namespace agenthub
