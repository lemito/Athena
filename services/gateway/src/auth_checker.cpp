#include "auth_checker.hpp"

#include <memory>
#include <utility>

namespace gateway {
namespace {

class JwtBearerChecker final
    : public userver::chaotic::openapi::server::BearerAuthChecker {
 public:
  explicit JwtBearerChecker(const ::auth::TokenVerifier& verifier)
      : verifier_(verifier) {}

  std::optional<userver::chaotic::openapi::server::BearerTokenData>
  VerifyToken(std::string_view token) const override {
    const auto result = verifier_.Verify(token);
    if (!result.ok()) {
      return std::nullopt;
    }

    userver::chaotic::openapi::server::BearerTokenData data;
    data.subject = result.context().user_id;
    data.claims.emplace("iss", result.context().issuer);
    data.claims.emplace("aud", result.context().audience);
    data.claims.emplace("sid", result.context().session_id);
    data.bearer_format = "JWT";
    return data;
  }

 private:
  const ::auth::TokenVerifier& verifier_;
};

}  // namespace

JwtBearerCheckerComponent::JwtBearerCheckerComponent(
    const userver::components::ComponentConfig& config,
    const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      gateway_component_(context.FindComponent<GatewayComponent>()) {}

std::unique_ptr<userver::chaotic::openapi::server::BearerAuthChecker>
JwtBearerCheckerComponent::Create(
    const userver::components::ComponentConfig&,
    const userver::components::ComponentContext&) {
  return std::make_unique<JwtBearerChecker>(
      gateway_component_.GetTokenVerifier());
}

}  // namespace gateway
