#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace auth {

struct AuthContext final {
  std::string user_id;
  std::string issuer;
  std::string audience;
  std::string session_id;
  std::vector<std::string> scopes;
};

enum class TokenVerificationError {
  kMalformed,
  kWrongAlgorithm,
  kMissingClaim,
  kInvalidToken,
};

class TokenVerificationResult final {
 public:
  static TokenVerificationResult Success(AuthContext context);
  static TokenVerificationResult Failure(TokenVerificationError error);

  bool ok() const noexcept { return context_.has_value(); }
  const AuthContext& context() const noexcept { return *context_; }
  TokenVerificationError error() const noexcept { return error_; }

 private:
  TokenVerificationResult(std::optional<AuthContext> context, TokenVerificationError error)
      : context_(std::move(context)), error_(error) {}

  std::optional<AuthContext> context_;
  TokenVerificationError error_;
};

struct TokenVerificationPolicy final {
  std::string issuer;
  std::string audience;
  std::string public_key_pem;
};

class TokenVerifier final {
 public:
  explicit TokenVerifier(TokenVerificationPolicy policy);

  TokenVerificationResult Verify(std::string_view token) const;

 private:
  TokenVerificationPolicy policy_;
};

}  // namespace auth
