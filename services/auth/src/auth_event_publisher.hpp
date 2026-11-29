#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

#include <userver/ydb/table.hpp>

#include <library/cpp/events/event_publisher.hpp>

namespace auth_service {

class AuthEventPublisher final {
 public:
  AuthEventPublisher(std::shared_ptr<userver::ydb::TableClient> table_client,
                     athena::events::EventPublisher& publisher)
      : table_client_(std::move(table_client)), publisher_(publisher) {}

  std::size_t PublishPending(std::size_t limit);

 private:
  static std::string TopicFor(std::string_view event_type,
                              std::uint32_t event_version);

  std::shared_ptr<userver::ydb::TableClient> table_client_;
  athena::events::EventPublisher& publisher_;
};

}  // namespace auth_service
