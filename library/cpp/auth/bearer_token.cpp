#include "bearer_token.hpp"

#include <algorithm>
#include <cctype>
#include <ranges>
#include <utility>

namespace auth {
namespace {

constexpr std::string_view kBearerScheme = "Bearer";

bool IsAsciiCaseInsensitiveEqual(std::string_view lhs, std::string_view rhs) {
  return lhs.size() == rhs.size() && std::ranges::equal(lhs, rhs, [](char left, char right) {
    return std::tolower(static_cast<unsigned char>(left)) ==
           std::tolower(static_cast<unsigned char>(right));
  });
}

}  // namespace

BearerTokenResult BearerTokenResult::Success(std::string token) {
  return BearerTokenResult(std::move(token), BearerTokenError::kMissing);
}

BearerTokenResult BearerTokenResult::Failure(BearerTokenError error) {
  return BearerTokenResult(std::nullopt, error);
}

BearerTokenResult ParseBearerToken(std::string_view authorization) {
  if (authorization.empty()) {
    return BearerTokenResult::Failure(BearerTokenError::kMissing);
  }

  const auto separator = authorization.find(' ');
  if (separator == std::string_view::npos) {
    return BearerTokenResult::Failure(BearerTokenError::kMalformed);
  }

  if (!IsAsciiCaseInsensitiveEqual(authorization.substr(0, separator), kBearerScheme)) {
    return BearerTokenResult::Failure(BearerTokenError::kWrongScheme);
  }

  auto token = authorization.substr(separator + 1);
  while (!token.empty() && token.front() == ' ') {
    token.remove_prefix(1);
  }
  if (token.empty()) {
    return BearerTokenResult::Failure(BearerTokenError::kEmptyToken);
  }
  if (token.back() == ' ' || token.find(' ') != std::string_view::npos) {
    return BearerTokenResult::Failure(BearerTokenError::kMalformed);
  }

  return BearerTokenResult::Success(std::string(token));
}

}  // namespace auth
