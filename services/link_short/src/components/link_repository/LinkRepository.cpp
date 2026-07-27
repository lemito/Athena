#include "LinkRepository.hpp"

#include <chrono>

#include <string>
#include <userver/components/component_context.hpp>
#include <userver/ydb/query.hpp>
#include <userver/ydb/table.hpp>
#include <userver/ydb/transaction.hpp>
#include <userver/ydb/types.hpp>

namespace link_shortener {

LinkRepository::LinkRepository(
    const userver::components::ComponentConfig& config,
    const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      table_client_(
          context.FindComponent<userver::ydb::YdbComponent>().GetTableClient(
              "sampledb")) {}

void LinkRepository::StoreLink(const LinkData& data) {
  auto ts = std::chrono::system_clock::time_point{
      std::chrono::milliseconds{data.created_at_ms}};

  table_client_->RetryTx("store_link", {}, [&](userver::ydb::TxActor& tx) {
    tx.Execute(
        userver::ydb::Query(
            "DECLARE $id AS Utf8;"
            "DECLARE $long_url AS Utf8;"
            "DECLARE $short_code AS Utf8;"
            "DECLARE $owner_id AS Utf8;"
            "DECLARE $created_at AS Timestamp;"
            "UPSERT INTO `links` (id, long_url, short_code, owner_id, "
            "created_at) "
            "VALUES ($id, $long_url, $short_code, $owner_id, $created_at)"),
        "$id", userver::ydb::Utf8{data.id}, "$long_url",
        userver::ydb::Utf8{data.long_url}, "$short_code",
        userver::ydb::Utf8{data.short_code}, "$owner_id",
        userver::ydb::Utf8{data.owner_id}, "$created_at", ts);
    return userver::ydb::TxAction::kCommit;
  });
}

std::optional<LinkData> LinkRepository::GetLink(std::string_view short_code) {
  auto response = table_client_->ExecuteDataQuery(
      userver::ydb::Query(
          "DECLARE $short_code AS Utf8;"
          "SELECT id, long_url, short_code, owner_id, created_at "
          "FROM `links` WHERE short_code = $short_code"),
      "$short_code", userver::ydb::Utf8{std::string(short_code)});

  if (response.GetCursorCount() == 0) {
    return std::nullopt;
  }

  auto cursor = response.GetCursor(0);
  if (cursor.empty()) {
    return std::nullopt;
  }

  auto row = cursor.GetFirstRow();
  LinkData data;
  data.id = row.Get<userver::ydb::Utf8>("id").GetUnderlying();
  data.long_url = row.Get<userver::ydb::Utf8>("long_url").GetUnderlying();
  data.short_code = row.Get<userver::ydb::Utf8>("short_code").GetUnderlying();
  data.owner_id = row.Get<userver::ydb::Utf8>("owner_id").GetUnderlying();
  auto tp = row.Get<userver::ydb::Timestamp>("created_at");
  data.created_at_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                           tp.time_since_epoch())
                           .count();
  return data;
}

bool LinkRepository::DeleteLink(std::string_view short_code,
                                std::string_view owner_id) {
  auto existing = GetLink(short_code);
  if (!existing || existing->owner_id != owner_id) {
    return false;
  }

  table_client_->ExecuteDataQuery(
      userver::ydb::Query(
          "DECLARE $short_code AS Utf8;"
          "DECLARE $owner_id AS Utf8;"
          "DELETE FROM `links` "
          "WHERE short_code = $short_code AND owner_id = $owner_id"),
      "$short_code", userver::ydb::Utf8{std::string(short_code)}, "$owner_id",
      userver::ydb::Utf8{std::string(owner_id)});
  return true;
}

bool LinkRepository::IsAliasTaken(std::string_view alias) {
  return GetLink(alias).has_value();
}

}  // namespace link_shortener
