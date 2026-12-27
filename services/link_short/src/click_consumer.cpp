#include "click_consumer.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <string>

#include <userver/components/component_context.hpp>
#include <userver/components/statistics_storage.hpp>
#include <userver/formats/json.hpp>
#include <userver/kafka/consumer_component.hpp>
#include <userver/utils/datetime.hpp>
#include <userver/utils/statistics/writer.hpp>
#include <userver/ydb/component.hpp>
#include <userver/ydb/types.hpp>

namespace link_shortener {

using userver::ydb::Query;
using userver::ydb::Utf8;

namespace {
std::chrono::system_clock::time_point ParseEventTime(const std::string& value) {
  try {
    return userver::utils::datetime::UtcStringtime(
        value, userver::utils::datetime::kRfc3339Format);
  } catch (const userver::utils::datetime::DateParseError&) {
    return userver::utils::datetime::Stringtime(value);
  }
}
}  // namespace

Click ParseClick(const userver::kafka::Message& message) {
  const auto json = userver::formats::json::FromString(message.GetPayload());
  if (!json.IsObject() || json.GetSize() != 7 ||
      json["event_type"].As<std::string>() != "link.clicked" ||
      json["event_version"].As<int>() != 1 ||
      json["aggregate_type"].As<std::string>() != "link") {
    throw std::invalid_argument("invalid event envelope");
  }
  Click click{
      json["event_id"].As<std::string>(),
      json["aggregate_id"].As<std::string>(),
      ParseEventTime(json["occurred_at"].As<std::string>()),
  };
  const auto payload = json["payload"];
  if (click.event_id.empty() || click.event_id.size() > 128 ||
      click.link_id.empty() || click.link_id.size() > 128 ||
      click.link_id != message.GetKey() ||
      !payload.IsObject() || payload.GetSize() != 1 ||
      payload["link_id"].As<std::string>() != click.link_id) {
    throw std::invalid_argument("invalid event identity or payload");
  }
  return click;
}

ClickConsumer::ClickConsumer(const userver::components::ComponentConfig& config,
                             const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      table_(context.FindComponent<userver::ydb::YdbComponent>().GetTableClient("sampledb")),
      consumer_(context.FindComponent<userver::kafka::ConsumerComponent>().GetConsumer()) {
  userver::utils::statistics::RegisterWriterScope(
      context, "athena.click_consumer",
      [this](userver::utils::statistics::Writer& writer) {
        writer["event_delay_seconds"] = event_delay_seconds_.load();
      });
  consumer_.Start([this](userver::kafka::MessageBatchView messages) {
    for (const auto& message : messages) {
      Consume(message);
    }
    consumer_.AsyncCommit();
  });
}

void ClickConsumer::Consume(const userver::kafka::Message& message) {
  Click click;
  try {
    click = ParseClick(message);
  } catch (const std::exception&) {
    table_->ExecuteDataQuery(
        Query("DECLARE $topic AS Utf8; DECLARE $partition AS Int32; DECLARE $offset AS Int64; "
              "UPSERT INTO `link_event_quarantine` (topic, partition_id, message_offset, reason) "
              "VALUES ($topic, $partition, $offset, \"invalid link.clicked.v1 message\"u)"),
        "$topic", Utf8{message.GetTopic()}, "$partition",
        static_cast<std::int32_t>(message.GetPartition()), "$offset", message.GetOffset());
    return;
  }

  table_->RetryTx("apply_link_click", {}, [&](userver::ydb::TxActor& tx) {
    auto result = tx.Execute(
        Query("DECLARE $event AS Utf8; SELECT event_id FROM `processed_link_events` "
              "WHERE event_id = $event"),
        "$event", Utf8{click.event_id});
    if (!result.GetCursor(0).empty()) {
      return userver::ydb::TxAction::kRollback;
    }

    tx.Execute(
        Query("DECLARE $event AS Utf8; INSERT INTO `processed_link_events` "
              "(event_id, processed_at) VALUES ($event, CurrentUtcTimestamp())"),
        "$event", Utf8{click.event_id});
    tx.Execute(
        Query("DECLARE $id AS Utf8; UPDATE `links` "
              "SET clicks = COALESCE(clicks, 0l) + 1l WHERE id = $id"),
        "$id", Utf8{click.link_id});
    return userver::ydb::TxAction::kCommit;
  });
  const auto delay = std::chrono::system_clock::now() - click.occurred_at;
  event_delay_seconds_ = std::max<std::int64_t>(
      0, std::chrono::duration_cast<std::chrono::seconds>(delay).count());
}

}  // namespace link_shortener
