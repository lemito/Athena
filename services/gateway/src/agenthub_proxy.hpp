#pragma once
#include <userver/clients/http/client.hpp>
#include <userver/server/handlers/http_handler_base.hpp>
namespace gateway {
class AgentHubProxy final : public userver::server::handlers::HttpHandlerBase {
 public:
  AgentHubProxy(const userver::components::ComponentConfig&,
                const userver::components::ComponentContext&);
  static userver::yaml_config::Schema GetStaticConfigSchema();
  std::string HandleRequestThrow(
      const userver::server::http::HttpRequest&,
      userver::server::request::RequestContext&) const override;

 private:
  userver::clients::http::Client& http_;
  std::string url_;
};
}  // namespace gateway
