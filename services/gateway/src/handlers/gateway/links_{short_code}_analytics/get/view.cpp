#include "view.hpp"

#include <auth_checker.hpp>
#include <clients/gateway/client.hpp>
#include <clients/gateway/exceptions.hpp>
#include <clients/gateway/requests.hpp>
#include <clients/gateway/responses.hpp>

namespace handlers::gateway::links_short_code_analytics::get {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext& context) {
  const auto* authorization = context.GetDataOptional(::gateway::kAuthorizationHeader);
  if (!authorization || authorization->empty()) return Response401{};
  try {
    const auto reply = deps[::clients::gateway::kDependency].LinksShortCodeAnalyticsGet({
        .Authorization = *authorization,
        .short_code = std::move(request.short_code),
        .from = std::move(request.from),
        .to = std::move(request.to),
    });
    LinkAnalytics body{
        .total = reply.body.total, .days = {}, .coverage_start = reply.body.coverage_start};
    for (const auto& day : reply.body.days) {
      body.days.push_back({.date = day.date, .clicks = day.clicks});
    }
    return Response200{.body = std::move(body)};
  } catch (const ::clients::gateway::links_short_code_analytics::get::Response400&) {
    return Response400{};
  } catch (const ::clients::gateway::links_short_code_analytics::get::Response401&) {
    return Response401{};
  } catch (const ::clients::gateway::links_short_code_analytics::get::Response404&) {
    return Response404{};
  } catch (const std::exception&) {
    return Response503{};
  }
}

}  // namespace handlers::gateway::links_short_code_analytics::get
