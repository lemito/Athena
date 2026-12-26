#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <string>

#include <userver/components/component_base.hpp>
#include <userver/kafka/consumer_scope.hpp>
#include <userver/ydb/table.hpp>

namespace link_shortener {

struct Click {
  std::string event_id;
  std::string link_id;
  std::chrono::system_clock::time_point occurred_at;
};

Click ParseClick(const userver::kafka::Message& message);

class ClickConsumer final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "click-consumer";
  ClickConsumer(const userver::components::ComponentConfig& config,
                const userver::components::ComponentContext& context);

 private:
  void Consume(const userver::kafka::Message& message);

  std::shared_ptr<userver::ydb::TableClient> table_;
  std::atomic<std::int64_t> event_delay_seconds_{0};
  // Keep the subscription last so polling stops before the callback's state is destroyed.
  userver::kafka::ConsumerScope consumer_;
};

}  // namespace link_shortener
