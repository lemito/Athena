#include <userver/clients/dns/component.hpp>
#include <userver/clients/http/component_list.hpp>
#include <userver/components/component.hpp>
#include <userver/components/component_list.hpp>
#include <userver/components/minimal_server_component_list.hpp>
#include <userver/congestion_control/component.hpp>
#include <userver/grpc-reflection/reflection_service_component.hpp>
#include <userver/server/handlers/ping.hpp>
#include <userver/server/handlers/tests_control.hpp>
#include <userver/testsuite/testsuite_support.hpp>
#include <userver/ugrpc/server/component_list.hpp>
#include <userver/utils/daemon_run.hpp>
#include <userver/ydb/component.hpp>

#include <hello.hpp>
#include "components/link_shortener/LinkShortenerService.hpp"
#include "components/link_repository/LinkRepository.hpp"

int main(int argc, char* argv[]) {
    auto component_list =
        userver::components::MinimalServerComponentList()
            .Append<userver::server::handlers::Ping>()
            .Append<userver::components::TestsuiteSupport>()
            .AppendComponentList(userver::clients::http::ComponentList())
            .Append<userver::clients::dns::Component>()
            .Append<userver::server::handlers::TestsControl>()
            .AppendComponentList(userver::ugrpc::server::MinimalComponentList())
            .Append<userver::congestion_control::Component>()
            .Append<userver::ydb::YdbComponent>()
            .Append<link_short::Hello>()
            .Append<userver::grpc_reflection::ReflectionServiceComponent>()
            .Append<link_shortener::LinkRepository>()
            .Append<link_shortener::LinkShortenerComponent>();

    return userver::utils::DaemonMain(argc, argv, component_list);
}
