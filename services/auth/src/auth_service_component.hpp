#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/components/component_base.hpp>
#include <userver/yaml_config/schema.hpp>

namespace auth_service {

namespace deps = USERVER_NAMESPACE::chaotic::openapi::server::dependencies;

struct UserRecord final {
  std::string id;
  std::string email;
};

struct AuthTokens final {
  UserRecord user;
  std::string access_token;
  std::string refresh_token;
  int expires_in{900};
};

enum class AuthError { kInvalid, kConflict, kUnauthorized };

class AuthException final : public std::runtime_error {
 public:
  AuthException(AuthError error, std::string message)
      : std::runtime_error(std::move(message)), error_(error) {}

  AuthError error() const noexcept { return error_; }

 private:
  AuthError error_;
};

class AuthServiceComponent final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "auth-service";

  AuthServiceComponent(const userver::components::ComponentConfig& config,
                       const userver::components::ComponentContext& context);

  static userver::yaml_config::Schema GetStaticConfigSchema();

  AuthTokens Register(std::string_view email, std::string_view password);
  AuthTokens Login(std::string_view email, std::string_view password);
  AuthTokens Refresh(std::string_view refresh_token);
  void Logout(std::string_view refresh_token);
  UserRecord GetUserFromAccessToken(std::string_view access_token);

 private:
  struct Account final {
    UserRecord user;
    std::string salt;
    std::string password_hash;
  };

  std::string HashPassword(std::string_view password, std::string_view salt) const;
  std::string NewOpaqueToken() const;
  AuthTokens IssueTokens(const Account& account);
  const Account& FindAccountByEmail(std::string_view email) const;
  const Account& FindAccountById(std::string_view id) const;

  std::string private_key_;
  std::string issuer_;
  std::string audience_;
  mutable std::mutex mutex_;
  std::unordered_map<std::string, Account> accounts_by_email_;
  std::unordered_map<std::string, std::string> refresh_to_user_;
  std::unordered_map<std::string, Account> accounts_by_id_;
};

extern const deps::FactoryTag<AuthServiceComponent&> kAuthServiceDep;

}  // namespace auth_service
