#include "auth_proxy.hpp"

#include <chrono>
#include <string_view>

#include <userver/clients/http/component.hpp>
#include <userver/clients/http/error.hpp>
#include <userver/components/component_config.hpp>
#include <userver/components/component_context.hpp>
#include <userver/formats/json.hpp>
#include <userver/http/common_headers.hpp>
#include <userver/logging/log.hpp>
#include <userver/server/http/http_response.hpp>
#include <userver/yaml_config/merge_schemas.hpp>

namespace gateway {
namespace {

namespace http = userver::http;
namespace server = userver::server::http;
using namespace std::chrono_literals;

constexpr const char* kRefreshCookie = "__Secure-athena-refresh";

server::Cookie SessionCookie(std::string refresh, std::chrono::seconds lifetime) {
  server::Cookie cookie(kRefreshCookie, std::move(refresh));
  cookie.SetPath("/auth").SetHttpOnly().SetSecure().SetSameSite("Strict").SetMaxAge(lifetime);
  return cookie;
}

}  // namespace

AuthProxy::AuthProxy(const userver::components::ComponentConfig& config,
                     const userver::components::ComponentContext& context)
    : HttpHandlerBase(config, context),
      client_(context.FindComponent<userver::components::HttpClient>().GetHttpClient()),
      auth_url_(config["auth-url"].As<std::string>()),
      public_origin_(config["public-origin"].As<std::string>()),
      registration_mode_(config["registration-mode"].As<std::string>()) {
  if (registration_mode_ != "invite" && registration_mode_ != "closed") {
    LOG_WARNING() << "Unknown registration-mode '" << registration_mode_
                  << "', registration is closed";
  }
}

userver::yaml_config::Schema AuthProxy::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<userver::server::handlers::HttpHandlerBase>(R"(
type: object
description: Route authentication and browser session requests to auth
additionalProperties: false
properties:
    auth-url:
        type: string
        description: Internal auth service URL
    public-origin:
        type: string
        description: Origin permitted to use browser refresh cookies
    registration-mode:
        type: string
        description: Registration policy, either closed or invite; unknown values close registration
)");
}

std::string AuthProxy::HandleRequestThrow(
    const server::HttpRequest& request, userver::server::request::RequestContext&) const {
  auto& response = request.GetHttpResponse();
  response.SetHeader(http::headers::kCacheControl, "no-store");
  const auto& operation = request.GetPathArg("operation");
  if (operation == "register" && registration_mode_ != "invite") {
    response.SetStatus(http::StatusCode::kForbidden);
    return {};
  }
  const bool write = operation == "register" || operation == "login" ||
                     operation == "refresh" || operation == "logout";
  if (!write && operation != "me" && operation != "workspace") {
    response.SetStatus(http::StatusCode::kNotFound);
    return {};
  }
  const auto method = write ? server::HttpMethod::kPost : server::HttpMethod::kGet;
  if (request.GetMethod() != method) {
    response.SetStatus(http::StatusCode::kMethodNotAllowed);
    return {};
  }

  const auto& origin = request.GetHeader("Origin");
  const auto& cookie = request.GetCookie(kRefreshCookie);
  const bool browser = write && (!origin.empty() || request.HasCookie(kRefreshCookie));
  if (browser && (origin.empty() || origin != public_origin_)) {
    response.SetStatus(http::StatusCode::kForbidden);
    return {};
  }
  const bool uses_refresh = operation == "refresh" || operation == "logout";
  if (browser && uses_refresh && cookie.empty()) {
    response.SetStatus(http::StatusCode::kUnauthorized);
    return {};
  }

  auto upstream = client_.CreateRequest();
  upstream.timeout(3s).retry(1).follow_redirects(false);
  userver::clients::http::Headers headers;
  headers[http::headers::kAuthorization] = request.GetHeader(http::headers::kAuthorization);
  headers[http::headers::kContentType] = "application/json";
  upstream.headers(headers);
  const auto url = auth_url_ + "/auth/" + operation;
  if (write) {
    if (browser && uses_refresh) {
      userver::formats::json::ValueBuilder body;
      body["refresh_token"] = cookie;
      upstream.post(url, userver::formats::json::ToString(body.ExtractValue()));
    } else {
      upstream.post(url, request.RequestBody());
    }
  } else {
    upstream.get(url);
  }

  try {
    const auto reply = upstream.perform();
    const auto status = reply->status_code();
    auto body = reply->body();
    if (browser && operation != "logout" &&
        (status == http::StatusCode::kOk || status == http::StatusCode::kCreated)) {
      const auto json = userver::formats::json::FromString(body);
      userver::formats::json::ValueBuilder session(json);
      const auto refresh = json["refresh_token"].As<std::string>();
      session.Remove("refresh_token");
      body = userver::formats::json::ToString(session.ExtractValue());
      response.SetCookie(SessionCookie(refresh, std::chrono::hours(24 * 30)));
    } else if (browser && uses_refresh &&
               (status == http::StatusCode::kNoContent || status == http::StatusCode::kUnauthorized)) {
      response.SetCookie(SessionCookie("", 0s));
    }
    response.SetStatus(status);
    if (!body.empty()) {
      response.SetHeader(http::headers::kContentType, "application/json");
    }
    return body;
  } catch (const userver::clients::http::BaseException&) {
    response.SetStatus(http::StatusCode::kServiceUnavailable);
    return {};
  }
}

}  // namespace gateway
