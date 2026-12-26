#include "auth_checker.hpp"

#include <memory>

#include <userver/http/common_headers.hpp>

#include <library/cpp/auth/bearer_token.hpp>
#include "gateway_components.hpp"

namespace gateway {
namespace {

using userver::server::handlers::HandlerErrorCode;
using userver::server::handlers::auth::AuthCheckResult;

class JwtChecker final : public userver::server::handlers::auth::AuthCheckerBase {
 public:
  explicit JwtChecker(const ::auth::TokenVerifier& verifier) : verifier_(verifier) {}

  AuthCheckResult CheckAuth(const userver::server::http::HttpRequest& request,
                            userver::server::request::RequestContext& context) const override {
    const auto& authorization = request.GetHeader(userver::http::headers::kAuthorization);
    const auto token = ::auth::ParseBearerToken(authorization);
    if (!token.ok()) {
      return {AuthCheckResult::Status::kTokenNotFound, {}, {}, HandlerErrorCode::kUnauthorized};
    }
    const auto result = verifier_.Verify(token.token());
    if (!result.ok() || result.context().user_id.empty()) {
      return {AuthCheckResult::Status::kInvalidToken, {}, {}, HandlerErrorCode::kUnauthorized};
    }
    context.SetData(kPrincipal, result.context());
    context.SetData(kAuthorizationHeader, std::string(authorization));
    return {};
  }

  bool SupportsUserAuth() const noexcept override { return true; }

 private:
  const ::auth::TokenVerifier& verifier_;
};

}  // namespace

JwtCheckerFactory::JwtCheckerFactory(const userver::components::ComponentContext& context)
    : verifier_(context.FindComponent<GatewayComponent>().GetTokenVerifier()) {}

userver::server::handlers::auth::AuthCheckerBasePtr JwtCheckerFactory::MakeAuthChecker(
    const userver::server::handlers::auth::HandlerAuthConfig&) const {
  return std::make_shared<JwtChecker>(verifier_);
}

}  // namespace gateway
