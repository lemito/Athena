#include "token_verifier.hpp"

#include <jwt-cpp/jwt.h>

#include <stdexcept>
#include <utility>

namespace auth {
namespace {

bool HasRequiredClaims(const auto& decoded) {
  return decoded.has_issuer() && decoded.has_subject() && decoded.has_audience() &&
         decoded.has_expires_at() && decoded.has_id() && decoded.has_payload_claim("sid");
}

std::vector<std::string> ReadScopes(const auto& decoded) {
  if (!decoded.has_payload_claim("scope")) {
    return {};
  }
  const auto scope = decoded.get_payload_claim("scope").as_string();
  std::vector<std::string> scopes;
  std::string current;
  for (const char value : scope) {
    if (value == ' ') {
      if (!current.empty()) {
        scopes.push_back(std::move(current));
        current.clear();
      }
    } else {
      current.push_back(value);
    }
  }
  if (!current.empty()) {
    scopes.push_back(std::move(current));
  }
  return scopes;
}

}  // namespace

TokenVerificationResult TokenVerificationResult::Success(AuthContext context) {
  return TokenVerificationResult(std::move(context), TokenVerificationError::kMalformed);
}

TokenVerificationResult TokenVerificationResult::Failure(TokenVerificationError error) {
  return TokenVerificationResult(std::nullopt, error);
}

TokenVerifier::TokenVerifier(TokenVerificationPolicy policy) : policy_(std::move(policy)) {}

TokenVerificationResult TokenVerifier::Verify(std::string_view token) const {
  try {
    const auto decoded = jwt::decode(std::string(token));
    if (decoded.get_algorithm() != "RS256") {
      return TokenVerificationResult::Failure(TokenVerificationError::kWrongAlgorithm);
    }
    if (!HasRequiredClaims(decoded)) {
      return TokenVerificationResult::Failure(TokenVerificationError::kMissingClaim);
    }

    auto verifier = jwt::verify()
                        .allow_algorithm(jwt::algorithm::rs256(policy_.public_key_pem))
                        .with_issuer(policy_.issuer)
                        .with_audience(policy_.audience)
                        .with_id(decoded.get_id());
    verifier.verify(decoded);

    AuthContext context{
        .user_id = decoded.get_subject(),
        .issuer = decoded.get_issuer(),
        .audience = *decoded.get_audience().begin(),
        .session_id = decoded.get_payload_claim("sid").as_string(),
        .scopes = ReadScopes(decoded),
    };
    return TokenVerificationResult::Success(std::move(context));
  } catch (const std::invalid_argument&) {
    return TokenVerificationResult::Failure(TokenVerificationError::kMalformed);
  } catch (const std::exception&) {
    return TokenVerificationResult::Failure(TokenVerificationError::kInvalidToken);
  }
}

}  // namespace auth
