#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/components/component_base.hpp>
#include <userver/kafka/consumer_scope.hpp>
#include <userver/storages/clickhouse/cluster.hpp>
#include <userver/ydb/table.hpp>

namespace link_shortener {

struct AnalyticsDay {
  std::string date;
  std::uint64_t clicks;
};

struct AnalyticsReport {
  std::int64_t total{};
  std::vector<AnalyticsDay> days;
  std::string coverage_start;
};

// Date-only, half-open UTC intervals; throws invalid_argument for invalid input.
void ValidateAnalyticsPeriod(std::string_view from, std::string_view to);

class Analytics final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "link-analytics";
  Analytics(const userver::components::ComponentConfig& config,
            const userver::components::ComponentContext& context);
  static userver::yaml_config::Schema GetStaticConfigSchema();

  AnalyticsReport Read(std::string_view link_id, std::string_view from, std::string_view to) const;
  void Consume(userver::kafka::MessageBatchView messages) const;

 private:
  std::shared_ptr<userver::storages::clickhouse::Cluster> reader_;
  std::shared_ptr<userver::storages::clickhouse::Cluster> writer_;
  std::shared_ptr<userver::ydb::TableClient> table_;
};

inline constexpr userver::chaotic::openapi::server::dependencies::FactoryTag<const Analytics&> kAnalyticsDep;

class AnalyticsConsumer final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "analytics-consumer";
  AnalyticsConsumer(const userver::components::ComponentConfig& config,
                    const userver::components::ComponentContext& context);

 private:
  // Subscription must be last so callbacks stop before their state is destroyed.
  userver::kafka::ConsumerScope consumer_;
};

}  // namespace link_shortener
