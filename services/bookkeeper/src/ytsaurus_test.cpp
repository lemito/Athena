#include "ytsaurus.hpp"
#include <cstdlib>
#include <userver/clients/http/standalone_client.hpp>
#include <userver/engine/task/current_task.hpp>
#include <userver/engine/task/task.hpp>
#include <userver/engine/task/task_with_result.hpp>
#include <userver/formats/json/serialize.hpp>
#include <userver/formats/json/value_builder.hpp>
#include <userver/utest/utest.hpp>

UTEST(Ytsaurus, RealTabletTransactions) {
  const auto* proxy = std::getenv("ATHENA_TEST_YT_PROXY");
  if (!proxy) {
    GTEST_SKIP() << "Set ATHENA_TEST_YT_PROXY for the real backend gate";
  }
  auto http = userver::clients::http::CreateStandaloneHttpClient(
      {"notes-test", 1}, {},
      userver::engine::current_task::GetBlockingTaskProcessor());
  bookkeeper::Ytsaurus client(*http, proxy, std::getenv("ATHENA_YT_TOKEN"),
                              "//home/athena/dev/bookkeeper/notes");
  client.Ready();
  auto row = userver::formats::json::FromString(
      R"({"owner_id":"cpp-probe","note_id":"first","title":"Первая","body":"Текст","tags":"[]","created_at":1,"updated_at":1,"version":1})");
  client.Put(row);
  ASSERT_EQ(client.Lookup("cpp-probe", "first")[0]["version"].As<int>(), 1);
  ASSERT_EQ(client.Page("cpp-probe", "", 20).GetSize(), 1);
  for (bool remove : {false, true}) {
    client.Put(row);
    bookkeeper::Transaction first(client), second(client);
    ASSERT_EQ(
        client.Lookup("cpp-probe", "first", first.Id())[0]["version"].As<int>(),
        1);
    ASSERT_EQ(client.Lookup("cpp-probe", "first", second.Id())[0]["version"]
                  .As<int>(),
              1);
    userver::formats::json::ValueBuilder changed(row);
    changed["version"] = 2;
    client.Put(changed.ExtractValue(), first.Id());
    if (remove) {
      client.Delete("cpp-probe", "first", second.Id());
    } else {
      userver::formats::json::ValueBuilder other(row);
      other["version"] = 2;
      client.Put(other.ExtractValue(), second.Id());
    }
    first.Commit();
    try {
      second.Commit();
      FAIL() << "concurrent commit succeeded";
    } catch (const bookkeeper::StorageError& error) {
      EXPECT_TRUE(error.conflict);
    }
    EXPECT_EQ(client.Lookup("cpp-probe", "first")[0]["version"].As<int>(), 2);
  }
  bookkeeper::Transaction deletion(client);
  client.Delete("cpp-probe", "first", deletion.Id());
  deletion.Commit();
  EXPECT_EQ(client.Lookup("cpp-probe", "first").GetSize(), 0);
}

#include <userver/clients/http/error.hpp>
#include <userver/engine/sleep.hpp>
#include <userver/utest/http_server_mock.hpp>
#include <userver/utils/async.hpp>

UTEST(Ytsaurus, ProtocolAndNumericConflict) {
  userver::utest::HttpServerMock server([](const auto& request) {
    EXPECT_EQ(request.path, "/api/v4/commit_transaction");
    EXPECT_EQ(request.method, userver::clients::http::HttpMethod::kPost);
    EXPECT_EQ(userver::formats::json::FromString(request.body)["transaction_id"]
                  .template As<std::string>(),
              "tx");
    return userver::utest::HttpServerMock::HttpResponse{
        400, {}, R"({"code":1,"inner_errors":[{"code":1700}]})"};
  });
  auto http = userver::clients::http::CreateStandaloneHttpClient(
      {"notes-test", 1}, {},
      userver::engine::current_task::GetBlockingTaskProcessor());
  bookkeeper::Ytsaurus client(*http, server.GetBaseUrl(), "test-token",
                              "//home/athena/test/bookkeeper/notes");
  try {
    client.Commit("tx");
    FAIL();
  } catch (const bookkeeper::StorageError& error) {
    EXPECT_TRUE(error.conflict);
  }
}

UTEST(Ytsaurus, DeadlineAndCancellation) {
  userver::utest::HttpServerMock server([](const auto&) {
    userver::engine::SleepFor(std::chrono::seconds{3});
    return userver::utest::HttpServerMock::HttpResponse{200, {}, "{}"};
  });
  auto http = userver::clients::http::CreateStandaloneHttpClient(
      {"notes-test", 1}, {},
      userver::engine::current_task::GetBlockingTaskProcessor());
  bookkeeper::Ytsaurus client(*http, server.GetBaseUrl(), "test-token",
                              "//home/athena/test/bookkeeper/notes");
  EXPECT_THROW(client.Begin(), userver::clients::http::TimeoutException);
  auto task = userver::utils::Async("cancel-notes", [&] { client.Begin(); });
  userver::engine::SleepFor(std::chrono::milliseconds{50});
  task.RequestCancel();
  task.Wait();
  EXPECT_TRUE(task.IsFinished());
  EXPECT_THROW(task.Get(), std::exception);
}
