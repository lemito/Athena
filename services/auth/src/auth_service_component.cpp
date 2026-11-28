#include "auth_service_component.hpp"

#include <jwt-cpp/jwt.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <chrono>
#include <array>
#include <iomanip>
#include <sstream>
#include <utility>

#include <userver/components/container.hpp>
#include <userver/yaml_config/merge_schemas.hpp>

namespace auth_service {
namespace {

constexpr int kPbkdf2Iterations = 210'000;
constexpr int kPbkdf2OutputBytes = 32;

std::string ToHex(const unsigned char* data, std::size_t size) {
  std::ostringstream out;
  out << std::hex << std::setfill('0');
  for (std::size_t i = 0; i < size; ++i) {
    out << std::setw(2) << static_cast<unsigned int>(data[i]);
  }
  return out.str();
}

std::string NewRandomHex(std::size_t bytes) {
  std::string value(bytes, '\0');
  if (RAND_bytes(reinterpret_cast<unsigned char*>(value.data()), static_cast<int>(bytes)) != 1) {
    throw std::runtime_error("secure random generation failed");
  }
  return ToHex(reinterpret_cast<const unsigned char*>(value.data()), bytes);
}

}  // namespace

namespace deps = USERVER_NAMESPACE::chaotic::openapi::server::dependencies;

const deps::FactoryTag<AuthServiceComponent&> kAuthServiceDep;

userver::yaml_config::Schema AuthServiceComponent::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<
      userver::components::ComponentBase>(R"(
type: object
description: Athena authentication service
additionalProperties: false
properties:
    private-key:
        type: string
        description: RS256 private key in PEM format
    issuer:
        type: string
        description: JWT issuer
    audience:
        type: string
        description: JWT audience
)");
}

AuthServiceComponent::AuthServiceComponent(
    const userver::components::ComponentConfig& config,
    const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      private_key_(config["private-key"].As<std::string>()),
      issuer_(config["issuer"].As<std::string>()),
      audience_(config["audience"].As<std::string>()) {
  auto& factories =
      context
          .FindComponent<
              USERVER_NAMESPACE::components::Container<deps::Factories>>()
          .Get();
  factories.Register([this]() -> AuthServiceComponent& { return *this; });
}

std::string AuthServiceComponent::HashPassword(std::string_view password,
                                                std::string_view salt) const {
  std::array<unsigned char, kPbkdf2OutputBytes> output{};
  if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()),
                        reinterpret_cast<const unsigned char*>(salt.data()),
                        static_cast<int>(salt.size()), kPbkdf2Iterations,
                        EVP_sha256(), output.size(), output.data()) != 1) {
    throw std::runtime_error("password hashing failed");
  }
  return ToHex(output.data(), output.size());
}

std::string AuthServiceComponent::NewOpaqueToken() const { return NewRandomHex(32); }

const AuthServiceComponent::Account& AuthServiceComponent::FindAccountByEmail(
    std::string_view email) const {
  const auto it = accounts_by_email_.find(std::string(email));
  if (it == accounts_by_email_.end()) {
    throw AuthException(AuthError::kUnauthorized, "invalid credentials");
  }
  return it->second;
}

const AuthServiceComponent::Account& AuthServiceComponent::FindAccountById(
    std::string_view id) const {
  const auto it = accounts_by_id_.find(std::string(id));
  if (it == accounts_by_id_.end()) {
    throw AuthException(AuthError::kUnauthorized, "invalid session");
  }
  return it->second;
}

AuthTokens AuthServiceComponent::Register(std::string_view email,
                                          std::string_view password) {
  if (email.empty() || password.size() < 12) {
    throw AuthException(AuthError::kInvalid, "invalid registration data");
  }
  std::lock_guard lock(mutex_);
  if (accounts_by_email_.contains(std::string(email))) {
    throw AuthException(AuthError::kConflict, "user already exists");
  }

  Account account{
      .user = {.id = NewOpaqueToken().substr(0, 16), .email = std::string(email)},
      .salt = NewOpaqueToken(),
      .password_hash = {},
  };
  account.password_hash = HashPassword(password, account.salt);
  accounts_by_id_.emplace(account.user.id, account);
  accounts_by_email_.emplace(account.user.email, account);
  return IssueTokens(account);
}

AuthTokens AuthServiceComponent::IssueTokens(const Account& account) {
  const auto refresh_token = NewOpaqueToken();
  const auto session_id = NewOpaqueToken().substr(0, 32);
  const auto now = std::chrono::system_clock::now();
  const auto access_token =
      jwt::create()
          .set_issuer(issuer_)
          .set_subject(account.user.id)
          .set_audience(audience_)
          .set_issued_at(now)
          .set_expires_at(now + std::chrono::minutes(15))
          .set_id(NewOpaqueToken().substr(0, 32))
          .set_payload_claim("sid", jwt::claim(session_id))
          .sign(jwt::algorithm::rs256("", private_key_));
  refresh_to_user_[refresh_token] = account.user.id;
  return AuthTokens{account.user, access_token, refresh_token, 900};
}

AuthTokens AuthServiceComponent::Login(std::string_view email,
                                       std::string_view password) {
  std::lock_guard lock(mutex_);
  const auto& account = FindAccountByEmail(email);
  if (HashPassword(password, account.salt) != account.password_hash) {
    throw AuthException(AuthError::kUnauthorized, "invalid credentials");
  }
  return IssueTokens(account);
}

AuthTokens AuthServiceComponent::Refresh(std::string_view refresh_token) {
  std::lock_guard lock(mutex_);
  const auto it = refresh_to_user_.find(std::string(refresh_token));
  if (it == refresh_to_user_.end()) {
    throw AuthException(AuthError::kUnauthorized, "invalid refresh token");
  }
  const auto& account = FindAccountById(it->second);
  refresh_to_user_.erase(it);
  return IssueTokens(account);
}

void AuthServiceComponent::Logout(std::string_view refresh_token) {
  std::lock_guard lock(mutex_);
  if (refresh_to_user_.erase(std::string(refresh_token)) == 0) {
    throw AuthException(AuthError::kUnauthorized, "invalid refresh token");
  }
}

UserRecord AuthServiceComponent::GetUserFromAccessToken(
    std::string_view access_token) {
  const auto decoded = jwt::decode(std::string(access_token));
  jwt::verify()
      .allow_algorithm(jwt::algorithm::rs256(private_key_, ""))
      .with_issuer(issuer_)
      .with_audience(audience_)
      .verify(decoded);
  std::lock_guard lock(mutex_);
  return FindAccountById(decoded.get_subject()).user;
}

}  // namespace auth_service
