#pragma once

#include <handlers/auth/openapi.hpp>
#include "auth_service_component.hpp"
#include <string_view>

namespace auth_service {

inline ::handlers::auth::AuthResponse ToAuthResponse(const AuthTokens& tokens) {
  return {
      .access_token = tokens.access_token,
      .refresh_token = tokens.refresh_token,
      .token_type = ::handlers::auth::AuthResponse::Token_Type::kBearer,
      .expires_in = tokens.expires_in,
      .user = {.id = tokens.user.id, .email = tokens.user.email},
  };
}

inline ::handlers::auth::ErrorResponse ToError(std::string_view code,
                                               std::string_view message) {
  return {.code = std::string(code), .message = std::string(message)};
}

}  // namespace auth_service
