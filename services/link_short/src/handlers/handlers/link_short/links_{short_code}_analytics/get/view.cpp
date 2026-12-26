#include "view.hpp"

#include "analytics.hpp"
#include "components/link_repository/LinkRepository.hpp"
#include "link_service_component.hpp"
#include "request_auth.hpp"

namespace handlers::link_short::links_short_code_analytics::get {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext&) {
  const auto user = link_shortener::Authenticate(
      request.Authorization.value_or(""), deps[link_shortener::kLinkAuthDep]);
  if (!user) return Response401{};
  try {
    link_shortener::ValidateAnalyticsPeriod(request.from, request.to);
  } catch (const std::invalid_argument&) {
    return Response400{};
  }
  try {
    const auto link = deps[link_shortener::kLinkRepoDep].OwnedLinkId(request.short_code, *user);
    if (!link) return Response404{};
    const auto report = deps[link_shortener::kAnalyticsDep].Read(*link, request.from, request.to);
    LinkAnalytics body{.total = report.total, .days = {}, .coverage_start = report.coverage_start};
    for (const auto& day : report.days) {
      body.days.push_back({.date = day.date, .clicks = static_cast<std::int64_t>(day.clicks)});
    }
    return Response200{.body = std::move(body)};
  } catch (const std::exception&) {
    return Response503{};
  }
}

}  // namespace handlers::link_short::links_short_code_analytics::get
