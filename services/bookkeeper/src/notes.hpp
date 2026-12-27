#pragma once
#include <library/cpp/auth/token_verifier.hpp>
#include <userver/components/component_base.hpp>
#include <userver/server/handlers/http_handler_base.hpp>
#include "ytsaurus.hpp"

namespace bookkeeper {
class Notes final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "notes";
  Notes(const userver::components::ComponentConfig&,
        const userver::components::ComponentContext&);
  static userver::yaml_config::Schema GetStaticConfigSchema();
  Json Handle(const userver::server::http::HttpRequest&, int& status) const;
  void Ready() const {
    storage_.Ready();
  }

 private:
  auth::TokenVerifier verifier_;
  Ytsaurus storage_;
};
class Handler final : public userver::server::handlers::HttpHandlerBase {
 public:
  Handler(const userver::components::ComponentConfig&,
          const userver::components::ComponentContext&);
  std::string HandleRequestThrow(
      const userver::server::http::HttpRequest&,
      userver::server::request::RequestContext&) const override;

 private:
  const Notes& notes_;
};
}  // namespace bookkeeper
