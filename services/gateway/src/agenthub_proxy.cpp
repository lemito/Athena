#include "agenthub_proxy.hpp"
#include <chrono>
#include <userver/clients/http/component.hpp>
#include <userver/clients/http/request.hpp>
#include <userver/clients/http/response.hpp>
#include <userver/components/component_config.hpp>
#include <userver/components/component_context.hpp>
#include <userver/components/container.hpp>
#include <userver/http/common_headers.hpp>
#include <userver/yaml_config/merge_schemas.hpp>

namespace gateway {
AgentHubProxy::AgentHubProxy(
    const userver::components::ComponentConfig& config,
    const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      http_(context.FindComponent<userver::components::HttpClient>()
                .GetHttpClient()),
      url_(config["agenthub-url"].As<std::string>()) {
  auto& factories =
      context
          .FindComponent<userver::components::Container<
              userver::chaotic::openapi::server::dependencies::Factories>>()
          .Get();
  factories.Register([this]() -> const AgentHubProxy& { return *this; });
}
userver::yaml_config::Schema AgentHubProxy::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<userver::components::ComponentBase>(
      R"(
type: object
description: AgentHub proxy with independent bearer and workspace verification
additionalProperties: false
properties:
    agenthub-url:
        type: string
        description: Internal AgentHub base URL
)");
}
}  // namespace gateway
