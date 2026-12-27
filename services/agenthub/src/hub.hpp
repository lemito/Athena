#pragma once
#include <library/cpp/auth/token_verifier.hpp>
#include <userver/clients/http/client.hpp>
#include <userver/components/component_base.hpp>
#include <userver/formats/json/value.hpp>
#include <userver/server/handlers/http_handler_base.hpp>
#include <userver/ydb/table.hpp>

namespace agenthub {
class Hub final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "agenthub";
  Hub(const userver::components::ComponentConfig&,
      const userver::components::ComponentContext&);
  static userver::yaml_config::Schema GetStaticConfigSchema();
  userver::formats::json::Value Handle(
      const userver::server::http::HttpRequest&, int& status) const;

 private:
  auth::TokenVerifier verifier_;
  userver::clients::http::Client& http_;
  std::string auth_url_;
  std::shared_ptr<userver::ydb::TableClient> table_;
};
class Handler final : public userver::server::handlers::HttpHandlerBase {
 public:
  Handler(const userver::components::ComponentConfig&,
          const userver::components::ComponentContext&);
  std::string HandleRequestThrow(
      const userver::server::http::HttpRequest&,
      userver::server::request::RequestContext&) const override;

 private:
  const Hub& hub_;
};
}  // namespace agenthub
