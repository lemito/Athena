#include "view.hpp"

#include <exception>
#include <auth_checker.hpp>
#include <gateway_components.hpp>

#include <clients/gateway/exceptions.hpp>
#include <clients/gateway/requests.hpp>
#include <clients/gateway/responses.hpp>
#include <handlers/gateway/links/post/handler.hpp>


namespace handlers::gateway::links::post {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext& context) {
  auto& client = deps[::gateway::kLinkWrites];
  const auto* principal = context.GetDataOptional(::gateway::kPrincipal);
  const auto* authorization = context.GetDataOptional(::gateway::kAuthorizationHeader);
  if (!principal || principal->user_id.empty() || !authorization || authorization->empty()) {
    return Response401{};
  }

  const ::clients::gateway::links::post::Request client_request{
      .Authorization = *authorization,
      .body =
          ::clients::gateway::CreateLinkRequest{
              .original_link = std::move(request.body.original_link),
          },
  };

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
  } catch (const ::clients::gateway::links::post::Response429&) {
    return Response429{};
  } catch (const ::clients::gateway::links::post::Response401&) {
    throw Response401{};
  }
}

}  // namespace handlers::gateway::links::post
