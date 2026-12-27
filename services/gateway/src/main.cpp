#include <userver/chaotic/openapi/middlewares/follow_redirects_middleware.hpp>
#include <userver/clients/dns/component.hpp>
#include <userver/clients/http/component_list.hpp>
#include <userver/components/component.hpp>
#include <userver/components/component_list.hpp>
#include <userver/components/container.hpp>
#include <userver/components/fs_cache.hpp>
#include <userver/components/minimal_server_component_list.hpp>
#include <userver/congestion_control/component.hpp>
#include <userver/server/handlers/http_handler_static.hpp>
#include <userver/server/handlers/ping.hpp>
#include <userver/server/handlers/tests_control.hpp>
#include <userver/testsuite/testsuite_support.hpp>
#include <userver/ugrpc/server/component_list.hpp>
#include <userver/utils/daemon_run.hpp>

#include <hello.hpp>
#include <hello_grpc.hpp>

#include <clients/gateway/component.hpp>

#include <handlers/gateway/chaotic_handlers_list.hpp>

#include <clients/gateway/client.hpp>

#include <userver/chaotic/openapi/server/dependencies.hpp>

#include <agenthub_proxy.hpp>
#include <auth_checker.hpp>
#include <auth_proxy.hpp>
#include <gateway_components.hpp>
#include <notes_proxy.hpp>
#include <readiness.hpp>

int main(int argc, char* argv[]) {
  userver::server::handlers::auth::RegisterAuthCheckerFactory<
      gateway::JwtCheckerFactory>();
  auto component_list =
      userver::components::MinimalServerComponentList()
          .Append<userver::server::handlers::Ping>()
          .Append<gateway::Readiness>()
          .Append<gateway::AuthProxy>()
          .Append<userver::components::FsCache>("web-files")
          .Append<userver::server::handlers::HttpHandlerStatic>(
              "handler-web-index")
          .Append<userver::server::handlers::HttpHandlerStatic>(
              "handler-web-assets")
          .Append<userver::components::TestsuiteSupport>()
          .AppendComponentList(userver::clients::http::ComponentList())
          .Append<userver::clients::dns::Component>()
          .Append<userver::server::handlers::TestsControl>()
          .Append<userver::congestion_control::Component>()
          .Append<gateway::Hello>()
          .AppendComponentList(userver::ugrpc::server::MinimalComponentList())
          .Append<gateway::HelloGrpc>()

          .Append<userver::chaotic::openapi::FollowRedirectsMiddlewareFactory>()
          .Append<::clients::gateway::Component>()
          .Append<gateway::GatewayComponent>()
          .Append<userver::components::Container<
              userver::chaotic::openapi::server::dependencies::Factories>>()
          .AppendComponentList(::handlers::gateway::ChaoticHandlersList());

  for (const auto* name :
       {"handler-notes-get", "handler-notes-post", "handler-notes-id-get",
        "handler-notes-id-patch", "handler-notes-id-delete",
        "handler-notes-search-post"}) {
    component_list.Append<gateway::NotesProxy>(name);
  }

  for (const auto* name :
       {"handler-agenthub-devices", "handler-agenthub-device",
        "handler-agenthub-sessions", "handler-agenthub-events"}) {
    component_list.Append<gateway::AgentHubProxy>(name);
  }

  return userver::utils::DaemonMain(argc, argv, component_list);
}
