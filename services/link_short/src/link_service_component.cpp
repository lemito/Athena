#include "link_service_component.hpp"

#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/components/container.hpp>
#include <userver/yaml_config/merge_schemas.hpp>

#include "components/link_repository/LinkRepository.hpp"

namespace link_shortener {

namespace deps = USERVER_NAMESPACE::chaotic::openapi::server::dependencies;

const deps::FactoryTag<LinkRepository&> kLinkRepoDep;
const deps::FactoryTag<const ::auth::TokenVerifier&> kLinkAuthDep;

userver::yaml_config::Schema LinkServiceComponent::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<
      userver::components::ComponentBase>(R"(
type: object
description: Link shortener shared verification settings
additionalProperties: false
properties:
    public-key:
        type: string
        description: RS256 public key in PEM format
    issuer:
        type: string
        description: JWT issuer
    audience:
        type: string
        description: JWT audience
)");
}

LinkServiceComponent::LinkServiceComponent(
    const userver::components::ComponentConfig& config,
    const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      token_verifier_(::auth::TokenVerificationPolicy{
          .issuer = config["issuer"].As<std::string>(),
          .audience = config["audience"].As<std::string>(),
          .public_key_pem = config["public-key"].As<std::string>()}) {
  auto& repo = context.FindComponent<LinkRepository>();
  auto& factories =
      context
          .FindComponent<
              USERVER_NAMESPACE::components::Container<deps::Factories>>()
          .Get();

  factories.Register([ptr = &repo]() -> LinkRepository& { return *ptr; });
  factories.Register([this]() -> const ::auth::TokenVerifier& { return token_verifier_; });
}

}  // namespace link_shortener
