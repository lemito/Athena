#include <handlers/bookkeeper/chaotic_handlers_list.hpp>
#include <userver/clients/dns/component.hpp>
#include <userver/clients/http/component_list.hpp>
#include <userver/components/component_list.hpp>
#include <userver/components/container.hpp>
#include <userver/components/minimal_server_component_list.hpp>
#include <userver/server/handlers/ping.hpp>
#include <userver/utils/daemon_run.hpp>
#include "notes.hpp"

int main(int argc, char* argv[]) {
  auto components =
      userver::components::MinimalServerComponentList()
          .AppendComponentList(userver::clients::http::ComponentList())
          .Append<userver::clients::dns::Component>()
          .Append<userver::server::handlers::Ping>()
          .Append<bookkeeper::Notes>()
          .Append<userver::components::Container<
              userver::chaotic::openapi::server::dependencies::Factories>>()
          .AppendComponentList(handlers::bookkeeper::ChaoticHandlersList());
  return userver::utils::DaemonMain(argc, argv, components);
}
