#include "view.hpp"

#include <stdexcept>

#include "components/link_repository/LinkRepository.hpp"
#include "link_service_component.hpp"
#include "request_auth.hpp"

namespace handlers::link_short::links::post {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext&) {
  const auto user_id = link_shortener::Authenticate(
      request.Authorization.value_or(""), deps[link_shortener::kLinkAuthDep]);
  if (!user_id) {
    return Response401{};
  }

  auto& repo = deps[link_shortener::kLinkRepoDep];
  try {
    auto code = repo.CreateLink(request.body.original_link, *user_id);
    return Response201{.body = {.short_code = code, .short_link = repo.PublicLink(code)}};
  } catch (const link_shortener::LinkQuotaExceeded&) {
    return Response429{};
  } catch (const std::invalid_argument&) {
    return Response400{};
  }
}

}  // namespace handlers::link_short::links::post
