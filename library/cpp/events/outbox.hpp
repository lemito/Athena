#pragma once

#include <atomic>
#include <memory>
#include <string>

#include <userver/components/component_base.hpp>
#include <userver/utils/periodic_task.hpp>
#include <userver/ydb/table.hpp>
#include <userver/yaml_config/schema.hpp>

#include "kafka_event_publisher.hpp"

namespace athena::events {

enum class OutboxKind { kAuth, kLinks };

void RecordEvent(userver::ydb::TxActor& tx, OutboxKind kind,
                 std::string_view event_id, std::string_view aggregate_id,
                 std::chrono::system_clock::time_point occurred_at);

class Outbox final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "outbox";
  Outbox(const userver::components::ComponentConfig& config,
         const userver::components::ComponentContext& context);
  static userver::yaml_config::Schema GetStaticConfigSchema();

 private:
  void PublishBatch();

  std::shared_ptr<userver::ydb::TableClient> table_;
  KafkaEventPublisher kafka_;
  OutboxKind kind_;
  std::atomic<std::int64_t> oldest_seconds_{0};
  std::atomic<std::int64_t> send_errors_{0};
  userver::utils::PeriodicTask task_;
};

}  // namespace athena::events
