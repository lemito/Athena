#include "gateway_components.hpp"
#include "clients/gateway/client.hpp"

#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/components/container.hpp>
#include <userver/yaml_config/merge_schemas.hpp>
#include <userver/chaotic/openapi/server/handler_base.hpp>

namespace handlers::gateway::links::post { struct HandlerTag; }
namespace handlers::gateway::links_short_code::delete_ { struct HandlerTag; }
namespace handlers::gateway::short_code::get { struct HandlerTag; }

namespace gateway {

std::string GetAuthenticatedUserId(
    const userver::server::request::RequestContext& context) {
  const auto* token_data = context.GetDataOptional(
      userver::chaotic::openapi::server::impl::kBearerTokenData);
  return token_data ? token_data->subject : std::string{};
}

namespace deps = userver::chaotic::openapi::server::dependencies;

const deps::FactoryTag<::clients::gateway::Client&> kGatewayDep;

GatewayComponent::GatewayComponent(
    const userver::components::ComponentConfig& config,
    const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      token_verifier_(auth::TokenVerificationPolicy{
          .issuer = config["issuer"].As<std::string>(),
          .audience = config["audience"].As<std::string>(),
          .public_key_pem = config["public-key"].As<std::string>()}) {
  auto& repo = context.FindComponent<::clients::gateway::Component>().GetClient();
  auto& factories =
      context
          .FindComponent<
              USERVER_NAMESPACE::components::Container<deps::Factories>>()
          .Get();

  factories.Register(
      [ptr = &repo]() -> ::clients::gateway::Client& { return *ptr; });
}

userver::yaml_config::Schema GatewayComponent::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<
      userver::components::ComponentBase>(R"(
type: object
description: Gateway JWT verification configuration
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

}  // namespace gateway