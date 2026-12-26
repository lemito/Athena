#include "view.hpp"

#include "components/link_repository/LinkRepository.hpp"
#include "link_service_component.hpp"
#include "request_auth.hpp"

namespace handlers::link_short::links_short_code::delete_ {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext&) {
  auto& repo = deps[link_shortener::kLinkRepoDep];

  const auto user_id = link_shortener::Authenticate(
      request.Authorization.value_or(""), deps[link_shortener::kLinkAuthDep]);
  if (!user_id) {
    return Response401{};
  }

  if (!repo.DeleteLink(request.short_code, *user_id))
    throw Response404{};

  return Response204{};
}

}  // namespace handlers::link_short::links_short_code::delete_
