#include "notes.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <library/cpp/auth/bearer_token.hpp>
#include <set>
#include <userver/clients/http/component.hpp>
#include <userver/components/component_config.hpp>
#include <userver/components/component_context.hpp>
#include <userver/components/container.hpp>
#include <userver/crypto/base64.hpp>
#include <userver/formats/json.hpp>
#include <userver/formats/parse/common_containers.hpp>
#include <userver/formats/serialize/common_containers.hpp>
#include <userver/http/common_headers.hpp>
#include <userver/utils/async.hpp>
#include <userver/utils/text.hpp>
#include <userver/utils/uuid4.hpp>
#include <userver/yaml_config/merge_schemas.hpp>

namespace bookkeeper {
namespace {
using Builder = userver::formats::json::ValueBuilder;
using Type = userver::formats::json::Type;
struct RequestError : std::exception {
  explicit RequestError(int code) : code(code) {}
  int code;
};
void Require(bool value, int code = 400) {
  if (!value) {
    throw RequestError(code);
  }
}
void Text(std::string_view value, std::size_t chars, std::size_t bytes) {
  Require(value.size() <= bytes && userver::utils::text::IsUtf8(value));
  Require(static_cast<std::size_t>(std::count_if(
              value.begin(), value.end(),
              [](unsigned char c) { return (c & 0xc0) != 0x80; })) <= chars);
}
bool Id(std::string_view id) {
  return id.size() == 32 && std::all_of(id.begin(), id.end(), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}
int64_t Now() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}
Json Public(const Json& row) {
  Builder note(row);
  note.Remove("owner_id");
  note.Remove("note_id");
  note["id"] = row["note_id"];
  note["tags"] =
      userver::formats::json::FromString(row["tags"].As<std::string>());
  return note.ExtractValue();
}
Json Content(const std::string& title, const std::string& text,
             const std::vector<std::string>& tags) {
  Text(title, 200, 800);
  Text(text, 65536, 65536);
  Require(!std::all_of(title.begin(), title.end(),
                       userver::utils::text::IsAsciiSpace) ||
          !std::all_of(text.begin(), text.end(),
                       userver::utils::text::IsAsciiSpace));
  Require(tags.size() <= 10);
  std::set<std::string> distinct;
  for (const auto& tag : tags) {
    Text(tag, 64, 256);
    Require(!tag.empty() && distinct.insert(tag).second);
  }
  Builder result(Type::kObject);
  result["title"] = title;
  result["body"] = text;
  result["tags"] =
      userver::formats::json::ToString(Builder(tags).ExtractValue());
  return result.ExtractValue();
}
std::string Cursor(std::string_view owner, std::string_view last) {
  Builder value(Type::kObject);
  value["owner"] = std::string(owner);
  value["after"] = std::string(last);
  return userver::crypto::base64::Base64UrlEncode(
      userver::formats::json::ToString(value.ExtractValue()));
}
std::string After(std::string_view cursor, std::string_view owner) {
  if (cursor.empty()) {
    return {};
  }
  Require(cursor.size() <= 512);
  try {
    const auto value = userver::formats::json::FromString(
        userver::crypto::base64::Base64UrlDecode(cursor));
    Require(value["owner"].As<std::string>() == owner);
    const auto id = value["after"].As<std::string>();
    Require(Id(id));
    return id;
  } catch (const RequestError&) {
    throw;
  } catch (const std::exception&) {
    throw RequestError(400);
  }
}
}  // namespace
Notes::Notes(const userver::components::ComponentConfig& config,
             const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      verifier_(auth::TokenVerificationPolicy{
          .issuer = config["issuer"].As<std::string>(),
          .audience = config["audience"].As<std::string>(),
          .public_key_pem = config["public-key"].As<std::string>()}),
      storage_(context.FindComponent<userver::components::HttpClient>()
                   .GetHttpClient(),
               config["proxy"].As<std::string>(),
               config["token"].As<std::string>(),
               config["table"].As<std::string>()) {
  userver::utils::Async(context.GetTaskProcessor("fs-task-processor"),
                        "notes-locale",
                        [] { userver::utils::text::ToLower("АБВ"); })
      .Get();
  auto& factories =
      context
          .FindComponent<userver::components::Container<
              userver::chaotic::openapi::server::dependencies::Factories>>()
          .Get();
  factories.Register([this]() -> const Notes& { return *this; });
}
userver::yaml_config::Schema Notes::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<userver::components::ComponentBase>(
      R"(
type: object
description: Private notes and single physical YTsaurus HTTP proxy
additionalProperties: false
properties:
    proxy:
        type: string
        description: Physical HTTP proxy URL (no load balancer)
    token:
        type: string
        description: Application token with read/write access to notes root only
    table:
        type: string
        description: Mounted notes table path
    issuer:
        type: string
        description: JWT issuer
    audience:
        type: string
        description: JWT audience
    public-key:
        type: string
        description: RS256 verification PEM
)");
}
std::string Notes::Owner(std::string_view authorization) const {
  const auto token = auth::ParseBearerToken(authorization);
  Require(token.ok(), 401);
  const auto verified = verifier_.Verify(token.token());
  Require(verified.ok(), 401);
  const auto& owner = verified.context().user_id;
  Require(!owner.empty(), 401);
  return owner;
}

athena::openapi::Result Notes::List(std::string_view authorization,
                                    std::string tag, int64_t limit,
                                    std::string cursor,
                                    std::string query) const {
  const auto owner = Owner(authorization);
  if (!query.empty()) {
    Text(query, 256, 1024);
    query = userver::utils::text::ToLower(query);
  }
  Text(tag, 64, 256);
  Require(limit >= 1 && limit <= 50);
  std::string after = After(cursor, owner);
  Builder notes(Type::kArray);
  std::string last;
  std::size_t consumed = 0;
  bool more = false;
  while (consumed < 100 && notes.GetSize() < static_cast<std::size_t>(limit)) {
    const int batch = std::min(16, 100 - static_cast<int>(consumed));
    const auto rows = storage_.Page(owner, after, batch);
    more = rows.GetSize() == static_cast<std::size_t>(batch);
    std::size_t in_batch = 0;
    for (const auto& row : rows) {
      ++in_batch;
      last = row["note_id"].As<std::string>();
      ++consumed;
      const auto tags =
          userver::formats::json::FromString(row["tags"].As<std::string>())
              .As<std::vector<std::string>>();
      if (!tag.empty() &&
          std::find(tags.begin(), tags.end(), tag) == tags.end()) {
        continue;
      }
      if (!query.empty() &&
          userver::utils::text::ToLower(row["title"].As<std::string>())
                  .find(query) == std::string::npos &&
          userver::utils::text::ToLower(row["body"].As<std::string>())
                  .find(query) == std::string::npos) {
        continue;
      }
      notes.PushBack(Public(row));
      if (notes.GetSize() == static_cast<std::size_t>(limit)) {
        break;
      }
    }
    more = more || in_batch < rows.GetSize();
    after = last;
    if (rows.GetSize() < static_cast<std::size_t>(batch)) {
      break;
    }
  }
  Builder page(Type::kObject);
  page["notes"] = std::move(notes);
  if (!last.empty() && more) {
    page["cursor"] = Cursor(owner, last);
  } else {
    page["cursor"] = nullptr;
  }
  return {200, page.ExtractValue()};
}

athena::openapi::Result Notes::Create(
    std::string_view authorization,
    const handlers::bookkeeper::NoteContent& body) const {
  const auto owner = Owner(authorization);
  Builder row(Content(body.title, body.body, body.tags));
  row["owner_id"] = owner;
  row["note_id"] = userver::utils::generators::GenerateUuid();
  const auto now = Now();
  row["created_at"] = now;
  row["updated_at"] = now;
  row["version"] = 1;
  const auto result = row.ExtractValue();
  Transaction tx(storage_);
  storage_.Put(result, tx.Id());
  tx.Commit();
  return {201, Public(result)};
}

athena::openapi::Result Notes::Get(std::string_view authorization,
                                   const std::string& id) const {
  const auto owner = Owner(authorization);
  Require(Id(id), 404);
  const auto rows = storage_.Lookup(owner, id);
  Require(rows.GetSize() == 1, 404);
  return {200, Public(rows[0])};
}

athena::openapi::Result Notes::Update(
    std::string_view authorization, const std::string& id,
    const handlers::bookkeeper::NoteUpdate& body) const {
  const auto owner = Owner(authorization);
  Require(Id(id), 404);
  const auto expected = body.version;
  Require(expected > 0);
  const auto content = Content(body.title, body.body, body.tags);
  Transaction tx(storage_);
  const auto rows = storage_.Lookup(owner, id, tx.Id());
  Require(rows.GetSize() == 1, 404);
  Require(rows[0]["version"].As<int64_t>() == expected, 409);
  Require(expected < INT64_MAX);
  Builder row(content);
  row["owner_id"] = owner;
  row["note_id"] = id;
  row["created_at"] = rows[0]["created_at"];
  row["updated_at"] = Now();
  row["version"] = expected + 1;
  const auto result = row.ExtractValue();
  storage_.Put(result, tx.Id());
  tx.Commit();
  return {200, Public(result)};
}

athena::openapi::Result Notes::Delete(std::string_view authorization,
                                      const std::string& id,
                                      int64_t expected) const {
  const auto owner = Owner(authorization);
  Require(Id(id), 404);
  Require(expected > 0);
  Transaction tx(storage_);
  const auto rows = storage_.Lookup(owner, id, tx.Id());
  Require(rows.GetSize() == 1, 404);
  Require(rows[0]["version"].As<int64_t>() == expected, 409);
  storage_.Delete(owner, id, tx.Id());
  tx.Commit();
  return {204, {}};
}

athena::openapi::Result TryNotes(
    userver::utils::function_ref<athena::openapi::Result()> call) {
  int status;
  try {
    return call();
  } catch (const RequestError& error) {
    status = error.code;
  } catch (const userver::formats::json::Exception&) {
    status = 400;
  } catch (const StorageError& error) {
    status = error.conflict ? 409 : 503;
  } catch (const std::exception&) {
    status = 503;
  }
  return {status, userver::formats::json::FromString(
                      R"({"error":"notes request failed"})")};
}
}  // namespace bookkeeper
