#pragma once

#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/components/component_base.hpp>
#include <userver/components/component_context.hpp>
#include <userver/components/container.hpp>

#include <clients/gateway/client.hpp>
#include <clients/gateway/component.hpp>

namespace gateway {
namespace deps = userver::chaotic::openapi::server::dependencies;

extern const deps::FactoryTag<::clients::gateway::Client&> kGatewayDep;

class GatewayComponent final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "gateway-service";

  GatewayComponent(const userver::components::ComponentConfig& config,
                   const userver::components::ComponentContext& context);
};

}  // namespace gateway
