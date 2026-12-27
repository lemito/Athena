#include "notes_proxy.hpp"
#include <chrono>
#include <userver/clients/http/component.hpp>
#include <userver/clients/http/request.hpp>
#include <userver/clients/http/response.hpp>
#include <userver/components/component_config.hpp>
#include <userver/components/component_context.hpp>
#include <userver/http/common_headers.hpp>
#include <userver/server/http/http_response.hpp>
#include <userver/yaml_config/merge_schemas.hpp>

namespace gateway {
NotesProxy::NotesProxy(const userver::components::ComponentConfig& config,
                       const userver::components::ComponentContext& context)
    : HttpHandlerBase(config, context),
      http_(context.FindComponent<userver::components::HttpClient>()
                .GetHttpClient()),
      url_(config["bookkeeper-url"].As<std::string>()) {}
userver::yaml_config::Schema NotesProxy::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<
      userver::server::handlers::HttpHandlerBase>(R"(
type: object
description: Private notes proxy; bearer is also independently verified by bookkeeper
additionalProperties: false
properties:
    bookkeeper-url:
        type: string
        description: Internal bookkeeper base URL
)");
}
std::string NotesProxy::HandleRequestThrow(
    const userver::server::http::HttpRequest& request,
    userver::server::request::RequestContext&) const {
  auto& response = request.GetHttpResponse();
  response.SetHeader(userver::http::headers::kCacheControl, "no-store");
  response.SetHeader(userver::http::headers::kContentType, "application/json");
  auto upstream = http_.CreateRequest();
  // Forward only route/query/body and the verified original bearer. No cookies
  // or x-user-id.
  upstream.url(url_ + request.GetUrl())
      .timeout(std::chrono::seconds{9})
      .retry(1)
      .follow_redirects(false)
      .SetUrlTemplate("/notes/{id}")
      .headers({{"Authorization",
                 request.GetHeader(userver::http::headers::kAuthorization)},
                {"Content-Type", "application/json"}});
  using Method = userver::server::http::HttpMethod;
  switch (request.GetMethod()) {
    case Method::kGet:
      upstream.get();
      break;
    case Method::kPost:
      upstream.post().data(request.RequestBody());
      break;
    case Method::kPatch:
      upstream.patch().data(request.RequestBody());
      break;
    case Method::kDelete:
      upstream.delete_method();
      break;
    default:
      response.SetStatus(userver::http::StatusCode::kMethodNotAllowed);
      return {};
  }
  try {
    const auto reply = upstream.perform();
    const auto status = reply->status_code();
    if (status == 200 || status == 201 || status == 204 || status == 400 ||
        status == 401 || status == 404 || status == 409 || status == 503) {
      response.SetStatus(status);
      return reply->body();
    }
  } catch (const std::exception&) {
  }
  response.SetStatus(userver::http::StatusCode::kServiceUnavailable);
  return R"({"error":"notes temporarily unavailable"})";
}
}  // namespace gateway
