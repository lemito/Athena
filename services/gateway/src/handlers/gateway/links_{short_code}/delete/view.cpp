#include "view.hpp"
#include <gateway_components.hpp>

#include <clients/gateway/exceptions.hpp>
#include <clients/gateway/requests.hpp>
#include <clients/gateway/responses.hpp>
#include <utility>
#include "handlers/gateway/links_{short_code}/delete/responses.hpp"


namespace handlers::gateway::links_short_code::delete_ {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext& context) {
  auto& client = deps[::gateway::kGatewayDep];
  const auto user_id = ::gateway::GetAuthenticatedUserId(context);

  const ::clients::gateway::links_short_code::delete_::Request client_request{
      .x_user_id = user_id,
      .short_code = std::move(request.short_code)};

  try {
    [[maybe_unused]] const auto response =
        client.LinksShortCodeDelete(client_request);
    return Response204{};
  } catch (const ::clients::gateway::links_short_code::delete_::Response404&) {
    throw Response404{};
  } catch (const ::clients::gateway::links_short_code::delete_::Response401&) {
    throw Response401{};
  }
}
}  // namespace handlers::gateway::links_short_code::delete_
