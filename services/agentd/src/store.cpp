#include "store.hpp"
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <userver/crypto/random.hpp>
#include <userver/formats/json.hpp>
#include <userver/utils/encoding/hex.hpp>

namespace agentd {
namespace {
class Statement {
 public:
  Statement(sqlite3* db, const char* sql) {
    if (sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr) != SQLITE_OK) {
      throw std::runtime_error("local database statement failed");
    }
  }
  ~Statement() {
    sqlite3_finalize(stmt_);
  }
  void Bind(int index, const std::string& value) {
    if (sqlite3_bind_text(stmt_, index, value.data(),
                          static_cast<int>(value.size()),
                          SQLITE_TRANSIENT) != SQLITE_OK) {
      throw std::runtime_error("local database binding failed");
    }
  }
  void Bind(int index, long long value) {
    if (sqlite3_bind_int64(stmt_, index, value) != SQLITE_OK) {
      throw std::runtime_error("local database binding failed");
    }
  }
  bool Next() {
    const int result = sqlite3_step(stmt_);
    if (result != SQLITE_ROW && result != SQLITE_DONE) {
      throw std::runtime_error("local database operation failed");
    }
    return result == SQLITE_ROW;
  }
  std::string Text(int index) {
    const auto* value = sqlite3_column_text(stmt_, index);
    return value ? reinterpret_cast<const char*>(value) : "";
  }
  long long Number(int index) {
    return sqlite3_column_int64(stmt_, index);
  }

 private:
  sqlite3_stmt* stmt_{};
};
int PrivateFile(const std::string& path) {
  int fd = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd < 0) {
    throw std::runtime_error("cannot open private state file");
  }
  struct stat info {};
  if (fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_uid != getuid() ||
      (info.st_mode & 077) || info.st_nlink != 1) {
    close(fd);
    throw std::runtime_error(
        "state files must be owned by this user with mode 0600");
  }
  return fd;
}
}  // namespace
std::string NewId() {
  return userver::utils::encoding::ToHex(
      userver::crypto::GenerateRandomBlock(16));
}
Store::Store(const std::string& directory) {
  std::filesystem::create_directories(
      std::filesystem::path(directory).parent_path());
  if (mkdir(directory.c_str(), 0700) && errno != EEXIST) {
    throw std::runtime_error("cannot create state directory");
  }
  struct stat info {};
  if (lstat(directory.c_str(), &info) || !S_ISDIR(info.st_mode) ||
      info.st_uid != getuid() || (info.st_mode & 077)) {
    throw std::runtime_error(
        "state directory must be owned by this user with mode 0700");
  }
  lock_ = PrivateFile(directory + "/lock");
  if (flock(lock_, LOCK_EX | LOCK_NB)) {
    close(lock_);
    lock_ = -1;
    throw std::runtime_error(
        "another agentd process is using this state directory");
  }
  const auto path = directory + "/state.sqlite3";
  const int fd = PrivateFile(path);
  close(fd);
  if (sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READWRITE, nullptr) !=
      SQLITE_OK) {
    if (db_) {
      sqlite3_close(db_);
    }
    close(lock_);
    throw std::runtime_error("cannot open local database");
  }
  sqlite3_busy_timeout(db_, 2000);
  Exec(
      "PRAGMA journal_mode=DELETE; PRAGMA synchronous=FULL; PRAGMA "
      "foreign_keys=ON;");
  Exec(
      "CREATE TABLE IF NOT EXISTS config(key TEXT PRIMARY KEY,value TEXT NOT "
      "NULL);"
      "CREATE TABLE IF NOT EXISTS sessions(id TEXT PRIMARY KEY,title TEXT NOT "
      "NULL,device TEXT NOT NULL,next_sequence INTEGER NOT NULL DEFAULT "
      "1,created INTEGER NOT NULL DEFAULT 0,state TEXT NOT NULL DEFAULT "
      "'running',terminal INTEGER NOT NULL DEFAULT 0);"
      "CREATE TABLE IF NOT EXISTS events(session TEXT NOT NULL,sequence "
      "INTEGER NOT NULL,id TEXT NOT NULL,kind TEXT NOT NULL,payload TEXT NOT "
      "NULL,PRIMARY KEY(session,sequence),FOREIGN KEY(session) REFERENCES "
      "sessions(id));"
      "CREATE TABLE IF NOT EXISTS archived_sessions(task TEXT PRIMARY KEY,"
      "session TEXT NOT NULL UNIQUE REFERENCES sessions(id));"
      "CREATE TABLE IF NOT EXISTS event_history(session TEXT NOT NULL,sequence "
      "INTEGER NOT NULL,id TEXT NOT NULL,kind TEXT NOT NULL,payload TEXT NOT "
      "NULL,PRIMARY KEY(session,sequence));"
      "CREATE TABLE IF NOT EXISTS event_delivery(session TEXT NOT NULL,"
      "sequence INTEGER NOT NULL,queued_ms INTEGER NOT NULL,acked_ms INTEGER,"
      "PRIMARY KEY(session,sequence));"
      "CREATE TRIGGER IF NOT EXISTS time_archived_event AFTER INSERT ON "
      "event_history "
      "BEGIN INSERT INTO event_delivery(session,sequence,queued_ms) VALUES("
      "NEW.session,NEW.sequence,CAST((julianday('now')-2440587.5)*86400000 AS "
      "INTEGER)); END;"
      // Ack is the only deletion from the outbox. Record its time atomically.
      "CREATE TRIGGER IF NOT EXISTS time_event_ack AFTER DELETE ON events "
      "BEGIN UPDATE event_delivery SET "
      "acked_ms=CAST((julianday('now')-2440587.5)*86400000 AS INTEGER) "
      "WHERE session=OLD.session AND sequence=OLD.sequence AND acked_ms IS "
      "NULL; END;"
      "CREATE TRIGGER IF NOT EXISTS archive_event AFTER INSERT ON events "
      "WHEN EXISTS(SELECT 1 FROM archived_sessions WHERE session=NEW.session) "
      "BEGIN INSERT INTO event_history VALUES(NEW.session,NEW.sequence,NEW.id,"
      "NEW.kind,NEW.payload); END;"
      "UPDATE sessions SET state='interrupted' WHERE state='running';");
}
Store::~Store() {
  if (db_) {
    sqlite3_close(db_);
  }
  if (lock_ >= 0) {
    close(lock_);
  }
}
void Store::Exec(const char* sql) {
  if (sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) != SQLITE_OK) {
    throw std::runtime_error("local database transaction failed");
  }
}
std::string Store::Get(const std::string& key) {
  Statement query(db_, "SELECT value FROM config WHERE key=?");
  query.Bind(1, key);
  return query.Next() ? query.Text(0) : "";
}
void Store::Set(const std::string& key, const std::string& value) {
  Statement query(db_,
                  "INSERT INTO config(key,value) VALUES (?,?) ON CONFLICT(key) "
                  "DO UPDATE SET value=excluded.value");
  query.Bind(1, key);
  query.Bind(2, value);
  query.Next();
}
void Store::Credentials(const Json& response, const std::string& server,
                        const std::string& ca_file) {
  const auto access = response["access_token"].As<std::string>();
  const auto refresh = response["refresh_token"].As<std::string>();
  const auto user = response["user"]["id"].As<std::string>();
  if (access.empty() || refresh.empty() || user.empty() ||
      (!Get("user").empty() && Get("user") != user)) {
    throw std::runtime_error("credentials do not match this local account");
  }
  Exec("BEGIN IMMEDIATE");
  try {
    Set("user", user);
    Set("access", access);
    Set("refresh", refresh);
    Set("refresh_pending", "");
    if (!server.empty()) {
      Set("server", server);
      Set("ca_file", ca_file);
    }
    Exec("COMMIT");
  } catch (...) {
    Exec("ROLLBACK");
    throw;
  }
}
void Store::Device(const std::string& id, const std::string& token) {
  if (id.size() != 32 || token.size() != 64) {
    throw std::runtime_error("invalid device credentials");
  }
  Exec("BEGIN IMMEDIATE");
  try {
    Set("device", id);
    Set("device_token", token);
    Set("pending_device", "");
    Exec("COMMIT");
  } catch (...) {
    Exec("ROLLBACK");
    throw;
  }
}
std::string Store::Create(const std::string& title,
                          const std::string& archive_task) {
  const auto id = NewId();
  Exec("BEGIN IMMEDIATE");
  try {
    Statement query(db_,
                    "INSERT INTO sessions(id,title,device) VALUES (?,?,?)");
    query.Bind(1, id);
    query.Bind(2, title);
    query.Bind(3, Get("device"));
    query.Next();
    if (!archive_task.empty()) {
      Statement archive(
          db_, "INSERT INTO archived_sessions(task,session) VALUES (?,?)");
      archive.Bind(1, archive_task);
      archive.Bind(2, id);
      archive.Next();
    }
    Exec("COMMIT");
  } catch (...) {
    Exec("ROLLBACK");
    throw;
  }
  return id;
}
void Store::Queue(const std::string& session, const std::string& kind,
                  const Json& payload, bool terminal) {
  const auto serialized = userver::formats::json::ToString(payload);
  if (serialized.size() > 16384) {
    throw std::runtime_error("local event exceeds server limit");
  }
  Exec("BEGIN IMMEDIATE");
  try {
    Statement size(db_,
                   "SELECT count(*),coalesce(sum(length(CAST(payload AS "
                   "BLOB))),0) FROM events");
    size.Next();
    if (size.Number(0) >= 10000 ||
        size.Number(1) + static_cast<long long>(serialized.size()) >
            64 * 1024 * 1024) {
      throw std::runtime_error(
          "offline queue full; sync before starting more work");
    }
    Statement sequence(db_, "SELECT next_sequence FROM sessions WHERE id=?");
    sequence.Bind(1, session);
    if (!sequence.Next()) {
      throw std::runtime_error("local session missing");
    }
    Statement insert(db_,
                     "INSERT INTO events(session,sequence,id,kind,payload) "
                     "VALUES (?,?,?,?,?)");
    insert.Bind(1, session);
    insert.Bind(2, sequence.Number(0));
    insert.Bind(3, NewId());
    insert.Bind(4, kind);
    insert.Bind(5, serialized);
    insert.Next();
    Statement update(
        db_, "UPDATE sessions SET next_sequence=next_sequence+1 WHERE id=?");
    update.Bind(1, session);
    update.Next();
    if (terminal) {
      Statement update_terminal(db_,
                                "UPDATE sessions SET terminal=1 WHERE id=?");
      update_terminal.Bind(1, session);
      update_terminal.Next();
    }
    Exec("COMMIT");
  } catch (...) {
    Exec("ROLLBACK");
    throw;
  }
}
void Store::Finish(const std::string& session, const std::string& state) {
  Statement query(db_, "UPDATE sessions SET state=? WHERE id=?");
  query.Bind(1, state);
  query.Bind(2, session);
  query.Next();
}
void Store::Created(const std::string& session) {
  Statement query(db_, "UPDATE sessions SET created=1 WHERE id=?");
  query.Bind(1, session);
  query.Next();
}
std::vector<Session> Store::Sessions() {
  Statement query(db_,
                  "SELECT id,title,device,state,created,terminal FROM sessions "
                  "ORDER BY rowid");
  std::vector<Session> rows;
  while (query.Next()) {
    rows.push_back({query.Text(0), query.Text(1), query.Text(2), query.Text(3),
                    query.Number(4) != 0, query.Number(5) != 0});
  }
  return rows;
}
std::vector<Event> Store::Pending(const std::string& session) {
  Statement query(db_,
                  "SELECT id,kind,payload,sequence FROM events WHERE session=? "
                  "ORDER BY sequence LIMIT 50");
  query.Bind(1, session);
  std::vector<Event> rows;
  while (query.Next()) {
    rows.push_back(
        {query.Text(0), query.Text(1), query.Text(2), query.Number(3)});
  }
  return rows;
}
void Store::Ack(const std::string& session, long long sequence) {
  Statement query(db_, "DELETE FROM events WHERE session=? AND sequence=?");
  query.Bind(1, session);
  query.Bind(2, sequence);
  query.Next();
}
long long Store::PendingCount() {
  Statement query(db_,
                  "SELECT (SELECT count(*) FROM events) + "
                  "(SELECT count(*) FROM sessions WHERE state != 'running' AND "
                  "terminal=0)");
  query.Next();
  return query.Number(0);
}
}  // namespace agentd
