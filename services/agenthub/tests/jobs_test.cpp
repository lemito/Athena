#include "jobs.hpp"
#include "job_queries.hpp"

#include <gtest/gtest.h>
#include <sqlite3.h>

#include <sys/wait.h>
#include <unistd.h>
#include <barrier>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <stdexcept>

namespace agenthub::jobs {
namespace {
using enum State;
using enum Status;

TEST(Jobs, RequestIdentityIncludesInputAndRetryPolicy) {
  std::optional<Job> job;
  EXPECT_EQ(Apply(job, Inspect{}, 0), kMissing);
  EXPECT_EQ(Apply(job, Submit{""}, 0), kInvalid);
  EXPECT_EQ(Apply(job, Submit{std::string(kMaxBytes + 1, 'a')}, 0), kInvalid);
  ASSERT_EQ(Apply(job, Submit{"read", false}, 0), kChanged);
  EXPECT_EQ(Apply(job, Submit{"read", false}, 0), kUnchanged);
  EXPECT_EQ(Apply(job, Submit{"write", false}, 0), kConflict);
  EXPECT_EQ(Apply(job, Submit{"read", true}, 0), kConflict);
  EXPECT_EQ(Apply(job, Cancel{}, 0), kChanged);
  EXPECT_EQ(Apply(job, Cancel{}, 1), kUnchanged);
  EXPECT_EQ(Apply(job, Submit{"read", false}, 1), kUnchanged);
  EXPECT_EQ(Apply(job, Claim{}, "a", 1), kConflict);
  EXPECT_EQ(job->state, kCancelled);
}

TEST(Jobs, RenewalAndFinishRequireLiveAttemptAndDevice) {
  std::optional<Job> job = Job{"read", false};
  ASSERT_EQ(Apply(job, Claim{}, "a", 0), kChanged);
  EXPECT_EQ(Apply(job, Claim{}, "a", 1), kConflict);
  EXPECT_EQ(Apply(job, Renew{1}, "b", 2), kConflict);
  EXPECT_EQ(Apply(job, Finish{1, kCompleted, "result"}, "b", 2), kConflict);
  ASSERT_EQ(Apply(job, Renew{1}, "a", 10), kChanged);
  EXPECT_EQ(job->lease_until_us, kLeaseUs + 10);
  EXPECT_EQ(Apply(job, Claim{}, "b", kLeaseUs), kConflict);
  const auto expiry = job->lease_until_us;
  EXPECT_EQ(Apply(job, Renew{1}, "a", expiry), kConflict);
  EXPECT_EQ(Apply(job, Finish{1, kCompleted, "late"}, "a", expiry), kConflict);
  ASSERT_EQ(Apply(job, Claim{}, "a", expiry), kChanged);
  EXPECT_EQ(job->attempt, 2);
  EXPECT_EQ(Apply(job, Renew{1}, "a", expiry), kConflict);
  EXPECT_EQ(Apply(job, Finish{1, kCompleted, "old"}, "a", expiry), kConflict);
  EXPECT_EQ(Apply(job, Finish{2, kCompleted, std::string(kMaxBytes + 1, 'a')},
                  "a", expiry),
            kInvalid);
  EXPECT_EQ(Apply(job, Finish{2, kFailed, "failed"}, "a", expiry), kChanged);
  EXPECT_EQ(Apply(job, Finish{2, kFailed, "failed"}, "a", expiry + 1),
            kUnchanged);
  EXPECT_EQ(Apply(job, Cancel{}, expiry + 1), kConflict);
  EXPECT_EQ(job->state, kFailed);
}

TEST(Jobs, CancelFencesWorkerAndDoesNotRequeue) {
  std::optional<Job> job = Job{"read", false};
  ASSERT_EQ(Apply(job, Claim{}, "a", 0), kChanged);
  EXPECT_EQ(Apply(job, Cancel{}, 1), kChanged);
  EXPECT_EQ(Apply(job, Renew{1}, "a", 2), kConflict);
  EXPECT_EQ(Apply(job, Finish{1, kCompleted, "late"}, "a", 3), kConflict);
  EXPECT_EQ(Apply(job, Claim{}, "b", kLeaseUs), kConflict);
  EXPECT_EQ(job->state, kCancelled);
}

TEST(Jobs, UnknownEffectRequiresOwnerReconciliation) {
  for (const auto cause : {"timeout", "cancel", "uncertain"}) {
    std::optional<Job> job;
    ASSERT_EQ(Apply(job, Submit{"publish"}, 0), kChanged);
    ASSERT_EQ(Apply(job, Claim{}, "a", 0), kChanged);
    const Resolve verified{1, kCompleted, "verified"};
    EXPECT_EQ(Apply(job, verified, 1), kConflict);
    if (std::string_view(cause) == "timeout") {
      EXPECT_EQ(Apply(job, Claim{}, "b", kLeaseUs), kConflict);
      EXPECT_EQ(Apply(job, Inspect{}, kLeaseUs), kChanged);
    } else if (std::string_view(cause) == "cancel") {
      EXPECT_EQ(Apply(job, Cancel{}, 1), kChanged);
    } else {
      EXPECT_EQ(Apply(job, Finish{1, kReview, "unknown"}, "a", 1), kChanged);
    }
    EXPECT_EQ(job->state, kReview);
    EXPECT_EQ(Apply(job, Claim{}, "b", kLeaseUs), kConflict);
    EXPECT_EQ(Apply(job, Finish{1, kCompleted, "late"}, "a", kLeaseUs),
              kConflict);
    EXPECT_EQ(Apply(job, Resolve{2, kFailed, "wrong"}, kLeaseUs), kConflict);
    EXPECT_EQ(Apply(job, verified, kLeaseUs), kChanged);
    EXPECT_EQ(Apply(job, verified, kLeaseUs), kUnchanged);
    EXPECT_EQ(Apply(job, Resolve{1, kFailed, "changed"}, kLeaseUs), kConflict);
    EXPECT_EQ(job->result, "verified");
  }
}

// Test-only storage. A fresh connection for each operation makes the persisted
// row the only source of state. SQLite serializes writers before the read.
class LocalJobs : public testing::Test {
 protected:
  using Db = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
  using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
  std::string filename;

  Db Connect() const {
    sqlite3* raw = nullptr;
    const int rc = sqlite3_open(filename.c_str(), &raw);
    Db db(raw, sqlite3_close);
    if (rc != SQLITE_OK) {
      throw std::runtime_error("Cannot open test database");
    }
    sqlite3_busy_timeout(raw, 5000);
    return db;
  }

  static void Exec(sqlite3* db, const char* sql) {
    if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK) {
      throw std::runtime_error(sqlite3_errmsg(db));
    }
  }

  void SetUp() override {
    filename = (std::filesystem::temp_directory_path() / "athena-jobs-XXXXXX")
                   .string();
    const int fd = mkstemp(filename.data());
    ASSERT_GE(fd, 0);
    close(fd);
    const auto root = std::filesystem::path(JOB_MIGRATION).parent_path();
    for (const auto* name :
         {"0001_agenthub.sql", "0002_jobs.sql", "0003_job_runs.sql"}) {
      std::ifstream migration(root / name);
      ASSERT_TRUE(migration);
      std::string ddl{std::istreambuf_iterator<char>(migration), {}};
      ddl.resize(ddl.find("-- +goose Down"));
      // SQLite assigns numeric affinity to unknown types such as Utf8.
      for (auto pos = ddl.find("Utf8"); pos != std::string::npos;
           pos = ddl.find("Utf8")) {
        ddl.replace(pos, 4, "TEXT");
      }
      Exec(Connect().get(), ddl.c_str());
    }
  }

  void TearDown() override {
    std::filesystem::remove(filename);
  }

  static void Bind(sqlite3_stmt* stmt, const char* name,
                   std::string_view text) {
    const auto index = sqlite3_bind_parameter_index(stmt, name);
    ASSERT_EQ(
        sqlite3_bind_text(stmt, index, text.data(),
                          static_cast<int>(text.size()), SQLITE_TRANSIENT),
        SQLITE_OK);
  }

  static void Bind(sqlite3_stmt* stmt, const char* name, int64_t value) {
    ASSERT_EQ(sqlite3_bind_int64(stmt, sqlite3_bind_parameter_index(stmt, name),
                                 value),
              SQLITE_OK);
  }

  template <typename... Args>
  std::pair<Status, std::optional<Job>> Run(const std::string& workspace,
                                            const Args&... args) const {
    auto db = Connect();
    Exec(db.get(), "BEGIN IMMEDIATE");
    auto prepare = [&](const char* sql) {
      sqlite3_stmt* stmt = nullptr;
      if (sqlite3_prepare_v2(db.get(), sql, -1, &stmt, nullptr) != SQLITE_OK) {
        throw std::runtime_error(sqlite3_errmsg(db.get()));
      }
      Bind(stmt, "$w", workspace);
      Bind(stmt, "$id", "request");
      return Statement(stmt, sqlite3_finalize);
    };
    std::optional<Job> job;
    {
      auto read = prepare(kLoad);
      auto text = [&](int index) {
        return std::string(reinterpret_cast<const char*>(
                               sqlite3_column_text(read.get(), index)),
                           sqlite3_column_bytes(read.get(), index));
      };
      const auto rc = sqlite3_step(read.get());
      if (rc == SQLITE_ROW) {
        job = Job{text(0),
                  sqlite3_column_int(read.get(), 1) != 0,
                  ParseState(text(2)),
                  sqlite3_column_int64(read.get(), 3),
                  text(4),
                  sqlite3_column_int64(read.get(), 5),
                  text(6)};
      } else if (rc != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(db.get()));
      }
    }
    const auto status = Apply(job, args...);
    if (status == kChanged) {
      auto write = prepare(kStore);
      Bind(write.get(), "$input", job->input);
      Bind(write.get(), "$external", job->external_action);
      Bind(write.get(), "$state", StateName(job->state));
      Bind(write.get(), "$attempt", job->attempt);
      Bind(write.get(), "$device", job->device);
      Bind(write.get(), "$until", job->lease_until_us);
      Bind(write.get(), "$result", job->result);
      if (sqlite3_step(write.get()) != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(db.get()));
      }
    }
    Exec(db.get(), "COMMIT");
    return {status, job};
  }
};

TEST_F(LocalJobs, SessionBindingAndRevocation) {
  auto db = Connect();
  Exec(db.get(), R"(
    INSERT INTO agenthub_devices(workspace_id,id,token_hash,revoked) VALUES
        ('one','a','hash',false),('one','b','hash-b',false),('two','a','other',false);
    INSERT INTO agenthub_sessions(workspace_id,id,device_id,last_sequence) VALUES
        ('one','fresh','a',0),('one','used','a',1),('two','fresh','a',0);
  )");
  auto prepare = [&](const char* query, const char* device, int64_t attempt) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db.get(), query, -1, &stmt, nullptr) != SQLITE_OK) {
      throw std::runtime_error(sqlite3_errmsg(db.get()));
    }
    Bind(stmt, "$w", "one");
    Bind(stmt, "$device", device);
    Bind(stmt, "$attempt", attempt);
    Bind(stmt, "$id", "request");
    return Statement(stmt, sqlite3_finalize);
  };
  auto allowed = [&](const char* session, const char* device, int64_t attempt,
                     bool claim) {
    auto stmt = prepare(kRunAccess, device, attempt);
    Bind(stmt.get(), "$session", session);
    Bind(stmt.get(), "$claim", claim);
    const auto rc = sqlite3_step(stmt.get());
    EXPECT_TRUE(rc == SQLITE_ROW || rc == SQLITE_DONE);
    return rc == SQLITE_ROW;
  };
  EXPECT_TRUE(allowed("fresh", "a", 0, true));
  EXPECT_FALSE(allowed("fresh", "b", 0, true));
  EXPECT_FALSE(allowed("used", "a", 0, true));
  EXPECT_FALSE(allowed("fresh", "a", 1, false));
  auto insert = prepare(kBindRun, "a", 1);
  Bind(insert.get(), "$session", "fresh");
  Bind(insert.get(), "$now", 12);
  ASSERT_EQ(sqlite3_step(insert.get()), SQLITE_DONE);
  EXPECT_FALSE(allowed("fresh", "a", 1, true));
  EXPECT_TRUE(allowed("fresh", "a", 1, false));
  EXPECT_FALSE(allowed("fresh", "a", 2, false));
  EXPECT_FALSE(allowed("fresh", "b", 1, false));
  Exec(db.get(),
       "UPDATE agenthub_devices SET revoked=true WHERE workspace_id='one' AND "
       "id='a'");
  EXPECT_FALSE(allowed("fresh", "a", 1, false));
  Exec(db.get(),
       "INSERT INTO agenthub_sessions(workspace_id,id,device_id,last_sequence) "
       "VALUES ('one','new','a',0)");
  EXPECT_FALSE(allowed("new", "a", 0, true));
}

TEST_F(LocalJobs, LostReplyAfterCommitDoesNotRepeatExternalAction) {
  ASSERT_EQ(Run("one", Submit{"publish"}, 0).first, kChanged);
  ASSERT_EQ(Run("one", Claim{}, "a", 0).first, kChanged);
  const Finish done{1, kCompleted, "receipt"};
  const auto child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    // Lose the process after commit, before delivering the acknowledgement.
    _exit(Run("one", done, "a", 1).first == kChanged ? 0 : 1);
  }
  int status = 0;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFEXITED(status));
  ASSERT_EQ(WEXITSTATUS(status), 0);
  EXPECT_EQ(Run("one", done, "a", kLeaseUs).first, kUnchanged);
  EXPECT_EQ(Run("one", Claim{}, "b", kLeaseUs).first, kConflict);
  const auto persisted = Run("one", Inspect{}, kLeaseUs).second.value();
  EXPECT_EQ(persisted.result, "receipt");
}

TEST_F(LocalJobs, CompetingResultsCannotOverwriteTheWinner) {
  ASSERT_EQ(Run("one", Submit{"read", false}, 0).first, kChanged);
  ASSERT_EQ(Run("one", Claim{}, "a", 0).first, kChanged);
  std::barrier start(2);
  auto finish = [&](const char* result) {
    start.arrive_and_wait();
    return Run("one", Finish{1, kCompleted, result}, "a", 1).first;
  };
  auto first = std::async(std::launch::async, finish, "first");
  const auto b = finish("second");
  const auto a = first.get();
  ASSERT_TRUE((a == kChanged && b == kConflict) ||
              (b == kChanged && a == kConflict));
  const auto persisted = Run("one", Inspect{}, 2).second.value();
  EXPECT_EQ(persisted.result, a == kChanged ? "first" : "second");
}

TEST_F(LocalJobs, OneConcurrentClaimAndOneResultAcrossRestarts) {
  ASSERT_EQ(Run("one", Submit{"тест", false}, 0).first, kChanged);
  EXPECT_EQ(Run("two", Inspect{}, 0).first, kMissing);
  ASSERT_EQ(Run("two", Submit{"other", false}, 0).first, kChanged);
  std::barrier start(2);
  auto claim = [&](const char* device) {
    start.arrive_and_wait();
    return Run("one", Claim{}, device, 0).first;
  };
  auto first = std::async(std::launch::async, claim, "a");
  const auto b = claim("b");
  const auto a = first.get();
  ASSERT_TRUE((a == kChanged && b == kConflict) ||
              (b == kChanged && a == kConflict));
  const auto device = a == kChanged ? "a" : "b";
  const auto running = Run("one", Inspect{}, 1).second.value();
  EXPECT_EQ(running.input, "тест");
  EXPECT_EQ(running.attempt, 1);
  EXPECT_EQ(running.device, device);
  EXPECT_EQ(Run("one", Inspect{}, kLeaseUs).second->state, kQueued);
  ASSERT_EQ(Run("one", Claim{}, "c", kLeaseUs).first, kChanged);
  EXPECT_EQ(Run("one", Finish{1, kCompleted, "late"}, device, kLeaseUs).first,
            kConflict);
  const Finish done{2, kCompleted, "result"};
  EXPECT_EQ(Run("one", done, "c", kLeaseUs).first, kChanged);
  EXPECT_EQ(Run("one", done, "c", 2 * kLeaseUs).first, kUnchanged);
  EXPECT_EQ(Run("one", Finish{2, kCompleted, "other"}, "c", 2 * kLeaseUs).first,
            kConflict);
  EXPECT_EQ(Run("one", Inspect{}, 2 * kLeaseUs).second->result, "result");
  EXPECT_EQ(Run("two", Inspect{}, 2 * kLeaseUs).second->state, kQueued);
}
}  // namespace
}  // namespace agenthub::jobs
