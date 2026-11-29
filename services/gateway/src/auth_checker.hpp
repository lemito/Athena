#pragma once

#include <string_view>

#include <userver/chaotic/openapi/server/bearer_auth.hpp>
#include <userver/components/component_base.hpp>

#include "gateway_components.hpp"

namespace gateway {

class JwtBearerCheckerComponent final
    : public userver::components::ComponentBase,
      public userver::chaotic::openapi::server::BearerAuthCheckerFactory {
 public:
  static constexpr std::string_view kName = "jwt";

  JwtBearerCheckerComponent(
      const userver::components::ComponentConfig& config,
      const userver::components::ComponentContext& context);

  std::unique_ptr<userver::chaotic::openapi::server::BearerAuthChecker> Create(
      const userver::components::ComponentConfig& config,
      const userver::components::ComponentContext& context) override;

 private:
  const GatewayComponent& gateway_component_;
};

}  // namespace gateway
