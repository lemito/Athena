#include "gateway_components.hpp"

#include <chrono>

#include <userver/clients/http/component.hpp>
#include <userver/yaml_config/merge_schemas.hpp>

namespace gateway {

GatewayComponent::GatewayComponent(
    const userver::components::ComponentConfig& config,
    const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      token_verifier_(auth::TokenVerificationPolicy{
          .issuer = config["issuer"].As<std::string>(),
          .audience = config["audience"].As<std::string>(),
          .public_key_pem = config["public-key"].As<std::string>()}),
      http_(context.FindComponent<userver::components::HttpClient>().GetHttpClient()),
      link_short_url_(config["link-short-url"].As<std::string>()) {
  auto& factories = context.FindComponent<userver::components::Container<deps::Factories>>().Get();
  factories.Register([this]() -> const GatewayComponent& { return *this; });
}

// Chaotic registers the read client itself. Its current client template omits
// the HTTP verb, so writes set it explicitly and reuse the generated codecs.
api::links::post::Response GatewayComponent::LinksPost(const api::links::post::Request& request) const {
  auto upstream = http_.CreateRequest();
  upstream.post().SetUrlTemplate("/links").timeout(std::chrono::milliseconds{2500})
      .retry(1).follow_redirects(false).headers({{"Content-Type", "application/json"}});
  api::links::post::SerializeRequest(request, link_short_url_, upstream);
  return api::links::post::ParseResponse(*upstream.perform());
}

api::links_short_code::delete_::Response GatewayComponent::LinksShortCodeDelete(
    const api::links_short_code::delete_::Request& request) const {
  auto upstream = http_.CreateRequest();
  upstream.delete_method().SetUrlTemplate("/links/{short_code}").timeout(std::chrono::milliseconds{2500})
      .retry(1).follow_redirects(false);
  api::links_short_code::delete_::SerializeRequest(request, link_short_url_, upstream);
  return api::links_short_code::delete_::ParseResponse(*upstream.perform());
}

userver::yaml_config::Schema GatewayComponent::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<
      userver::components::ComponentBase>(R"(
type: object
description: Gateway JWT verification configuration
additionalProperties: false
properties:
    link-short-url:
        type: string
        description: Internal link_short URL for write requests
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
