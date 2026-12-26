#include "readiness.hpp"

#include <chrono>

#include <userver/clients/http/component.hpp>
#include <userver/clients/http/error.hpp>
#include <userver/components/component_config.hpp>
#include <userver/components/component_context.hpp>
#include <userver/server/http/http_response.hpp>
#include <userver/utils/async.hpp>
#include <userver/yaml_config/merge_schemas.hpp>

namespace gateway {

Readiness::Readiness(const userver::components::ComponentConfig& config,
                     const userver::components::ComponentContext& context)
    : HttpHandlerBase(config, context),
      client_(context.FindComponent<userver::components::HttpClient>().GetHttpClient()),
      auth_url_(config["auth-url"].As<std::string>()),
      link_short_url_(config["link-short-url"].As<std::string>()) {}

userver::yaml_config::Schema Readiness::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<userver::server::handlers::HttpHandlerBase>(R"(
type: object
description: Check the services needed by Athena HTTP routes
additionalProperties: false
properties:
    auth-url:
        type: string
        description: Internal auth service URL
    link-short-url:
        type: string
        description: Internal link shortener URL
)");
}

bool Readiness::IsReady(const std::string& base_url) const {
  try {
    auto probe = client_.CreateRequest();
    return probe.get(base_url + "/ready")
        .timeout(std::chrono::milliseconds(800))
        .retry(1)
        .follow_redirects(false)
        .perform()->IsOk();
  } catch (const userver::clients::http::BaseException&) {
    return false;
  }
}

std::string Readiness::HandleRequestThrow(
    const userver::server::http::HttpRequest& request,
    userver::server::request::RequestContext&) const {
  auto auth = userver::utils::Async("check-auth-readiness", [this] { return IsReady(auth_url_); });
  const bool links_ready = IsReady(link_short_url_);
  if (auth.Get() && links_ready) {
    return "ready";
  }
  request.GetHttpResponse().SetStatus(userver::http::StatusCode::kServiceUnavailable);
  return "upstream unavailable";
}

}  // namespace gateway
