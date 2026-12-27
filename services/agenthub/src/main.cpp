#include <handlers/agenthub/chaotic_handlers_list.hpp>
#include <library/cpp/ydb_readiness.hpp>
#include <userver/clients/dns/component.hpp>
#include <userver/clients/http/component_list.hpp>
#include <userver/components/component_list.hpp>
#include <userver/components/container.hpp>
#include <userver/components/minimal_server_component_list.hpp>
#include <userver/server/handlers/ping.hpp>
#include <userver/storages/secdist/component.hpp>
#include <userver/storages/secdist/provider_component.hpp>
#include <userver/utils/daemon_run.hpp>
#include <userver/ydb/component.hpp>
#include "hub.hpp"

int main(int argc, char* argv[]) {
  auto components =
      userver::components::MinimalServerComponentList()
          .AppendComponentList(userver::clients::http::ComponentList())
          .Append<userver::clients::dns::Component>()
          .Append<userver::components::DefaultSecdistProvider>()
          .Append<userver::components::Secdist>()
          .Append<userver::ydb::YdbComponent>()
          .Append<userver::server::handlers::Ping>()
          .Append<athena::YdbReadiness>()
          .Append<agenthub::Hub>()
          .Append<userver::components::Container<
              userver::chaotic::openapi::server::dependencies::Factories>>()
          .AppendComponentList(handlers::agenthub::ChaoticHandlersList());
  return userver::utils::DaemonMain(argc, argv, components);
}
