#include "view.hpp"

#include <auth_handlers_helpers.hpp>
#include <auth_service_component.hpp>

namespace handlers::auth::logout {

Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[auth_service::kAuthServiceDep];
  try {
    service.Logout(request.body.refresh_token);
    return Response204{};
  } catch (const auth_service::AuthException& error) {
    Response401 response;
    response.body = auth_service::ToError("invalid_refresh_token", error.what());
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

}  // namespace handlers::auth::logout
