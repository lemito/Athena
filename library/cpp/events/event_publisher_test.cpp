#include <gtest/gtest.h>

#include <string>

#include "event_publisher.hpp"

namespace {

class RecordingPublisher final : public athena::events::EventPublisher {
 public:
  userver::utils::expected<void, std::string> Publish(
      athena::events::Event event) override {
    topic = std::string(event.topic);
    key = std::string(event.key);
    payload = std::string(event.payload);
    return {};
  }

  std::string topic;
  std::string key;
  std::string payload;
};

TEST(EventPublisher, PreservesEventFields) {
  RecordingPublisher publisher;

  ASSERT_TRUE(publisher.Publish({
      .topic = "athena.auth.user-registered.v1",
      .key = "user-42",
      .payload = R"({"user_id":"user-42","email":"user@example.com"})",
  }));

  EXPECT_EQ(publisher.topic, "athena.auth.user-registered.v1");
  EXPECT_EQ(publisher.key, "user-42");
  EXPECT_EQ(publisher.payload,
            R"({"user_id":"user-42","email":"user@example.com"})");
}

}  // namespace
