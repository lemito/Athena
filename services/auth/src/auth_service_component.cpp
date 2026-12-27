#include "workspace.hpp"
#include "auth_service_component.hpp"

#include <jwt-cpp/jwt.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>

#include <array>
#include <cctype>
#include <chrono>
#include <optional>
#include <utility>

#include <userver/components/component_context.hpp>
#include <userver/components/container.hpp>
#include <userver/crypto/random.hpp>
#include <userver/utils/async.hpp>
#include <userver/utils/encoding/hex.hpp>
#include <library/cpp/events/outbox.hpp>
#include <userver/ydb/query.hpp>
#include <userver/ydb/types.hpp>
#include <userver/yaml_config/merge_schemas.hpp>

namespace auth_service {
namespace {

constexpr int kPbkdf2Iterations = 210'000;
constexpr int kPbkdf2OutputBytes = 32;
constexpr auto kRefreshLifetime = std::chrono::hours{24 * 30};

std::string NormalizeInviteCode(std::string_view code) {
  std::string normalized;
  normalized.reserve(code.size());
  for (const char ch : code) {
    if (std::isspace(static_cast<unsigned char>(ch)) != 0) {
      continue;
    }
    normalized.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
  }
  return normalized;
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
    registration-mode:
        type: string
        description: Only invite enables registration; other values close it
)");
}

AuthServiceComponent::AuthServiceComponent(
    const userver::components::ComponentConfig& config,
    const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      password_processor_(context.GetTaskProcessor("password-task-processor")),
      table_client_(context.FindComponent<userver::ydb::YdbComponent>().GetTableClient(
          "sampledb")),
      private_key_(config["private-key"].As<std::string>()),
      public_key_(config["public-key"].As<std::string>()),
      issuer_(config["issuer"].As<std::string>()),
      audience_(config["audience"].As<std::string>()),
      registration_mode_(config["registration-mode"].As<std::string>()) {
  auto& factories =
      context
          .FindComponent<
              USERVER_NAMESPACE::components::Container<deps::Factories>>()
          .Get();
  factories.Register([this]() -> AuthServiceComponent& { return *this; });
}

std::string AuthServiceComponent::HashPassword(std::string_view password,
                                                std::string_view salt) const {
  return userver::utils::Async(password_processor_, "hash-password", [password, salt] {
    std::array<unsigned char, kPbkdf2OutputBytes> output{};
    if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()),
                          reinterpret_cast<const unsigned char*>(salt.data()),
                          static_cast<int>(salt.size()), kPbkdf2Iterations,
                          EVP_sha256(), output.size(), output.data()) != 1) {
      throw std::runtime_error("password hashing failed");
    }
    return userver::utils::encoding::ToHex(output.data(), output.size());
  }).Get();
}

std::string AuthServiceComponent::HashToken(std::string_view token) const {
  std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
  unsigned int digest_size = 0;
  if (EVP_Digest(token.data(), token.size(), digest.data(), &digest_size,
                 EVP_sha256(), nullptr) != 1) {
    throw std::runtime_error("token hashing failed");
  }
  return userver::utils::encoding::ToHex(digest.data(), digest_size);
}

std::string AuthServiceComponent::NewOpaqueToken() const {
  return userver::utils::encoding::ToHex(userver::crypto::GenerateRandomBlock(32));
}

void AuthServiceComponent::StoreAccount(const Account& account,
                                        std::string_view invite_hash) {
  const auto now = std::chrono::system_clock::now();
  const auto event_id = NewOpaqueToken();
  bool duplicate_email = false;
  bool invalid_invite = false;
  table_client_->RetryTx("register_with_invite", {.retries = 3}, [&](userver::ydb::TxActor& tx) {
    duplicate_email = false;
    invalid_invite = false;
    auto invite = tx.Execute(
        userver::ydb::Query(
            "DECLARE $code_hash AS Utf8; "
            "SELECT expires_at, used_at, revoked FROM `auth_invites` WHERE code_hash = $code_hash"),
        "$code_hash", userver::ydb::Utf8{std::string(invite_hash)});
    auto invite_cursor = invite.GetCursor(0);
    if (invite_cursor.empty()) {
      invalid_invite = true;
      return userver::ydb::TxAction::kRollback;
    }
    auto invite_row = invite_cursor.GetFirstRow();
    const bool revoked = invite_row.Get<std::optional<bool>>("revoked").value_or(false);
    const auto used_at = invite_row.Get<std::optional<userver::ydb::Timestamp>>("used_at");
    const auto expires_at = invite_row.Get<std::optional<userver::ydb::Timestamp>>("expires_at");
    if (revoked || used_at.has_value() || !expires_at || *expires_at <= now) {
      invalid_invite = true;
      return userver::ydb::TxAction::kRollback;
    }
    auto existing = tx.Execute(
        userver::ydb::Query(
            "DECLARE $email AS Utf8; SELECT id FROM `auth_users` VIEW email_index "
            "WHERE email = $email LIMIT 1"),
        "$email", userver::ydb::Utf8{account.user.email});
    duplicate_email = !existing.GetCursor(0).empty();
    if (duplicate_email) {
      return userver::ydb::TxAction::kRollback;
    }
    tx.Execute(
        userver::ydb::Query(
            "DECLARE $id AS Utf8; DECLARE $email AS Utf8; "
            "DECLARE $password_salt AS Utf8; DECLARE $password_hash AS Utf8; "
            "DECLARE $created_at AS Timestamp; "
            "INSERT INTO `auth_users` (id, email, password_salt, password_hash, created_at) "
            "VALUES ($id, $email, $password_salt, $password_hash, $created_at)"),
        "$id", userver::ydb::Utf8{account.user.id}, "$email",
        userver::ydb::Utf8{account.user.email}, "$password_salt",
        userver::ydb::Utf8{account.salt}, "$password_hash",
        userver::ydb::Utf8{account.password_hash}, "$created_at", now);
    tx.Execute(
        userver::ydb::Query(
            "DECLARE $code_hash AS Utf8; DECLARE $used_at AS Timestamp; "
            "DECLARE $used_by AS Utf8; "
            "UPDATE `auth_invites` SET used_at = $used_at, used_by = $used_by "
            "WHERE code_hash = $code_hash"),
        "$code_hash", userver::ydb::Utf8{std::string(invite_hash)}, "$used_at", now,
        "$used_by", userver::ydb::Utf8{account.user.id});
    EnsurePersonalWorkspace(tx, account.user.id);
    athena::events::RecordEvent(tx, athena::events::OutboxKind::kAuth, event_id,
                                account.user.id, now);
    return userver::ydb::TxAction::kCommit;
  });
  if (invalid_invite) {
    throw AuthException(AuthError::kInvalidInvite, "invalid or expired invite code");
  }
  if (duplicate_email) {
    throw AuthException(AuthError::kConflict, "user already exists");
  }
}

void AuthServiceComponent::StoreRefreshToken(userver::ydb::TxActor& tx,
                                             std::string_view token_hash,
                                             std::string_view user_id,
                                             std::string_view session_id,
                                             std::string_view family_id) {
  const auto now = std::chrono::system_clock::now();
  tx.Execute(
      userver::ydb::Query(
          "DECLARE $token_hash AS Utf8; DECLARE $user_id AS Utf8; "
          "DECLARE $session_id AS Utf8; DECLARE $created_at AS Timestamp; "
          "DECLARE $family_id AS Utf8; DECLARE $expires_at AS Timestamp; "
          "INSERT INTO `auth_refresh_sessions` "
          "(token_hash, user_id, session_id, family_id, created_at, expires_at, revoked) "
          "VALUES ($token_hash, $user_id, $session_id, $family_id, $created_at, $expires_at, false)"),
      "$token_hash", userver::ydb::Utf8{std::string(token_hash)}, "$user_id",
      userver::ydb::Utf8{std::string(user_id)}, "$session_id",
      userver::ydb::Utf8{std::string(session_id)}, "$created_at", now,
      "$family_id", userver::ydb::Utf8{std::string(family_id)}, "$expires_at",
      now + kRefreshLifetime);
}

AuthServiceComponent::Account AuthServiceComponent::FindAccountByEmail(
    std::string_view email) const {
  auto response = table_client_->ExecuteDataQuery(
      userver::ydb::Query(
          "DECLARE $email AS Utf8; SELECT id, email, password_salt, password_hash "
          "FROM `auth_users` VIEW email_index WHERE email = $email LIMIT 1"),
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

std::string AuthServiceComponent::SignAccessToken(const UserRecord& user,
                                                  const std::string& session_id) const {
  const auto now = std::chrono::system_clock::now();
  return jwt::create()
          .set_issuer(issuer_)
          .set_subject(user.id)
          .set_audience(audience_)
          .set_issued_at(now)
          .set_expires_at(now + std::chrono::minutes(15))
          .set_id(NewOpaqueToken().substr(0, 32))
          .set_payload_claim("sid", jwt::claim(session_id))
          .set_payload_claim("email", jwt::claim(user.email))
          .sign(jwt::algorithm::rs256(public_key_, private_key_));
}

AuthTokens AuthServiceComponent::IssueTokens(const Account& account) {
  const auto refresh_token = NewOpaqueToken();
  const auto session_id = NewOpaqueToken().substr(0, 32);
  const auto family_id = NewOpaqueToken().substr(0, 32);
  const auto token_hash = HashToken(refresh_token);
  const auto access_token = SignAccessToken(account.user, session_id);
  table_client_->RetryTx("store_refresh_session", {}, [&](userver::ydb::TxActor& tx) {
    StoreRefreshToken(tx, token_hash, account.user.id, session_id, family_id);
    return userver::ydb::TxAction::kCommit;
  });
  return AuthTokens{account.user, access_token, refresh_token, 900};
}

AuthTokens AuthServiceComponent::Register(std::string_view email,
                                           std::string_view password,
                                           std::string_view invite_code) {
  if (registration_mode_ != "invite") {
    throw AuthException(AuthError::kForbidden, "registration is closed");
  }
  if (email.empty() || password.size() < 12) {
    throw AuthException(AuthError::kInvalid, "invalid registration data");
  }
  const auto normalized_invite = NormalizeInviteCode(invite_code);
  if (normalized_invite.empty()) {
    throw AuthException(AuthError::kInvalidInvite, "invite code is required");
  }
  const auto invite_hash = HashToken(normalized_invite);
  Account account{
      .user = {.id = NewOpaqueToken().substr(0, 32), .email = std::string(email)},
      .salt = NewOpaqueToken(),
      .password_hash = {},
  };
  account.password_hash = HashPassword(password, account.salt);
  StoreAccount(account, invite_hash);
  return IssueTokens(account);
}

std::string AuthServiceComponent::GetPersonalWorkspace(std::string_view user_id) {
  std::string id;
  table_client_->RetryTx("personal_workspace", {.retries = 3}, [&](userver::ydb::TxActor& tx) {
    auto users = tx.Execute(
        userver::ydb::Query("DECLARE $id AS Utf8; SELECT id FROM `auth_users` WHERE id = $id"),
        "$id", userver::ydb::Utf8{std::string(user_id)});
    if (users.GetCursor(0).empty()) {
      throw AuthException(AuthError::kForbidden, "account missing");
    }
    id = EnsurePersonalWorkspace(tx, user_id);
    return userver::ydb::TxAction::kCommit;
  });
  return id;
}

AuthTokens AuthServiceComponent::Login(std::string_view email,
                                        std::string_view password) {
  const auto account = FindAccountByEmail(email);
  const auto candidate = HashPassword(password, account.salt);
  if (candidate.size() != account.password_hash.size() ||
      CRYPTO_memcmp(candidate.data(), account.password_hash.data(), candidate.size()) != 0) {
    throw AuthException(AuthError::kUnauthorized, "invalid credentials");
  }
  return IssueTokens(account);
}

AuthTokens AuthServiceComponent::Refresh(std::string_view refresh_token) {
  const auto token_hash = HashToken(refresh_token);
  const auto replacement = NewOpaqueToken();
  const auto replacement_hash = HashToken(replacement);
  const auto session_id = NewOpaqueToken().substr(0, 32);
  std::optional<AuthTokens> tokens;
  table_client_->RetryTx("rotate_refresh_session", {.retries = 3}, [&](userver::ydb::TxActor& tx) {
    tokens.reset();
    auto response = tx.Execute(
        userver::ydb::Query(
            "DECLARE $token_hash AS Utf8; SELECT user_id, family_id, revoked, expires_at "
            "FROM `auth_refresh_sessions` WHERE token_hash = $token_hash"),
        "$token_hash", userver::ydb::Utf8{token_hash});
    auto cursor = response.GetCursor(0);
    if (cursor.empty()) {
      return userver::ydb::TxAction::kRollback;
    }
    auto row = cursor.GetFirstRow();
    const auto stored_family = row.Get<std::optional<userver::ydb::Utf8>>("family_id");
    const auto family_id = stored_family ? std::string(stored_family->GetUnderlying()) : token_hash;
    if (row.Get<std::optional<bool>>("revoked").value_or(false)) {
      tx.Execute(
          userver::ydb::Query(
              "DECLARE $family_id AS Utf8; "
              "UPDATE `auth_refresh_sessions` SET revoked = true WHERE family_id = $family_id"),
          "$family_id", userver::ydb::Utf8{family_id});
      return userver::ydb::TxAction::kCommit;
    }
    if (row.Get<std::optional<userver::ydb::Timestamp>>("expires_at").value() <=
        std::chrono::system_clock::now()) {
      return userver::ydb::TxAction::kRollback;
    }

    const auto user_id = row.Get<std::optional<userver::ydb::Utf8>>("user_id").value();
    auto users = tx.Execute(
        userver::ydb::Query("DECLARE $id AS Utf8; SELECT email FROM `auth_users` WHERE id = $id"),
        "$id", user_id);
    auto user_cursor = users.GetCursor(0);
    if (user_cursor.empty()) {
      return userver::ydb::TxAction::kRollback;
    }
    const auto email = user_cursor.GetFirstRow().Get<std::optional<userver::ydb::Utf8>>("email").value();
    UserRecord user{std::string(user_id.GetUnderlying()), std::string(email.GetUnderlying())};
    const auto access_token = SignAccessToken(user, session_id);

    tx.Execute(
        userver::ydb::Query(
            "DECLARE $token_hash AS Utf8; DECLARE $family_id AS Utf8; "
            "UPDATE `auth_refresh_sessions` SET revoked = true, family_id = $family_id "
            "WHERE token_hash = $token_hash"),
        "$token_hash", userver::ydb::Utf8{token_hash}, "$family_id",
        userver::ydb::Utf8{family_id});
    StoreRefreshToken(tx, replacement_hash, user.id, session_id, family_id);
    tokens.emplace(AuthTokens{std::move(user), access_token, replacement, 900});
    return userver::ydb::TxAction::kCommit;
  });
  if (!tokens) {
    throw AuthException(AuthError::kUnauthorized, "invalid refresh token");
  }
  return std::move(*tokens);
}

void AuthServiceComponent::Logout(std::string_view refresh_token) {
  const auto token_hash = HashToken(refresh_token);
  bool found = false;
  table_client_->RetryTx("logout_refresh_family", {.retries = 3}, [&](userver::ydb::TxActor& tx) {
    auto response = tx.Execute(
        userver::ydb::Query(
            "DECLARE $token_hash AS Utf8; SELECT family_id "
            "FROM `auth_refresh_sessions` WHERE token_hash = $token_hash"),
        "$token_hash", userver::ydb::Utf8{token_hash});
    auto cursor = response.GetCursor(0);
    found = !cursor.empty();
    if (!found) {
      return userver::ydb::TxAction::kRollback;
    }
    const auto family = cursor.GetFirstRow().Get<std::optional<userver::ydb::Utf8>>("family_id");
    tx.Execute(
        userver::ydb::Query(
            "DECLARE $token_hash AS Utf8; DECLARE $family_id AS Utf8; "
            "UPDATE `auth_refresh_sessions` SET revoked = true "
            "WHERE token_hash = $token_hash OR family_id = $family_id"),
        "$token_hash", userver::ydb::Utf8{token_hash}, "$family_id",
        family.value_or(userver::ydb::Utf8{token_hash}));
    return userver::ydb::TxAction::kCommit;
  });
  if (!found) {
    throw AuthException(AuthError::kUnauthorized, "invalid refresh token");
  }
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
