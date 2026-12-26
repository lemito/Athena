#pragma once

#include <userver/clients/http/client.hpp>
#include <userver/server/handlers/http_handler_base.hpp>

namespace gateway {

class Readiness final : public userver::server::handlers::HttpHandlerBase {
 public:
  static constexpr std::string_view kName = "handler-readiness";
  Readiness(const userver::components::ComponentConfig& config,
            const userver::components::ComponentContext& context);
  static userver::yaml_config::Schema GetStaticConfigSchema();

  std::string HandleRequestThrow(const userver::server::http::HttpRequest& request,
                                 userver::server::request::RequestContext&) const override;

 private:
  bool IsReady(const std::string& base_url) const;

  userver::clients::http::Client& client_;
  std::string auth_url_;
  std::string link_short_url_;
};

}  // namespace gateway
