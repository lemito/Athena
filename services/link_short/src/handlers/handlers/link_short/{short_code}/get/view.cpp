#include "view.hpp"

#include "components/link_repository/LinkRepository.hpp"
#include "link_service_component.hpp"

namespace handlers::link_short::short_code::get {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext& context) {
  (void)context;
  auto& repo = deps[link_shortener::kLinkRepoDep];

  auto link = repo.GetLink(request.short_code);
  if (!link) throw Response404{};

  (void)link;
  return Response302{};
}

}  // namespace handlers::link_short::short_code::get
