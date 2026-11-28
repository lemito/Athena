#include <userver/clients/http/component_list.hpp>
#include <userver/clients/dns/component.hpp>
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

#include <handlers/auth/chaotic_handlers_list.hpp>

#include "auth_service_component.hpp"

namespace {
using namespace USERVER_NAMESPACE::chaotic::openapi::server::dependencies::impl;

#define REGISTER_AUTH_HANDLER(tag) \
  [[maybe_unused]] bool kForceReg##tag = \
      (GetBuilders<handlers::auth::tag::HandlerTag>().emplace_back( \
           BuildAndStore<auth_service::AuthServiceComponent&, void, \
                         handlers::auth::tag::HandlerTag>), \
       true)

REGISTER_AUTH_HANDLER(register_);
REGISTER_AUTH_HANDLER(login);
REGISTER_AUTH_HANDLER(refresh);
REGISTER_AUTH_HANDLER(logout);
REGISTER_AUTH_HANDLER(getcurrentuser);

#undef REGISTER_AUTH_HANDLER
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
          .Append<auth_service::AuthServiceComponent>()
          .Append<userver::components::Container<
              userver::chaotic::openapi::server::dependencies::Factories>>()
          .AppendComponentList(handlers::auth::ChaoticHandlersList());

  return userver::utils::DaemonMain(argc, argv, component_list);
}
