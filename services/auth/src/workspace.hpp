#pragma once

#include <string>
#include <string_view>
#include <userver/server/handlers/http_handler_base.hpp>
#include <userver/ydb/table.hpp>
#include "auth_service_component.hpp"

namespace auth_service {
// Personal workspace provisioning shares the account transaction while the
// platform foundation is hosted in the auth process.
std::string EnsurePersonalWorkspace(userver::ydb::TxActor& tx,
                                    std::string_view user_id);

class WorkspaceHandler final
    : public userver::server::handlers::HttpHandlerBase {
 public:
  static constexpr std::string_view kName = "handler-personal-workspace";
  WorkspaceHandler(const userver::components::ComponentConfig&,
                   const userver::components::ComponentContext&);
  std::string HandleRequestThrow(
      const userver::server::http::HttpRequest&,
      userver::server::request::RequestContext&) const override;

 private:
  AuthServiceComponent& service_;
};
}  // namespace auth_service
