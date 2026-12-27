#pragma once

#include <string>
#include <string_view>
#include <stdexcept>
#include <utility>

#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/components/component_base.hpp>
#include <userver/ydb/component.hpp>
#include <userver/ydb/table.hpp>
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

enum class AuthError { kInvalid, kInvalidInvite, kConflict, kUnauthorized, kForbidden };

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

  AuthTokens Register(std::string_view email, std::string_view password,
                      std::string_view invite_code);
  std::string GetPersonalWorkspace(std::string_view user_id);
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
  std::string HashToken(std::string_view token) const;
  std::string NewOpaqueToken() const;
  AuthTokens IssueTokens(const Account& account);
  std::string SignAccessToken(const UserRecord& user, const std::string& session_id) const;
  Account FindAccountByEmail(std::string_view email) const;
  void StoreAccount(const Account& account, std::string_view invite_hash);
  static void StoreRefreshToken(userver::ydb::TxActor& tx, std::string_view token_hash,
                                std::string_view user_id, std::string_view session_id,
                                std::string_view family_id);

  userver::engine::TaskProcessor& password_processor_;
  std::shared_ptr<userver::ydb::TableClient> table_client_;
  std::string private_key_;
  std::string public_key_;
  std::string issuer_;
  std::string audience_;
  std::string registration_mode_;
};

extern const deps::FactoryTag<AuthServiceComponent&> kAuthServiceDep;

}  // namespace auth_service
