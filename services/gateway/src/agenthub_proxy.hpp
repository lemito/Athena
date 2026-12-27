#pragma once

#include <library/cpp/openapi/proxy.hpp>
#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/clients/http/client.hpp>
#include <userver/components/component_base.hpp>

namespace gateway {
class AgentHubProxy final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "agenthub-proxy";
  AgentHubProxy(const userver::components::ComponentConfig&,
                const userver::components::ComponentContext&);
  static userver::yaml_config::Schema GetStaticConfigSchema();

  template <typename Response, typename Request, typename Serialize>
  Response Forward(const Request& request, Serialize serialize,
                   std::string_view operation) const {
    return athena::openapi::Proxy<Response>(http_, url_, request, serialize,
                                            operation,
                                            R"({"code":"unavailable"})");
  }

 private:
  userver::clients::http::Client& http_;
  std::string url_;
};
inline constexpr userver::chaotic::openapi::server::dependencies::FactoryTag<
    const AgentHubProxy&>
    kAgentHubProxy;
}  // namespace gateway
