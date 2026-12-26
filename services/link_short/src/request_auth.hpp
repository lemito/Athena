#pragma once

#include <optional>
#include <string>
#include <string_view>

#include <library/cpp/auth/bearer_token.hpp>
#include <library/cpp/auth/token_verifier.hpp>

namespace link_shortener {

inline std::optional<std::string> Authenticate(
    std::string_view authorization, const ::auth::TokenVerifier& verifier) {
  const auto token = ::auth::ParseBearerToken(authorization);
  if (!token.ok()) {
    return std::nullopt;
  }
  const auto result = verifier.Verify(token.token());
  if (!result.ok() || result.context().user_id.empty()) {
    return std::nullopt;
  }
  return result.context().user_id;
}

}  // namespace link_shortener
