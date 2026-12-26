#include "view.hpp"

#include <auth_service_component.hpp>
#include <library/cpp/auth/bearer_token.hpp>

namespace handlers::auth::getcurrentuser {

Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[auth_service::kAuthServiceDep];
  const auto token = ::auth::ParseBearerToken(request.Authorization.value_or(""));
  if (!token.ok()) {
    Response401 response;
    response.body = {.code = "unauthorized", .message = "invalid authorization header"};
    return response;
  }
  try {
    const auto user = service.GetUserFromAccessToken(token.token());
    return Response200{.body = {.id = user.id, .email = user.email}};
  } catch (const std::exception& error) {
    Response401 response;
    response.body = {.code = "unauthorized", .message = error.what()};
    return response;
  }
}

/*

std::string View::GetResponseForLogging(
    const Response& response,
    const std::string& serialized_response,
    RequestContext& context) {
    (void)response;
    (void)serialized_response;
    (void)context;
    return {};
}
*/

}  // namespace handlers::auth::getcurrentuser
