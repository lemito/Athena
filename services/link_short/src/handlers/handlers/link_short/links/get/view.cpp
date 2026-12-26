#include "view.hpp"

#include "components/link_repository/LinkRepository.hpp"
#include "link_service_component.hpp"
#include "request_auth.hpp"

namespace handlers::link_short::links::get {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext&) {
  const auto user_id = link_shortener::Authenticate(
      request.Authorization.value_or(""), deps[link_shortener::kLinkAuthDep]);
  if (!user_id) {
    return Response401{};
  }
  const auto limit = request.limit.value_or(25);
  const auto after = request.after.value_or("");
  if (limit < 1 || limit > 100 || after.size() > 128) {
    return Response400{};
  }

  auto& repo = deps[link_shortener::kLinkRepoDep];
  const auto page_size = static_cast<std::size_t>(limit);
  auto rows = repo.ListLinks(*user_id, after, page_size + 1);
  LinkPage page;
  if (rows.size() > page_size) {
    rows.pop_back();
    page.next_cursor = rows.back().id;
  }
  for (auto& row : rows) {
    page.links.push_back({
        .short_code = row.short_code,
        .short_link = repo.PublicLink(row.short_code),
        .original_link = std::move(row.long_url),
        .clicks = row.clicks,
    });
  }
  return Response200{.body = std::move(page)};
}

}  // namespace handlers::link_short::links::get
