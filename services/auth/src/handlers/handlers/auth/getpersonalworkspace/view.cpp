#include "view.hpp"

#include <auth_service_component.hpp>
#include <library/cpp/auth/bearer_token.hpp>

namespace handlers::auth::getpersonalworkspace {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[auth_service::kAuthServiceDep];
  const auto token =
      ::auth::ParseBearerToken(request.Authorization.value_or(""));
  auth_service::UserRecord user;
  try {
    if (!token.ok()) {
      throw auth_service::AuthException(auth_service::AuthError::kUnauthorized,
                                        "invalid authorization");
    }
    user = service.GetUserFromAccessToken(token.token());
  } catch (const std::exception&) {
    Response401 result;
    result.body.code = "unauthorized";
    result.Cache_Control = "no-store";
    return result;
  }
  try {
    const auto id = service.GetPersonalWorkspace(user.id);
    Response200 result;
    result.body.id = id;
    result.body.owner_id = user.id;
    result.body.kind = decltype(result.body.kind)::kPersonal;
    result.body.role = decltype(result.body.role)::kOwner;
    result.Cache_Control = "no-store";
    return result;
  } catch (const auth_service::AuthException&) {
    Response403 result;
    result.body.code = "forbidden";
    result.Cache_Control = "no-store";
    return result;
  } catch (const std::exception&) {
    Response503 result;
    result.body.code = "unavailable";
    result.Cache_Control = "no-store";
    return result;
  }
}
}  // namespace handlers::auth::getpersonalworkspace
