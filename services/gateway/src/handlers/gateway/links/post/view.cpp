#include "view.hpp"

#include <exception>
#include <gateway_components.hpp>

#include <clients/gateway/exceptions.hpp>
#include <clients/gateway/requests.hpp>
#include <clients/gateway/responses.hpp>
#include <handlers/gateway/links/post/handler.hpp>


namespace handlers::gateway::links::post {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext& context) {
  auto& client = deps[::gateway::kGatewayDep];
  const auto user_id = ::gateway::GetAuthenticatedUserId(context);

  const ::clients::gateway::links::post::Request client_request{
      .x_user_id = user_id,
      .body =
          ::clients::gateway::CreateLinkRequest{
              .original_link = std::move(request.body.original_link),
          },
  };

  try {
    /**
     * TODO: 
     */
  } catch (const std::exception& e) {
  }

  try {
    const auto response = client.LinksPost(client_request);
    return Response201{
        .body =
            ::handlers::gateway::CreateLinkResponse{
                .short_code = response.body.short_code,
                .short_link = response.body.short_link,
            },
    };
  } catch (const ::clients::gateway::links::post::Response400&) {
    throw Response400{};
  } catch (const ::clients::gateway::links::post::Response401&) {
    throw Response401{};
  }
}

}  // namespace handlers::gateway::links::post
