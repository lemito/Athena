#include <userver/clients/dns/component.hpp>
#include <userver/clients/http/component_list.hpp>
#include <userver/components/component.hpp>
#include <userver/components/component_list.hpp>
#include <userver/components/minimal_server_component_list.hpp>
#include <userver/congestion_control/component.hpp>
#include <userver/server/handlers/ping.hpp>
#include <userver/server/handlers/tests_control.hpp>
#include <userver/testsuite/testsuite_support.hpp>
#include <userver/ugrpc/server/component_list.hpp>
#include <userver/utils/daemon_run.hpp>

#include <hello.hpp>
#include <hello_grpc.hpp>

#include <clients/gateway/component.hpp>
#include <clients/gateway/qos.hpp>

#include <userver/chaotic/openapi/middlewares/qos_middleware.hpp>

#include <handlers/gateway/chaotic_handlers_list.hpp>

#include <clients/gateway/client.hpp>

#include <userver/chaotic/openapi/server/dependencies.hpp>

#include <gateway_components.hpp>

namespace {
using namespace USERVER_NAMESPACE::chaotic::openapi::server::dependencies::impl;

[[maybe_unused]] bool kForceRegLinksPost =
    (GetBuilders<handlers::gateway::links::post::HandlerTag>().emplace_back(
         BuildAndStore<clients::gateway::Client&, void,
                       handlers::gateway::links::post::HandlerTag>),
     true);
[[maybe_unused]] bool kForceRegLinksDelete =
    (GetBuilders<handlers::gateway::links_short_code::delete_::HandlerTag>()
         .emplace_back(
             BuildAndStore<
                 clients::gateway::Client&, void,
                 handlers::gateway::links_short_code::delete_::HandlerTag>),
     true);
[[maybe_unused]] bool kForceRegShortCodeGet =
    (GetBuilders<handlers::gateway::short_code::get::HandlerTag>().emplace_back(
         BuildAndStore<clients::gateway::Client&, void,
                       handlers::gateway::short_code::get::HandlerTag>),
     true);
}  // namespace

int main(int argc, char* argv[]) {
  auto component_list =
      userver::components::MinimalServerComponentList()
          .Append<userver::server::handlers::Ping>()
          .Append<userver::components::TestsuiteSupport>()
          .AppendComponentList(userver::clients::http::ComponentList())
          .Append<userver::clients::dns::Component>()
          .Append<userver::server::handlers::TestsControl>()
          .Append<userver::congestion_control::Component>()
          .Append<gateway::Hello>()
          .AppendComponentList(userver::ugrpc::server::MinimalComponentList())
          .Append<gateway::HelloGrpc>()

          .Append<::clients::gateway::Component>()
          .Append<userver::chaotic::openapi::QosMiddlewareFactory<
              ::clients::gateway::kQosConfig>>(
              "chaotic-client-middleware-qos-test")
          .Append<gateway::GatewayComponent>()
          .AppendComponentList(::handlers::gateway::ChaoticHandlersList());

  return userver::utils::DaemonMain(argc, argv, component_list);
}
