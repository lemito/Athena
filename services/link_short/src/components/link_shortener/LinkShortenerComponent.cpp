#include "LinkShortenerService.hpp"

#include <userver/yaml_config/schema.hpp>

namespace link_shortener {

LinkShortenerComponent::LinkShortenerComponent(
    const userver::components::ComponentConfig& config,
    const userver::components::ComponentContext& context)
    : ServiceComponentBase(config, context),
      service_(context.FindComponent<LinkRepository>()) {}

userver::yaml_config::Schema LinkShortenerComponent::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<ServiceComponentBase>(R"(
type: object
description: Link shortener gRPC service
additionalProperties: false
properties: {}
)");
}

}  // namespace link_shortener
