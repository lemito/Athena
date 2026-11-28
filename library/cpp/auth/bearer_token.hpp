#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace auth {

enum class BearerTokenError {
  kMissing,
  kMalformed,
  kWrongScheme,
  kEmptyToken,
};

class BearerTokenResult final {
 public:
  static BearerTokenResult Success(std::string token);
  static BearerTokenResult Failure(BearerTokenError error);

  bool ok() const noexcept { return token_.has_value(); }
  const std::string& token() const noexcept { return *token_; }
  BearerTokenError error() const noexcept { return error_; }

 private:
  BearerTokenResult(std::optional<std::string> token, BearerTokenError error)
      : token_(std::move(token)), error_(error) {}

  std::optional<std::string> token_;
  BearerTokenError error_;
};

BearerTokenResult ParseBearerToken(std::string_view authorization);

}  // namespace auth
