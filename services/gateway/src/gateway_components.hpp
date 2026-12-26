#pragma once

#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/components/component_base.hpp>
#include <userver/components/component_context.hpp>
#include <userver/components/container.hpp>
#include <userver/yaml_config/schema.hpp>
#include <userver/clients/http/client.hpp>

#include <string>

#include <library/cpp/auth/token_verifier.hpp>
#include <clients/gateway/client.hpp>

namespace gateway {
namespace deps = userver::chaotic::openapi::server::dependencies;

namespace api = ::clients::gateway;

class GatewayComponent final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "gateway-service";

  static userver::yaml_config::Schema GetStaticConfigSchema();

  GatewayComponent(const userver::components::ComponentConfig& config,
                   const userver::components::ComponentContext& context);

  const ::auth::TokenVerifier& GetTokenVerifier() const noexcept {
    return token_verifier_;
  }

  api::links::post::Response LinksPost(const api::links::post::Request& request) const;
  api::links_short_code::delete_::Response LinksShortCodeDelete(
      const api::links_short_code::delete_::Request& request) const;

 private:
  ::auth::TokenVerifier token_verifier_;
  userver::clients::http::Client& http_;
  std::string link_short_url_;
};

inline constexpr deps::FactoryTag<const GatewayComponent&> kLinkWrites;

}  // namespace gateway
