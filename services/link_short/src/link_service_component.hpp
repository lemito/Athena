#pragma once

#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/components/component_base.hpp>

namespace link_shortener {

namespace deps = USERVER_NAMESPACE::chaotic::openapi::server::dependencies;

class LinkRepository;

extern const deps::FactoryTag<LinkRepository&> kLinkRepoDep;

class LinkServiceComponent final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "link-service";

  LinkServiceComponent(const userver::components::ComponentConfig& config,
                       const userver::components::ComponentContext& context);
};

}  // namespace link_shortener
