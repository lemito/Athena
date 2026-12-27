#include "notes_proxy.hpp"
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
NotesProxy::NotesProxy(const userver::components::ComponentConfig& config,
                       const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      http_(context.FindComponent<userver::components::HttpClient>()
                .GetHttpClient()),
      url_(config["bookkeeper-url"].As<std::string>()) {
  auto& factories =
      context
          .FindComponent<userver::components::Container<
              userver::chaotic::openapi::server::dependencies::Factories>>()
          .Get();
  factories.Register([this]() -> const NotesProxy& { return *this; });
}
userver::yaml_config::Schema NotesProxy::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<userver::components::ComponentBase>(
      R"(
type: object
description: Private notes proxy; bearer is also independently verified by bookkeeper
additionalProperties: false
properties:
    bookkeeper-url:
        type: string
        description: Internal bookkeeper base URL
)");
}
}  // namespace gateway
