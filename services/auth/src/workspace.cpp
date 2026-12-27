#include "workspace.hpp"

#include <chrono>
#include <optional>

namespace auth_service {
std::string EnsurePersonalWorkspace(userver::ydb::TxActor& tx,
                                    std::string_view user_id) {
  const std::string owner(user_id);
  const auto id = "personal-" + owner;
  auto response =
      tx.Execute(userver::ydb::Query(
                     "DECLARE $id AS Utf8; "
                     "SELECT owner_id, kind FROM `workspaces` WHERE id = $id"),
                 "$id", userver::ydb::Utf8{id});
  auto cursor = response.GetCursor(0);
  if (!cursor.empty()) {
    auto row = cursor.GetFirstRow();
    const auto stored_owner =
        row.Get<std::optional<userver::ydb::Utf8>>("owner_id");
    const auto kind = row.Get<std::optional<userver::ydb::Utf8>>("kind");
    if (!stored_owner || stored_owner->GetUnderlying() != owner || !kind ||
        kind->GetUnderlying() != "personal") {
      throw AuthException(AuthError::kForbidden,
                          "workspace ownership mismatch");
    }
    auto members = tx.Execute(
        userver::ydb::Query("DECLARE $id AS Utf8; DECLARE $owner AS Utf8; "
                            "SELECT role, active FROM `workspace_members` "
                            "WHERE workspace_id = $id AND user_id = $owner"),
        "$id", userver::ydb::Utf8{id}, "$owner", userver::ydb::Utf8{owner});
    auto membership = members.GetCursor(0);
    if (membership.empty()) {
      throw AuthException(AuthError::kForbidden,
                          "workspace membership missing");
    }
    auto member = membership.GetFirstRow();
    const auto role = member.Get<std::optional<userver::ydb::Utf8>>("role");
    if (!role || role->GetUnderlying() != "Owner" ||
        !member.Get<std::optional<bool>>("active").value_or(false)) {
      throw AuthException(AuthError::kForbidden, "workspace access revoked");
    }
    return id;
  }
  tx.Execute(userver::ydb::Query(
                 "DECLARE $id AS Utf8; DECLARE $owner AS Utf8; DECLARE $now AS "
                 "Timestamp; "
                 "INSERT INTO `workspaces` (id, owner_id, kind, created_at) "
                 "VALUES ($id, $owner, 'personal'u, $now); "
                 "INSERT INTO `workspace_members` (workspace_id, user_id, "
                 "role, active) "
                 "VALUES ($id, $owner, 'Owner'u, true)"),
             "$id", userver::ydb::Utf8{id}, "$owner", userver::ydb::Utf8{owner},
             "$now", std::chrono::system_clock::now());
  return id;
}

}  // namespace auth_service
