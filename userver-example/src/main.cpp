#include <userver/components/component.hpp>
#include <userver/components/component_list.hpp>
#include <userver/minimal_server_component_list.hpp>
#include <userver/server/handlers/ping.hpp>
#include <userver/server/handlers/tests_control.hpp>
#include <userver/utils/daemon_run.hpp>

#include "hello_component.hpp"

int main(int argc, char* argv[]) {
  auto component_list =
      userver::components::MinimalServerComponentList()
          .Append<userver::server::handlers::Ping>()
          .Append<userver::components::TestsuiteSupport>()
          .AppendComponentList(userver::clients::http::ComponentList())
          .Append<userver::server::handlers::TestsControl>()
          .Append<hello::HelloComponent>();

  return userver::utils::DaemonMain(argc, argv, component_list);
}