#include "view.hpp"
#include <gateway_components.hpp>

#include <clients/gateway/exceptions.hpp>
#include <clients/gateway/requests.hpp>
#include <clients/gateway/responses.hpp>


namespace handlers::gateway::short_code::get {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext& context) {
  auto& client = deps[::gateway::kGatewayDep];
  const auto user_id = ::gateway::GetAuthenticatedUserId(context);

  const ::clients::gateway::short_code::get::Request client_request{
      .x_user_id = user_id,
      .short_code = std::move(request.short_code),
  };

  try {
    const auto response = client.ShortCodeGet(client_request);
    (void)response;
    return Response302{};
  } catch (const ::clients::gateway::short_code::get::Response404&) {
    throw Response404{};
  }
}

}  // namespace handlers::gateway::short_code::get
