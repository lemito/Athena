#include "auth_event_publisher.hpp"

#include <chrono>
#include <stdexcept>
#include <string>

#include <userver/ydb/query.hpp>
#include <userver/ydb/types.hpp>

namespace auth_service {

std::string AuthEventPublisher::TopicFor(std::string_view event_type,
                                          std::uint32_t event_version) {
  return "athena." + std::string(event_type) + ".v" +
         std::to_string(event_version);
}

std::size_t AuthEventPublisher::PublishPending(std::size_t limit) {
  auto response = table_client_->ExecuteDataQuery(
      userver::ydb::Query(
          "DECLARE $limit AS Uint64; "
          "SELECT event_id, event_type, event_version, aggregate_id, payload "
          "FROM `auth_outbox` WHERE published_at IS NULL LIMIT $limit"),
      "$limit", static_cast<std::uint64_t>(limit));
  if (response.GetCursorCount() == 0) {
    return 0;
  }

  auto cursor = response.GetCursor(0);
  std::size_t published = 0;
  for (auto row : cursor) {
    const auto event_id =
        row.Get<std::optional<userver::ydb::Utf8>>("event_id").value();
    const auto event_type =
        row.Get<std::optional<userver::ydb::Utf8>>("event_type").value();
    const auto event_version =
        row.Get<std::optional<std::uint32_t>>("event_version").value();
    const auto aggregate_id =
        row.Get<std::optional<userver::ydb::Utf8>>("aggregate_id").value();
    const auto payload =
        row.Get<std::optional<userver::ydb::Utf8>>("payload").value();

    const auto result = publisher_.Publish({
        .topic = TopicFor(event_type.GetUnderlying(), event_version),
        .key = aggregate_id.GetUnderlying(),
        .payload = payload.GetUnderlying(),
    });
    if (!result) {
      continue;
    }

    table_client_->ExecuteDataQuery(
        userver::ydb::Query(
            "DECLARE $event_id AS Utf8; "
            "UPDATE `auth_outbox` SET published_at = CurrentUtcTimestamp() "
            "WHERE event_id = $event_id AND published_at IS NULL"),
        "$event_id", event_id);
    ++published;
  }
  return published;
}

}  // namespace auth_service
