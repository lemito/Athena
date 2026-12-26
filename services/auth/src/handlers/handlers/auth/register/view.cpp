#include "view.hpp"

#include <auth_handlers_helpers.hpp>
#include <auth_service_component.hpp>

namespace handlers::auth::register_ {

Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[auth_service::kAuthServiceDep];
  try {
    return Response201{.body = auth_service::ToAuthResponse(
        service.Register(request.body.email, request.body.password,
                         request.body.invite_code))};
  } catch (const auth_service::AuthException& error) {
    if (error.error() == auth_service::AuthError::kForbidden) {
      Response403 response;
      response.body = auth_service::ToError("registration_closed", error.what());
      return response;
    }
    if (error.error() == auth_service::AuthError::kConflict) {
      Response409 response;
      response.body = auth_service::ToError("user_exists", error.what());
      return response;
    }
    if (error.error() == auth_service::AuthError::kInvalidInvite) {
      Response400 response;
      response.body = auth_service::ToError("invalid_invite", error.what());
      return response;
    }
    Response400 response;
    response.body = auth_service::ToError("invalid_request", error.what());
    return response;
  }
}

/*
std::string View::GetRequestBodyForLogging(const USERVER_NAMESPACE::formats::json::Value& body) {
    (void)body;
    return {};
}

std::string View::GetInvalidRequestBodyForLogging(const USERVER_NAMESPACE::server::http::HttpRequest& request) {
    (void)request;
    return {};
}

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

}  // namespace handlers::auth::register_
