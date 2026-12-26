#include "view.hpp"

#include <clients/gateway/exceptions.hpp>
#include <clients/gateway/requests.hpp>
#include <clients/gateway/responses.hpp>
#include <auth_checker.hpp>
#include <clients/gateway/client.hpp>
#include <handlers/gateway/links/get/handler.hpp>

namespace handlers::gateway::links::get {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext& context) {
  const auto* principal = context.GetDataOptional(::gateway::kPrincipal);
  const auto* authorization = context.GetDataOptional(::gateway::kAuthorizationHeader);
  if (!principal || principal->user_id.empty() || !authorization || authorization->empty()) {
    return Response401{};
  }

  auto& client = deps[::clients::gateway::kDependency];
  try {
    auto response = client.LinksGet({
        .Authorization = *authorization,
        .after = std::move(request.after),
        .limit = request.limit,
    });
    LinkPage page;
    page.next_cursor = std::move(response.body.next_cursor);
    for (auto& link : response.body.links) {
      page.links.push_back({
          .short_code = std::move(link.short_code),
          .short_link = std::move(link.short_link),
          .original_link = std::move(link.original_link),
          .clicks = link.clicks,
      });
    }
    return Response200{.body = std::move(page)};
  } catch (const ::clients::gateway::links::get::Response400&) {
    return Response400{};
  } catch (const ::clients::gateway::links::get::Response401&) {
    return Response401{};
  }
}

}  // namespace handlers::gateway::links::get
