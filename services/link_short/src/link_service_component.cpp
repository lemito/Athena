#include "link_service_component.hpp"

#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/components/container.hpp>

#include "components/link_repository/LinkRepository.hpp"

namespace link_shortener {

namespace deps = USERVER_NAMESPACE::chaotic::openapi::server::dependencies;

const deps::FactoryTag<LinkRepository&> kLinkRepoDep;

LinkServiceComponent::LinkServiceComponent(
    const userver::components::ComponentConfig& config,
    const userver::components::ComponentContext& context)
    : ComponentBase(config, context) {
  auto& repo = context.FindComponent<LinkRepository>();
  auto& factories =
      context
          .FindComponent<
              USERVER_NAMESPACE::components::Container<deps::Factories>>()
          .Get();

  factories.Register([ptr = &repo]() -> LinkRepository& { return *ptr; });
}

}  // namespace link_shortener
