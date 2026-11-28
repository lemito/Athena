#include <userver/clients/dns/component.hpp>
#include <userver/clients/http/component_list.hpp>
#include <userver/components/component.hpp>
#include <userver/components/component_list.hpp>
#include <userver/components/container.hpp>
#include <userver/components/minimal_server_component_list.hpp>
#include <userver/congestion_control/component.hpp>
#include <userver/server/handlers/ping.hpp>
#include <userver/server/handlers/tests_control.hpp>
#include <userver/storages/secdist/component.hpp>
#include <userver/storages/secdist/provider_component.hpp>
#include <userver/testsuite/testsuite_support.hpp>
#include <userver/utils/daemon_run.hpp>
#include <userver/ydb/component.hpp>

#include "components/link_repository/LinkRepository.hpp"
#include "handlers/link_short/chaotic_handlers_list.hpp"
#include "link_service_component.hpp"

#include <userver/chaotic/openapi/server/dependencies.hpp>

namespace {
using namespace USERVER_NAMESPACE::chaotic::openapi::server::dependencies::impl;

[[maybe_unused]] bool kForceRegLinksPost =
    (GetBuilders<handlers::link_short::links::post::HandlerTag>().emplace_back(
         BuildAndStore<link_shortener::LinkRepository&, void,
                       handlers::link_short::links::post::HandlerTag>),
     true);

[[maybe_unused]] bool kForceRegLinksDelete =
    (GetBuilders<handlers::link_short::links_short_code::delete_::HandlerTag>()
         .emplace_back(
             BuildAndStore<link_shortener::LinkRepository&, void,
                           handlers::link_short::links_short_code::delete_::HandlerTag>),
     true);

[[maybe_unused]] bool kForceRegShortCodeGet =
    (GetBuilders<handlers::link_short::short_code::get::HandlerTag>().emplace_back(
         BuildAndStore<link_shortener::LinkRepository&, void,
                       handlers::link_short::short_code::get::HandlerTag>),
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
          .Append<userver::components::DefaultSecdistProvider>()
          .Append<userver::components::Secdist>()
          .Append<userver::ydb::YdbComponent>()
          .Append<link_shortener::LinkRepository>()
          .Append<link_shortener::LinkServiceComponent>()
          .Append<userver::components::Container<
              userver::chaotic::openapi::server::dependencies::Factories>>()
          .AppendComponentList(handlers::link_short::ChaoticHandlersList());

  return userver::utils::DaemonMain(argc, argv, component_list);
}
