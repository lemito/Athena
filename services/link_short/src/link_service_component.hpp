#pragma once

#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/components/component_base.hpp>
#include <userver/yaml_config/schema.hpp>

#include <library/cpp/auth/token_verifier.hpp>

namespace link_shortener {

namespace deps = USERVER_NAMESPACE::chaotic::openapi::server::dependencies;

class LinkRepository;

extern const deps::FactoryTag<LinkRepository&> kLinkRepoDep;
extern const deps::FactoryTag<const ::auth::TokenVerifier&> kLinkAuthDep;

class LinkServiceComponent final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "link-service";

  static userver::yaml_config::Schema GetStaticConfigSchema();

  LinkServiceComponent(const userver::components::ComponentConfig& config,
                       const userver::components::ComponentContext& context);

 private:
  ::auth::TokenVerifier token_verifier_;
};

}  // namespace link_shortener
