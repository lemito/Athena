#include "gateway_components.hpp"
#include "clients/gateway/client.hpp"

#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/components/container.hpp>

namespace handlers::gateway::links::post { struct HandlerTag; }
namespace handlers::gateway::links_short_code::delete_ { struct HandlerTag; }
namespace handlers::gateway::short_code::get { struct HandlerTag; }

namespace gateway {

namespace deps = userver::chaotic::openapi::server::dependencies;

const deps::FactoryTag<::clients::gateway::Client&> kGatewayDep;

GatewayComponent::GatewayComponent(
    const userver::components::ComponentConfig& config,
    const userver::components::ComponentContext& context)
    : ComponentBase(config, context) {
  auto& repo = context.FindComponent<::clients::gateway::Component>().GetClient();
  auto& factories =
      context
          .FindComponent<
              USERVER_NAMESPACE::components::Container<deps::Factories>>()
          .Get();

  factories.Register(
      [ptr = &repo]() -> ::clients::gateway::Client& { return *ptr; });
}

}  // namespace gateway