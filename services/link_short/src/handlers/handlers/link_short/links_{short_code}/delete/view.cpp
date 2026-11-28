#include "view.hpp"

#include "components/link_repository/LinkRepository.hpp"
#include "link_service_component.hpp"

namespace handlers::link_short::links_short_code::delete_ {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext& context) {
  (void)context;
  auto& repo = deps[link_shortener::kLinkRepoDep];

  std::string_view userId = request.x_user_id;
  if (userId.empty()) {
    return Response401{};
  }

  if (!repo.DeleteLink(request.short_code, request.x_user_id))
    throw Response404{};

  return Response204{};
}

}  // namespace handlers::link_short::links_short_code::delete_
