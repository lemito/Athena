#include "outbox.hpp"

#include <algorithm>
#include <chrono>
#include <optional>
#include <stdexcept>
#include <vector>

#include <userver/components/component_config.hpp>
#include <userver/components/component_context.hpp>
#include <userver/components/statistics_storage.hpp>
#include <userver/formats/json/value_builder.hpp>
#include <userver/kafka/producer_component.hpp>
#include <userver/logging/log.hpp>
#include <userver/testsuite/tasks.hpp>
#include <userver/utils/datetime.hpp>
#include <userver/utils/statistics/storage.hpp>
#include <userver/utils/statistics/writer.hpp>
#include <userver/utils/uuid4.hpp>
#include <userver/yaml_config/merge_schemas.hpp>
#include <userver/ydb/component.hpp>
#include <userver/ydb/types.hpp>

namespace athena::events {
namespace {

using userver::ydb::Query;
using userver::ydb::Utf8;
using userver::ydb::Timestamp;
using namespace std::chrono_literals;

struct Definition {
  std::string_view table;
  std::string_view type;
  std::string_view aggregate;
  std::string_view payload_field;
  std::string_view topic;
};

const Definition& Describe(OutboxKind kind) {
  static constexpr Definition kAuth{
      "`auth_outbox`", "auth.user-registered", "user", "user_id",
      "athena.auth.user-registered.v1"};
  static constexpr Definition kLinks{
      "`link_outbox`", "link.clicked", "link", "link_id", "athena.link.clicked.v1"};
  return kind == OutboxKind::kAuth ? kAuth : kLinks;
}

OutboxKind ParseKind(std::string_view kind) {
  if (kind == "auth") return OutboxKind::kAuth;
  if (kind == "links") return OutboxKind::kLinks;
  throw std::invalid_argument("outbox kind must be auth or links");
}

struct Pending {
  Utf8 event_id;
  Utf8 aggregate_id;
  Timestamp occurred_at;
};

}  // namespace

void RecordEvent(userver::ydb::TxActor& tx, OutboxKind kind,
                 std::string_view event_id, std::string_view aggregate_id,
                 std::chrono::system_clock::time_point occurred_at) {
  const auto& definition = Describe(kind);
  userver::formats::json::ValueBuilder payload;
  payload[std::string(definition.payload_field)] = aggregate_id;
  tx.Execute(
      Query("DECLARE $id AS Utf8; DECLARE $type AS Utf8; DECLARE $aggregate AS Utf8; "
            "DECLARE $payload AS Utf8; DECLARE $timestamp AS Timestamp; UPSERT INTO " +
            std::string(definition.table) +
            " (event_id, event_type, event_version, aggregate_id, payload, occurred_at) "
            "VALUES ($id, $type, 1u, $aggregate, $payload, $timestamp)"),
      "$id", Utf8{std::string(event_id)}, "$type", Utf8{std::string(definition.type)},
      "$aggregate", Utf8{std::string(aggregate_id)}, "$payload",
      Utf8{userver::formats::json::ToString(payload.ExtractValue())}, "$timestamp", occurred_at);
}

Outbox::Outbox(const userver::components::ComponentConfig& config,
               const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      table_(context.FindComponent<userver::ydb::YdbComponent>().GetTableClient("sampledb")),
      kafka_(context.FindComponent<userver::kafka::ProducerComponent>().GetProducer()),
      kind_(ParseKind(config["kind"].As<std::string>())) {
  userver::utils::statistics::RegisterWriterScope(
      context, "athena.outbox",
      [this](userver::utils::statistics::Writer& writer) {
        writer["oldest_pending_seconds"] = oldest_seconds_.load();
        writer["send_errors"] = send_errors_.load();
      });
  userver::utils::PeriodicTask::Settings settings{500ms};
  settings.exception_period = 2s;
  userver::utils::StartPeriodicTask(context.Scopes(), userver::testsuite::GetTestsuiteTasks(context),
                                    task_, "athena-outbox", settings, [this] { PublishBatch(); });
}

userver::yaml_config::Schema Outbox::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<userver::components::ComponentBase>(R"(
type: object
description: Publish events once they have been committed to YDB
additionalProperties: false
properties:
    kind:
        type: string
        description: Which service owns the outbox
)");
}

void Outbox::PublishBatch() {
  const auto& definition = Describe(kind_);
  const std::string table_name(definition.table);
  const auto now = std::chrono::system_clock::now();
  const Utf8 lease{userver::utils::generators::GenerateUuid()};
  auto oldest_result = table_->ExecuteDataQuery(
      Query("SELECT occurred_at FROM " + table_name +
            " VIEW pending_index WHERE published_at IS NULL ORDER BY occurred_at LIMIT 1"));
  auto oldest = oldest_result.GetCursor(0);
  oldest_seconds_ = oldest.empty() ? 0 : std::max<std::int64_t>(
      0, std::chrono::duration_cast<std::chrono::seconds>(
             now - oldest.GetFirstRow().Get<std::optional<Timestamp>>("occurred_at").value()).count());

  std::vector<Pending> events;
  table_->RetryTx("lease_events", {}, [&](userver::ydb::TxActor& tx) {
    events.clear();
    auto response = tx.Execute(
        Query("DECLARE $now AS Timestamp; "
              "SELECT event_id, aggregate_id, occurred_at FROM " + table_name +
              " VIEW pending_index WHERE published_at IS NULL "
              "AND (lease_until IS NULL OR lease_until <= $now) "
              "ORDER BY occurred_at LIMIT 10"),
        "$now", now);
    auto cursor = response.GetCursor(0);
    for (auto row : cursor) {
      events.push_back({
          row.Get<std::optional<Utf8>>("event_id").value(),
          row.Get<std::optional<Utf8>>("aggregate_id").value(),
          row.Get<std::optional<Timestamp>>("occurred_at").value(),
      });
    }
    for (const auto& event : events) {
      tx.Execute(
          Query("DECLARE $id AS Utf8; DECLARE $lease AS Utf8; DECLARE $until AS Timestamp; "
                "UPDATE " + table_name +
                " SET lease_id = $lease, lease_until = $until WHERE event_id = $id"),
          "$id", event.event_id, "$lease", lease, "$until", now + 2min);
    }
    return userver::ydb::TxAction::kCommit;
  });

  for (const auto& event : events) {
    userver::formats::json::ValueBuilder envelope;
    envelope["event_id"] = event.event_id.GetUnderlying();
    envelope["event_type"] = definition.type;
    envelope["event_version"] = 1;
    envelope["occurred_at"] = userver::utils::datetime::UtcTimestring(event.occurred_at, userver::utils::datetime::kRfc3339Format);
    envelope["aggregate_type"] = definition.aggregate;
    envelope["aggregate_id"] = event.aggregate_id.GetUnderlying();
    envelope["payload"][std::string(definition.payload_field)] = event.aggregate_id.GetUnderlying();
    const auto json = userver::formats::json::ToString(envelope.ExtractValue());
    const auto result = kafka_.Publish({
        .topic = definition.topic,
        .key = event.aggregate_id.GetUnderlying(),
        .payload = json,
    });
    if (result) {
      table_->ExecuteDataQuery(
          Query("DECLARE $id AS Utf8; DECLARE $lease AS Utf8; UPDATE " + table_name +
                " SET published_at = CurrentUtcTimestamp() "
                "WHERE event_id = $id AND lease_id = $lease AND published_at IS NULL"),
          "$id", event.event_id, "$lease", lease);
    } else {
      ++send_errors_;
      LOG_LIMITED_WARNING() << "Kafka delivery failed for " << definition.topic;
      table_->ExecuteDataQuery(
          Query("DECLARE $id AS Utf8; DECLARE $lease AS Utf8; DECLARE $retry AS Timestamp; "
                "UPDATE " + table_name +
                " SET lease_until = $retry WHERE event_id = $id AND lease_id = $lease"),
          "$id", event.event_id, "$lease", lease,
          "$retry", std::chrono::system_clock::now() + 5s);
    }
  }
}

}  // namespace athena::events
