#include "auth_service_component.hpp"

#include <jwt-cpp/jwt.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <array>
#include <chrono>
#include <iomanip>
#include <optional>
#include <sstream>
#include <utility>

#include <userver/components/component_context.hpp>
#include <userver/components/container.hpp>
#include <userver/formats/json/value_builder.hpp>
#include <userver/ydb/query.hpp>
#include <userver/ydb/types.hpp>
#include <userver/yaml_config/merge_schemas.hpp>

namespace auth_service {
namespace {

constexpr int kPbkdf2Iterations = 210'000;
constexpr int kPbkdf2OutputBytes = 32;
constexpr auto kRefreshLifetime = std::chrono::hours{24 * 30};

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
    public-key:
        type: string
        description: RS256 public key in PEM format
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
      table_client_(context.FindComponent<userver::ydb::YdbComponent>().GetTableClient(
          "sampledb")),
      private_key_(config["private-key"].As<std::string>()),
      public_key_(config["public-key"].As<std::string>()),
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

std::string AuthServiceComponent::HashToken(std::string_view token) const {
  std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
  unsigned int digest_size = 0;
  if (EVP_Digest(token.data(), token.size(), digest.data(), &digest_size,
                 EVP_sha256(), nullptr) != 1) {
    throw std::runtime_error("token hashing failed");
  }
  return ToHex(digest.data(), digest_size);
}

std::string AuthServiceComponent::NewOpaqueToken() const { return NewRandomHex(32); }

void AuthServiceComponent::StoreAccount(const Account& account) {
  const auto now = std::chrono::system_clock::now();
  const auto event_id = NewOpaqueToken();
  userver::formats::json::ValueBuilder payload;
  payload["user_id"] = account.user.id;
  payload["email"] = account.user.email;
  const auto payload_json = userver::formats::json::ToString(payload.ExtractValue());
  table_client_->RetryTx("create_auth_user", {}, [&](userver::ydb::TxActor& tx) {
    tx.Execute(
        userver::ydb::Query(
            "DECLARE $id AS Utf8; DECLARE $email AS Utf8; "
            "DECLARE $password_salt AS Utf8; DECLARE $password_hash AS Utf8; "
            "DECLARE $created_at AS Timestamp; "
            "UPSERT INTO `auth_users` (id, email, password_salt, password_hash, created_at) "
            "VALUES ($id, $email, $password_salt, $password_hash, $created_at)"),
        "$id", userver::ydb::Utf8{account.user.id}, "$email",
        userver::ydb::Utf8{account.user.email}, "$password_salt",
        userver::ydb::Utf8{account.salt}, "$password_hash",
        userver::ydb::Utf8{account.password_hash}, "$created_at", now);
    tx.Execute(
        userver::ydb::Query(
            "DECLARE $event_id AS Utf8; DECLARE $event_type AS Utf8; "
            "DECLARE $event_version AS Uint32; DECLARE $aggregate_id AS Utf8; "
            "DECLARE $payload AS Utf8; DECLARE $occurred_at AS Timestamp; "
            "UPSERT INTO `auth_outbox` "
            "(event_id, event_type, event_version, aggregate_id, payload, occurred_at) "
            "VALUES ($event_id, $event_type, $event_version, $aggregate_id, $payload, $occurred_at)"),
        "$event_id", userver::ydb::Utf8{event_id}, "$event_type",
        userver::ydb::Utf8{"auth.user-registered"}, "$event_version",
        std::uint32_t{1}, "$aggregate_id",
        userver::ydb::Utf8{account.user.id}, "$payload",
        userver::ydb::Utf8{std::string(payload_json)}, "$occurred_at", now);
    return userver::ydb::TxAction::kCommit;
  });
}

void AuthServiceComponent::StoreRefreshToken(std::string_view token_hash,
                                             std::string_view user_id,
                                             std::string_view session_id,
                                             std::string_view family_id) {
  const auto now = std::chrono::system_clock::now();
  const auto expires_at = now + kRefreshLifetime;
  table_client_->RetryTx("store_refresh_session", {}, [&](userver::ydb::TxActor& tx) {
    tx.Execute(
        userver::ydb::Query(
            "DECLARE $token_hash AS Utf8; DECLARE $user_id AS Utf8; "
            "DECLARE $session_id AS Utf8; DECLARE $created_at AS Timestamp; "
            "DECLARE $family_id AS Utf8; DECLARE $expires_at AS Timestamp; "
            "DECLARE $revoked AS Bool; "
            "UPSERT INTO `auth_refresh_sessions` "
            "(token_hash, user_id, session_id, family_id, created_at, expires_at, revoked) "
            "VALUES ($token_hash, $user_id, $session_id, $family_id, $created_at, $expires_at, $revoked)"),
        "$token_hash", userver::ydb::Utf8{std::string(token_hash)}, "$user_id",
        userver::ydb::Utf8{std::string(user_id)}, "$session_id",
        userver::ydb::Utf8{std::string(session_id)}, "$created_at", now,
        "$family_id", userver::ydb::Utf8{std::string(family_id)}, "$expires_at",
        expires_at, "$revoked", false);
    return userver::ydb::TxAction::kCommit;
  });
}

AuthServiceComponent::Account AuthServiceComponent::FindAccountByEmail(
    std::string_view email) const {
  auto response = table_client_->ExecuteDataQuery(
      userver::ydb::Query(
          "DECLARE $email AS Utf8; SELECT id, email, password_salt, password_hash "
          "FROM `auth_users` WHERE email = $email"),
      "$email", userver::ydb::Utf8{std::string(email)});
  if (response.GetCursorCount() == 0) {
    throw AuthException(AuthError::kUnauthorized, "invalid credentials");
  }
  auto cursor = response.GetCursor(0);
  if (cursor.empty()) {
    throw AuthException(AuthError::kUnauthorized, "invalid credentials");
  }
  auto row = cursor.GetFirstRow();
  const auto id = row.Get<std::optional<userver::ydb::Utf8>>("id").value().GetUnderlying();
  const auto stored_email = row.Get<std::optional<userver::ydb::Utf8>>("email").value().GetUnderlying();
  const auto salt = row.Get<std::optional<userver::ydb::Utf8>>("password_salt").value().GetUnderlying();
  const auto password_hash = row.Get<std::optional<userver::ydb::Utf8>>("password_hash").value().GetUnderlying();
  return Account{
      .user = {.id = std::string(id), .email = std::string(stored_email)},
      .salt = std::string(salt),
      .password_hash = std::string(password_hash),
  };
}

AuthServiceComponent::Account AuthServiceComponent::FindAccountById(
    std::string_view id) const {
  auto response = table_client_->ExecuteDataQuery(
      userver::ydb::Query(
          "DECLARE $id AS Utf8; SELECT id, email, password_salt, password_hash "
          "FROM `auth_users` WHERE id = $id"),
      "$id", userver::ydb::Utf8{std::string(id)});
  if (response.GetCursorCount() == 0) {
    throw AuthException(AuthError::kUnauthorized, "invalid session");
  }
  auto cursor = response.GetCursor(0);
  if (cursor.empty()) {
    throw AuthException(AuthError::kUnauthorized, "invalid session");
  }
  auto row = cursor.GetFirstRow();
  const auto account_id = row.Get<std::optional<userver::ydb::Utf8>>("id").value().GetUnderlying();
  const auto stored_email = row.Get<std::optional<userver::ydb::Utf8>>("email").value().GetUnderlying();
  const auto salt = row.Get<std::optional<userver::ydb::Utf8>>("password_salt").value().GetUnderlying();
  const auto password_hash = row.Get<std::optional<userver::ydb::Utf8>>("password_hash").value().GetUnderlying();
  return Account{
      .user = {.id = std::string(account_id), .email = std::string(stored_email)},
      .salt = std::string(salt),
      .password_hash = std::string(password_hash),
  };
}

AuthTokens AuthServiceComponent::IssueTokens(const Account& account,
                                              std::string_view family_id) {
  const auto refresh_token = NewOpaqueToken();
  const auto session_id = NewOpaqueToken().substr(0, 32);
  const auto token_family_id = family_id.empty() ? NewOpaqueToken().substr(0, 32)
                                                 : std::string(family_id);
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
          .set_payload_claim("email", jwt::claim(account.user.email))
          .sign(jwt::algorithm::rs256(public_key_, private_key_));
  StoreRefreshToken(HashToken(refresh_token), account.user.id, session_id,
                    token_family_id);
  return AuthTokens{account.user, access_token, refresh_token, 900};
}

AuthTokens AuthServiceComponent::Register(std::string_view email,
                                           std::string_view password) {
  if (email.empty() || password.size() < 12) {
    throw AuthException(AuthError::kInvalid, "invalid registration data");
  }
  try {
    static_cast<void>(FindAccountByEmail(email));
    throw AuthException(AuthError::kConflict, "user already exists");
  } catch (const AuthException& error) {
    if (error.error() != AuthError::kUnauthorized) {
      throw;
    }
  }
  Account account{
      .user = {.id = NewOpaqueToken().substr(0, 16), .email = std::string(email)},
      .salt = NewOpaqueToken(),
      .password_hash = {},
  };
  account.password_hash = HashPassword(password, account.salt);
  StoreAccount(account);
  return IssueTokens(account);
}

AuthTokens AuthServiceComponent::Login(std::string_view email,
                                        std::string_view password) {
  const auto account = FindAccountByEmail(email);
  if (HashPassword(password, account.salt) != account.password_hash) {
    throw AuthException(AuthError::kUnauthorized, "invalid credentials");
  }
  return IssueTokens(account);
}

AuthTokens AuthServiceComponent::Refresh(std::string_view refresh_token) {
  const auto token_hash = HashToken(refresh_token);
  auto response = table_client_->ExecuteDataQuery(
      userver::ydb::Query(
          "DECLARE $token_hash AS Utf8; SELECT user_id, family_id, revoked, expires_at "
          "FROM `auth_refresh_sessions` WHERE token_hash = $token_hash"),
      "$token_hash", userver::ydb::Utf8{token_hash});
  if (response.GetCursorCount() == 0) {
    throw AuthException(AuthError::kUnauthorized, "invalid refresh token");
  }
  auto cursor = response.GetCursor(0);
  if (cursor.empty()) {
    throw AuthException(AuthError::kUnauthorized, "invalid refresh token");
  }
  auto row = cursor.GetFirstRow();
  if (row.Get<std::optional<userver::ydb::Timestamp>>("expires_at").value() <=
      std::chrono::system_clock::now()) {
    throw AuthException(AuthError::kUnauthorized, "expired refresh token");
  }
  const auto revoked = row.Get<std::optional<bool>>("revoked").value_or(false);
  const auto family_id_value =
      row.Get<std::optional<userver::ydb::Utf8>>("family_id");
  const auto family_id = family_id_value.has_value()
                             ? family_id_value->GetUnderlying()
                             : token_hash;
  if (revoked) {
    RevokeFamily(family_id);
    throw AuthException(AuthError::kUnauthorized, "refresh token replayed");
  }
  const auto account = FindAccountById(
      row.Get<std::optional<userver::ydb::Utf8>>("user_id").value().GetUnderlying());
  table_client_->ExecuteDataQuery(
      userver::ydb::Query(
          "DECLARE $token_hash AS Utf8; DECLARE $revoked AS Bool; "
          "UPDATE `auth_refresh_sessions` SET revoked = $revoked "
          "WHERE token_hash = $token_hash"),
      "$token_hash", userver::ydb::Utf8{token_hash}, "$revoked", true);
  return IssueTokens(account, family_id);
}

void AuthServiceComponent::RevokeFamily(std::string_view family_id) {
  table_client_->ExecuteDataQuery(
      userver::ydb::Query(
          "DECLARE $family_id AS Utf8; DECLARE $revoked AS Bool; "
          "UPDATE `auth_refresh_sessions` SET revoked = $revoked "
          "WHERE family_id = $family_id"),
      "$family_id", userver::ydb::Utf8{std::string(family_id)}, "$revoked", true);
}

void AuthServiceComponent::Logout(std::string_view refresh_token) {
  const auto token_hash = HashToken(refresh_token);
  auto response = table_client_->ExecuteDataQuery(
      userver::ydb::Query(
          "DECLARE $token_hash AS Utf8; SELECT token_hash "
          "FROM `auth_refresh_sessions` WHERE token_hash = $token_hash"),
      "$token_hash", userver::ydb::Utf8{token_hash});
  if (response.GetCursorCount() == 0) {
    throw AuthException(AuthError::kUnauthorized, "invalid refresh token");
  }
  table_client_->ExecuteDataQuery(
      userver::ydb::Query(
          "DECLARE $token_hash AS Utf8; DECLARE $revoked AS Bool; "
          "UPDATE `auth_refresh_sessions` SET revoked = $revoked "
          "WHERE token_hash = $token_hash"),
      "$token_hash", userver::ydb::Utf8{token_hash}, "$revoked", true);
}

UserRecord AuthServiceComponent::GetUserFromAccessToken(
    std::string_view access_token) {
  const auto decoded = jwt::decode(std::string(access_token));
  jwt::verify()
      .allow_algorithm(jwt::algorithm::rs256(public_key_))
      .with_issuer(issuer_)
      .with_audience(audience_)
      .verify(decoded);
  return UserRecord{
      .id = decoded.get_subject(),
      .email = decoded.get_payload_claim("email").as_string(),
  };
}

}  // namespace auth_service
