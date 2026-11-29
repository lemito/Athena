#pragma once

#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/components/component_base.hpp>
#include <userver/components/component_context.hpp>
#include <userver/components/container.hpp>
#include <userver/yaml_config/schema.hpp>
#include <userver/server/request/request_context.hpp>

#include <string>

#include <library/cpp/auth/token_verifier.hpp>
#include <clients/gateway/client.hpp>
#include <clients/gateway/component.hpp>

namespace gateway {
namespace deps = userver::chaotic::openapi::server::dependencies;

extern const deps::FactoryTag<::clients::gateway::Client&> kGatewayDep;

std::string GetAuthenticatedUserId(
    const userver::server::request::RequestContext& context);

class GatewayComponent final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "gateway-service";

  static userver::yaml_config::Schema GetStaticConfigSchema();

  GatewayComponent(const userver::components::ComponentConfig& config,
                   const userver::components::ComponentContext& context);

  const ::auth::TokenVerifier& GetTokenVerifier() const noexcept {
    return token_verifier_;
  }

 private:
  ::auth::TokenVerifier token_verifier_;
};

}  // namespace gateway
