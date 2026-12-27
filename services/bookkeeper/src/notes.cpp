#include "notes.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <library/cpp/auth/bearer_token.hpp>
#include <set>
#include <userver/clients/http/component.hpp>
#include <userver/components/component_config.hpp>
#include <userver/components/component_context.hpp>
#include <userver/crypto/base64.hpp>
#include <userver/formats/json.hpp>
#include <userver/formats/parse/common_containers.hpp>
#include <userver/http/common_headers.hpp>
#include <userver/server/http/http_response.hpp>
#include <userver/utils/async.hpp>
#include <userver/utils/text.hpp>
#include <userver/utils/uuid4.hpp>
#include <userver/yaml_config/merge_schemas.hpp>

namespace bookkeeper {
namespace {
using Builder = userver::formats::json::ValueBuilder;
using Type = userver::formats::json::Type;
using Method = userver::server::http::HttpMethod;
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
void Fields(const Json& value,
            std::initializer_list<std::string_view> allowed) {
  Require(value.IsObject());
  for (auto item = value.begin(); item != value.end(); ++item) {
    Require(std::find(allowed.begin(), allowed.end(), item.GetName()) !=
            allowed.end());
  }
}
bool Id(std::string_view id) {
  return id.size() == 32 && std::all_of(id.begin(), id.end(), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}
int64_t Number(std::string_view value) {
  int64_t number = 0;
  auto [end, error] =
      std::from_chars(value.data(), value.data() + value.size(), number);
  Require(error == std::errc{} && end == value.data() + value.size() &&
          number > 0);
  return number;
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
Json Content(const Json& body) {
  auto title = body["title"].As<std::string>();
  auto text = body["body"].As<std::string>();
  auto tags = body["tags"].As<std::vector<std::string>>();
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
  result["tags"] = userver::formats::json::ToString(body["tags"]);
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
Json Notes::Handle(const userver::server::http::HttpRequest& request,
                   int& status) const {
  const auto token = auth::ParseBearerToken(
      request.GetHeader(userver::http::headers::kAuthorization));
  Require(token.ok(), 401);
  const auto verified = verifier_.Verify(token.token());
  Require(verified.ok(), 401);
  const auto& owner = verified.context().user_id;
  Require(!owner.empty(), 401);
  const auto method = request.GetMethod();
  const auto id = request.GetPathArg("id");
  if (!id.empty()) {
    Require(Id(id), 404);
  }
  const bool search = request.GetRequestPath() == "/notes/search";
  Json body;
  if (method == Method::kPost || method == Method::kPatch) {
    body = userver::formats::json::FromString(request.RequestBody());
  }
  if ((method == Method::kGet && id.empty()) || search) {
    std::string tag, cursor, query;
    int64_t limit = 20;
    if (search) {
      Fields(body, {"query", "tag", "cursor", "limit"});
      query = body["query"].As<std::string>();
      Text(query, 256, 1024);
      Require(!query.empty());
      query = userver::utils::text::ToLower(query);
      tag = body["tag"].As<std::string>("");
      cursor = body["cursor"].As<std::string>("");
      limit = body["limit"].As<int64_t>(20);
    } else {
      tag = request.GetArg("tag");
      cursor = request.GetArg("cursor");
      if (request.HasArg("limit")) {
        limit = Number(request.GetArg("limit"));
      }
    }
    Text(tag, 64, 256);
    Require(limit >= 1 && limit <= 50);
    std::string after = After(cursor, owner);
    Builder notes(Type::kArray);
    std::string last;
    std::size_t consumed = 0;
    bool more = false;
    while (consumed < 100 &&
           notes.GetSize() < static_cast<std::size_t>(limit)) {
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
    return page.ExtractValue();
  }
  if (method == Method::kPost && id.empty()) {
    Fields(body, {"title", "body", "tags"});
    Builder row(Content(body));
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
    status = 201;
    return Public(result);
  }
  Require(!id.empty(), 404);
  if (method == Method::kGet) {
    const auto rows = storage_.Lookup(owner, id);
    Require(rows.GetSize() == 1, 404);
    return Public(rows[0]);
  }
  Require(method == Method::kPatch || method == Method::kDelete, 405);
  int64_t expected;
  Json content;
  if (method == Method::kPatch) {
    Fields(body, {"title", "body", "tags", "version"});
    content = Content(body);
    expected = body["version"].As<int64_t>();
    Require(expected > 0);
  } else {
    expected = Number(request.GetArg("version"));
  }
  Transaction tx(storage_);
  const auto rows = storage_.Lookup(owner, id, tx.Id());
  Require(rows.GetSize() == 1, 404);
  Require(rows[0]["version"].As<int64_t>() == expected, 409);
  if (method == Method::kDelete) {
    storage_.Delete(owner, id, tx.Id());
    tx.Commit();
    status = 204;
    return Builder(Type::kObject).ExtractValue();
  }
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
  return Public(result);
}
Handler::Handler(const userver::components::ComponentConfig& config,
                 const userver::components::ComponentContext& context)
    : HttpHandlerBase(config, context),
      notes_(context.FindComponent<Notes>()) {}
std::string Handler::HandleRequestThrow(
    const userver::server::http::HttpRequest& request,
    userver::server::request::RequestContext&) const {
  auto& response = request.GetHttpResponse();
  response.SetHeader(userver::http::headers::kCacheControl, "no-store");
  response.SetHeader(userver::http::headers::kContentType, "application/json");
  int status = 200;
  std::string result;
  try {
    if (request.GetRequestPath() == "/ready") {
      notes_.Ready();
      result = "{}";
    } else {
      result = userver::formats::json::ToString(notes_.Handle(request, status));
    }
  } catch (const RequestError& error) {
    status = error.code;
  } catch (const userver::formats::json::Exception&) {
    status = 400;
  } catch (const StorageError& error) {
    status = error.conflict ? 409 : 503;
  } catch (const std::exception&) {
    status = 503;
  }
  response.SetStatus(static_cast<userver::http::StatusCode>(status));
  if (status == 204) {
    return {};
  }
  return status < 400 ? result : "{\"error\":\"notes request failed\"}";
}
}  // namespace bookkeeper
