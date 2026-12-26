#pragma once

#include <userver/clients/http/client.hpp>
#include <userver/server/handlers/http_handler_base.hpp>

namespace gateway {

class AuthProxy final : public userver::server::handlers::HttpHandlerBase {
 public:
  static constexpr std::string_view kName = "handler-auth-proxy";

  AuthProxy(const userver::components::ComponentConfig& config,
            const userver::components::ComponentContext& context);
  static userver::yaml_config::Schema GetStaticConfigSchema();

  std::string HandleRequestThrow(const userver::server::http::HttpRequest& request,
                                 userver::server::request::RequestContext&) const override;

 private:
  userver::clients::http::Client& client_;
  std::string auth_url_;
  std::string public_origin_;
  std::string registration_mode_;
};

}  // namespace gateway
