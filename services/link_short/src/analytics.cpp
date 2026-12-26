#include "analytics.hpp"

#include <charconv>
#include <stdexcept>
#include <tuple>

#include <userver/components/component_config.hpp>
#include <userver/components/component_context.hpp>
#include <userver/components/container.hpp>
#include <userver/kafka/consumer_component.hpp>
#include <userver/storages/clickhouse/component.hpp>
#include <userver/storages/clickhouse/execution_result.hpp>
#include <userver/storages/clickhouse/io/columns/datetime_column.hpp>
#include <userver/storages/clickhouse/io/columns/string_column.hpp>
#include <userver/storages/clickhouse/io/columns/uint64_column.hpp>
#include <userver/utils/datetime.hpp>
#include <userver/yaml_config/merge_schemas.hpp>
#include <userver/ydb/component.hpp>
#include <userver/ydb/types.hpp>

#include "click_consumer.hpp"

namespace link_shortener {

struct ClickColumns {
  std::vector<std::string> links;
  std::vector<std::string> events;
  std::vector<std::chrono::system_clock::time_point> timestamps;
};

struct Coverage {
  std::string start;
};

}  // namespace link_shortener

USERVER_NAMESPACE_BEGIN
namespace storages::clickhouse::io {
template <> struct CppToClickhouse<link_shortener::ClickColumns> {
  using mapped_type = std::tuple<columns::StringColumn, columns::StringColumn, columns::DateTimeColumn>;
};
template <> struct CppToClickhouse<link_shortener::AnalyticsDay> {
  using mapped_type = std::tuple<columns::StringColumn, columns::UInt64Column>;
};
template <> struct CppToClickhouse<link_shortener::Coverage> {
  using mapped_type = std::tuple<columns::StringColumn>;
};
}  // namespace storages::clickhouse::io
USERVER_NAMESPACE_END

namespace link_shortener {
namespace {

namespace ch = userver::storages::clickhouse;
using namespace std::chrono_literals;

std::chrono::sys_days ParseDate(std::string_view value) {
  if (value.size() != 10 || value[4] != '-' || value[7] != '-') {
    throw std::invalid_argument("expected UTC date YYYY-MM-DD");
  }
  auto number = [](std::string_view part) {
    unsigned result{};
    const auto parsed = std::from_chars(part.data(), part.data() + part.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != part.data() + part.size()) {
      throw std::invalid_argument("invalid UTC date");
    }
    return result;
  };
  const auto year = number(value.substr(0, 4));
  const std::chrono::year_month_day day{
      std::chrono::year{static_cast<int>(year)},
      std::chrono::month{number(value.substr(5, 2))},
      std::chrono::day{number(value.substr(8, 2))}};
  if (year < 1970 || year > 2105 || !day.ok()) {
    throw std::invalid_argument("invalid UTC date");
  }
  return std::chrono::sys_days{day};
}

}  // namespace

void ValidateAnalyticsPeriod(std::string_view from, std::string_view to) {
  const auto start = ParseDate(from);
  const auto end = ParseDate(to);
  if (end <= start || end - start > std::chrono::days{90}) {
    throw std::invalid_argument("expected a half-open UTC interval of 1 to 90 days");
  }
}

Analytics::Analytics(const userver::components::ComponentConfig& config,
                     const userver::components::ComponentContext& context)
    : ComponentBase(config, context) {
  if (config["enabled"].As<bool>()) {
    reader_ = context.FindComponent<userver::components::ClickHouse>("clickhouse-reader").GetCluster();
    writer_ = context.FindComponent<userver::components::ClickHouse>("clickhouse-writer").GetCluster();
    table_ = context.FindComponent<userver::ydb::YdbComponent>().GetTableClient("sampledb");
  }
  namespace deps = userver::chaotic::openapi::server::dependencies;
  auto& factories = context.FindComponent<userver::components::Container<deps::Factories>>().Get();
  factories.Register([this]() -> const Analytics& { return *this; });
}

userver::yaml_config::Schema Analytics::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<userver::components::ComponentBase>(R"(
type: object
description: Optional daily click analytics
additionalProperties: false
properties:
    enabled:
        type: boolean
        description: Enable ClickHouse clients independently of core link operations
)");
}

AnalyticsReport Analytics::Read(std::string_view link_id, std::string_view from, std::string_view to) const {
  ValidateAnalyticsPeriod(from, to);
  if (!reader_) throw std::runtime_error("analytics disabled");
  AnalyticsReport report;
  report.days = reader_->Execute(
      ch::CommandControl{2000ms},
      ch::Query{"SELECT toString(toDate(occurred_at, 'UTC')), uniqExact(event_id) "
                "FROM link_clicks WHERE link_id = {} "
                "AND occurred_at >= toDateTime({}, 'UTC') AND occurred_at < toDateTime({}, 'UTC') "
                "GROUP BY toDate(occurred_at, 'UTC') ORDER BY toDate(occurred_at, 'UTC') "
                "SETTINGS max_threads=1, max_memory_usage=67108864, max_execution_time=2, "
                "max_rows_to_read=1000000"},
      std::string(link_id), std::string(from), std::string(to)).AsContainer<std::vector<AnalyticsDay>>();
  for (const auto& day : report.days) report.total += static_cast<std::int64_t>(day.clicks);
  const auto coverage = reader_->Execute(
      ch::CommandControl{2000ms},
      ch::Query{"SELECT formatDateTime(greatest(min(started_at), now() - INTERVAL 90 DAY), "
                "'%Y-%m-%dT%H:%i:%SZ', 'UTC') FROM analytics_coverage HAVING count() > 0"})
      .AsContainer<std::vector<Coverage>>();
  if (coverage.empty()) throw std::runtime_error("analytics coverage unavailable");
  report.coverage_start = coverage.front().start;
  return report;
}

void Analytics::Consume(userver::kafka::MessageBatchView messages) const {
  if (!writer_ || !table_) throw std::runtime_error("analytics disabled");
  ClickColumns batch;
  for (const auto& message : messages) {
    Click click;
    try {
      click = ParseClick(message);
    } catch (const std::exception&) {
      table_->ExecuteDataQuery(
          userver::ydb::Query{
              "DECLARE $topic AS Utf8; DECLARE $partition AS Int32; DECLARE $offset AS Int64; "
              "UPSERT INTO `analytics_event_quarantine` "
              "(consumer_group, topic, partition_id, message_offset, reason) "
              "VALUES (\"athena-link-analytics-v1\"u, $topic, $partition, $offset, "
              "\"invalid link.clicked.v1 message\"u)"},
          "$topic", userver::ydb::Utf8{message.GetTopic()},
          "$partition", static_cast<std::int32_t>(message.GetPartition()),
          "$offset", message.GetOffset());
      continue;
    }
    batch.links.push_back(std::move(click.link_id));
    batch.events.push_back(std::move(click.event_id));
    batch.timestamps.push_back(click.occurred_at);
  }
  if (!batch.links.empty()) {
    writer_->Insert(ch::CommandControl{2000ms}, "link_clicks", {"link_id", "event_id", "occurred_at"}, batch);
  }
}

AnalyticsConsumer::AnalyticsConsumer(const userver::components::ComponentConfig& config,
                                     const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      consumer_(context.FindComponent<userver::kafka::ConsumerComponent>("kafka-consumer-analytics").GetConsumer()) {
  const auto& analytics = context.FindComponent<Analytics>();
  consumer_.Start([this, &analytics](userver::kafka::MessageBatchView messages) {
    analytics.Consume(messages);
    // A crash here re-delivers the batch; reports deduplicate by event_id.
    consumer_.AsyncCommit();
  });
}

}  // namespace link_shortener
