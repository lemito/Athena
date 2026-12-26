#pragma once

#include <string>

#include <userver/server/handlers/auth/auth_checker_factory.hpp>
#include <userver/server/request/storage_context.hpp>

#include <library/cpp/auth/token_verifier.hpp>

namespace gateway {

inline const userver::utils::AnyStorageDataTag<
    userver::server::request::StorageContext, ::auth::AuthContext> kPrincipal;

inline const userver::utils::AnyStorageDataTag<
    userver::server::request::StorageContext, std::string> kAuthorizationHeader;

class JwtCheckerFactory final
    : public userver::server::handlers::auth::AuthCheckerFactoryBase {
 public:
  static constexpr std::string_view kAuthType = "jwt";

  explicit JwtCheckerFactory(const userver::components::ComponentContext& context);

  userver::server::handlers::auth::AuthCheckerBasePtr MakeAuthChecker(
      const userver::server::handlers::auth::HandlerAuthConfig&) const override;

 private:
  const ::auth::TokenVerifier& verifier_;
};

}  // namespace gateway
