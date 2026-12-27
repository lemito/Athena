#include <curl/curl.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <userver/formats/json.hpp>
#include <userver/utils/text_light.hpp>
#include "store.hpp"

extern char** environ;
namespace agentd {
namespace {
using Builder = userver::formats::json::ValueBuilder;
using Type = userver::formats::json::Type;
volatile std::sig_atomic_t stopped = 0;
void Signal(int) {
  stopped = 1;
}
std::string Encode(const Json& value) {
  return userver::formats::json::ToString(value);
}
Json Parse(const std::string& text) {
  return userver::formats::json::FromString(text);
}
struct Failure : std::runtime_error {
  Failure(std::string message, bool retry = false)
      : std::runtime_error(std::move(message)), retry(retry) {}
  bool retry;
};
std::string Lower(std::string value) {
  std::transform(
      value.begin(), value.end(), value.begin(),
      [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}
class Redactor {
 public:
  Redactor() {
    for (char** entry = environ; *entry; ++entry) {
      const std::string variable(*entry);
      const auto split = variable.find('=');
      if (split == std::string::npos) {
        continue;
      }
      const auto name = Lower(variable.substr(0, split));
      if (name.find("token") != std::string::npos ||
          name.find("password") != std::string::npos ||
          name.find("secret") != std::string::npos ||
          name.find("api_key") != std::string::npos) {
        Add(variable.substr(split + 1));
      }
    }
  }
  void Add(const std::string& secret) {
    if (secret.size() >= 4) {
      secrets_.insert(secret);
    }
  }
  Json Apply(const Json& value) const {
    if (value.IsObject()) {
      Builder result(Type::kObject);
      for (auto it = value.begin(); it != value.end(); ++it) {
        const auto name = Lower(it.GetName());
        if (name == "reasoning" || name == "analysis" ||
            name == "encrypted_content") {
          continue;
        }
        if (name.find("password") != std::string::npos ||
            name.find("secret") != std::string::npos ||
            name == "authorization" || name == "token" || name == "api_key" ||
            name == "access_token" || name == "refresh_token") {
          result[it.GetName()] = "[redacted]";
        } else {
          result[it.GetName()] = Apply(*it);
        }
      }
      return result.ExtractValue();
    }
    if (value.IsArray()) {
      Builder result(Type::kArray);
      for (const auto& entry : value) {
        result.PushBack(Apply(entry));
      }
      return result.ExtractValue();
    }
    if (value.IsString()) {
      auto text = value.As<std::string>();
      // Longest values first to avoid exposing suffixes of overlapping secrets.
      std::vector<std::string> secrets(secrets_.begin(), secrets_.end());
      std::sort(
          secrets.begin(), secrets.end(),
          [](const auto& a, const auto& b) { return a.size() > b.size(); });
      for (const auto& secret : secrets) {
        std::size_t start = 0;
        while ((start = text.find(secret, start)) != std::string::npos) {
          text.replace(start, secret.size(), "[redacted]");
          start += 10;
        }
      }
      return Builder(text).ExtractValue();
    }
    return value;
  }

 private:
  std::set<std::string> secrets_;
};
struct Response {
  long status{};
  std::string body;
};
size_t Receive(char* data, size_t size, size_t count, void* target) {
  const auto length = size * count;
  auto& body = *static_cast<std::string*>(target);
  if (length > 2 * 1024 * 1024 || body.size() > 2 * 1024 * 1024 - length) {
    return 0;
  }
  body.append(data, length);
  return length;
}
std::string Server(std::string value) {
  while (value.ends_with('/')) {
    value.pop_back();
  }
  CURLU* url = curl_url();
  if (!url) {
    throw Failure("cannot initialize HTTP URL parser");
  }
  auto field = [&](CURLUPart part) {
    char* text = nullptr;
    std::string result;
    if (curl_url_get(url, part, &text, 0) == CURLUE_OK) {
      result = text;
    }
    curl_free(text);
    return result;
  };
  if (curl_url_set(url, CURLUPART_URL, value.c_str(), 0) != CURLUE_OK) {
    curl_url_cleanup(url);
    throw Failure("invalid AgentHub server URL");
  }
  const auto scheme = field(CURLUPART_SCHEME), host = field(CURLUPART_HOST),
             path = field(CURLUPART_PATH);
  const bool valid =
      (scheme == "https" ||
       (scheme == "http" &&
        (host == "localhost" || host == "127.0.0.1" || host == "[::1]"))) &&
      field(CURLUPART_USER).empty() && field(CURLUPART_PASSWORD).empty() &&
      field(CURLUPART_QUERY).empty() && field(CURLUPART_FRAGMENT).empty() &&
      (path.empty() || path == "/");
  curl_url_cleanup(url);
  if (!valid) {
    throw Failure(
        "server must use HTTPS; HTTP is supported only on loopback without URL "
        "credentials");
  }
  return value;
}
class Client {
 public:
  Client(Store& store, std::string ca_file)
      : store_(store), ca_file_(std::move(ca_file)) {}
  Response Raw(const std::string& server, const std::string& method,
               const std::string& path, const std::string& body,
               const std::string& access = {}, const std::string& device = {}) {
    CURL* curl = curl_easy_init();
    if (!curl) {
      throw Failure("cannot initialize HTTP client");
    }
    const auto url = Server(server) + path;
    curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    if (!access.empty()) {
      headers = curl_slist_append(headers,
                                  ("Authorization: Bearer " + access).c_str());
    }
    if (!device.empty()) {
      headers =
          curl_slist_append(headers, ("X-Device-Token: " + device).c_str());
    }
    Response response;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method.c_str());
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 5000L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 2000L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "localhost,127.0.0.1,::1");
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    if (!ca_file_.empty()) {
      curl_easy_setopt(curl, CURLOPT_CAINFO, ca_file_.c_str());
    }
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, Receive);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.body);
    if (method == "POST") {
      curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
      curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE,
                       static_cast<long>(body.size()));
    }
    const auto result = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (result == CURLE_PEER_FAILED_VERIFICATION ||
        result == CURLE_SSL_CACERT_BADFILE) {
      throw Failure(
          "TLS certificate verification failed; check server name and "
          "CA file; local state preserved");
    }
    if (result != CURLE_OK) {
      throw Failure("connection failed; local state preserved", true);
    }
    return response;
  }
  Response Request(const std::string& method, const std::string& path,
                   const Json& body = Builder(Type::kObject).ExtractValue()) {
    if (store_.Get("server").empty() || store_.Get("access").empty()) {
      throw Failure("login required");
    }
    if (!store_.Get("refresh_pending").empty()) {
      throw Failure("refresh outcome uncertain; login again before syncing");
    }
    auto response = Raw(store_.Get("server"), method, path, Encode(body),
                        store_.Get("access"), store_.Get("device_token"));
    if (response.status == 401) {
      store_.Set("refresh_pending", "1");
      Builder refresh;
      refresh["refresh_token"] = store_.Get("refresh");
      const auto replacement =
          Raw(store_.Get("server"), "POST", "/auth/refresh",
              Encode(refresh.ExtractValue()));
      if (replacement.status != 200) {
        throw Failure("login required; refresh was not confirmed");
      }
      store_.Credentials(Parse(replacement.body));
      response = Raw(store_.Get("server"), method, path, Encode(body),
                     store_.Get("access"), store_.Get("device_token"));
    }
    if (response.status == 429 || response.status >= 500) {
      throw Failure("server unavailable; local queue preserved", true);
    }
    if (response.status < 200 || response.status >= 300) {
      throw Failure("server rejected request (HTTP " +
                    std::to_string(response.status) + "); queue preserved");
    }
    return response;
  }

 private:
  Store& store_;
  std::string ca_file_;
};

int Process(const std::vector<std::string>& arguments, const std::string& input,
            const std::function<void(const std::string&)>& line,
            const std::function<void()>& tick = {}) {
  int out[2], in[2];
  if (pipe2(out, O_CLOEXEC)) {
    throw Failure("cannot create Codex output pipe");
  }
  if (pipe2(in, O_CLOEXEC)) {
    close(out[0]);
    close(out[1]);
    throw Failure("cannot create Codex input pipe");
  }
  std::vector<char*> argv;
  for (const auto& value : arguments) {
    argv.push_back(const_cast<char*>(value.c_str()));
  }
  argv.push_back(nullptr);
  const auto parent = getpid();
  const auto child = fork();
  if (child < 0) {
    for (int fd : {out[0], out[1], in[0], in[1]}) {
      close(fd);
    }
    throw Failure("cannot start Codex");
  }
  if (child == 0) {
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (getppid() != parent) {
      _exit(125);
    }
    setpgid(0, 0);
    dup2(in[0], STDIN_FILENO);
    dup2(out[1], STDOUT_FILENO);
    const int null = open("/dev/null", O_WRONLY);
    if (null >= 0) {
      dup2(null, STDERR_FILENO);
    }
    for (int fd : {out[0], out[1], in[0], in[1], null}) {
      if (fd > 2) {
        close(fd);
      }
    }
    execvp(argv[0], argv.data());
    _exit(127);
  }
  setpgid(child, child);
  close(in[0]);
  close(out[1]);
  fcntl(in[1], F_SETFL, O_NONBLOCK);
  bool reaped = false;
  int status = 0;
  auto reap = [&] {
    kill(-child, SIGTERM);
    for (int attempt = 0; attempt < 20; ++attempt) {
      if (waitpid(child, &status, WNOHANG) == child) {
        reaped = true;
        break;
      }
      poll(nullptr, 0, 100);
    }
    if (!reaped) {
      kill(-child, SIGKILL);
      while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
      }
      reaped = true;
    }
  };
  try {
    std::size_t sent = 0;
    while (sent < input.size()) {
      if (stopped) {
        throw Failure("Codex cancelled");
      }
      if (tick) {
        tick();
      }
      pollfd writable{in[1], POLLOUT, 0};
      if (poll(&writable, 1, 100) <= 0) {
        continue;
      }
      const auto count = write(in[1], input.data() + sent, input.size() - sent);
      if (count < 0) {
        if (errno == EINTR || errno == EAGAIN) {
          continue;
        }
        throw Failure("Codex did not accept input");
      }
      sent += static_cast<std::size_t>(count);
    }
    close(in[1]);
    in[1] = -1;
    std::string pending;
    std::array<char, 8192> buffer{};
    while (true) {
      if (stopped) {
        throw Failure("Codex cancelled");
      }
      if (tick) {
        tick();
      }
      pollfd descriptor{out[0], POLLIN, 0};
      if (poll(&descriptor, 1, 100) < 0) {
        if (errno == EINTR) {
          continue;
        }
        throw Failure("Codex output polling failed");
      }
      if (!(descriptor.revents & (POLLIN | POLLHUP))) {
        if (waitpid(child, &status, WNOHANG) == child) {
          reaped = true;
          break;
        }
        continue;
      }
      const auto count = read(out[0], buffer.data(), buffer.size());
      if (count == 0) {
        break;
      }
      if (count < 0) {
        if (errno == EINTR) {
          continue;
        }
        throw Failure("Codex output read failed");
      }
      pending.append(buffer.data(), static_cast<std::size_t>(count));
      if (pending.size() > 1024 * 1024) {
        throw Failure("Codex event exceeds 1 MiB capture limit");
      }
      std::size_t end;
      while ((end = pending.find('\n')) != std::string::npos) {
        if (end) {
          line(pending.substr(0, end));
        }
        pending.erase(0, end + 1);
      }
    }
    if (!pending.empty()) {
      line(pending);
    }
    close(out[0]);
    out[0] = -1;
    while (!reaped) {
      const auto result = waitpid(child, &status, WNOHANG);
      if (result == child) {
        reaped = true;
        break;
      }
      if (result < 0 && errno != EINTR) {
        throw Failure("cannot reap Codex");
      }
      if (stopped) {
        throw Failure("Codex cancelled");
      }
      if (tick) {
        tick();
      }
      poll(nullptr, 0, 100);
    }
    reaped = true;
  } catch (...) {
    if (in[1] >= 0) {
      close(in[1]);
    }
    if (out[0] >= 0) {
      close(out[0]);
    }
    if (!reaped) {
      reap();
    }
    throw;
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
std::string Probe(const std::string& codex) {
  std::string version;
  const auto result =
      Process({codex, "--version"}, "", [&](const std::string& line) {
        if (version.size() < 1024) {
          version += line;
        }
      });
  if (result || version != "codex-cli 0.180.0") {
    throw Failure(
        "unsupported Codex version; this adapter requires codex-cli 0.180.0");
  }
  return version;
}
void Queue(Store& store, Redactor& redactor, const std::string& session,
           const std::string& kind, const Json& payload) {
  for (const auto* key : {"access", "refresh", "device_token"}) {
    redactor.Add(store.Get(key));
  }
  const auto clean = redactor.Apply(payload);
  const auto encoded = Encode(clean);
  if (encoded.size() <= 16384) {
    store.Queue(session, kind, clean);
    return;
  }
  const auto group = NewId();
  std::vector<std::string> parts;
  for (std::size_t start = 0; start < encoded.size();) {
    auto end = std::min(start + 4000, encoded.size());
    while (end < encoded.size() &&
           (static_cast<unsigned char>(encoded[end]) & 0xc0) == 0x80) {
      --end;
    }
    parts.push_back(encoded.substr(start, end - start));
    start = end;
  }
  for (std::size_t index = 0; index < parts.size(); ++index) {
    Builder part;
    part["group_id"] = group;
    part["part"] = index + 1;
    part["parts"] = parts.size();
    part["json_fragment"] = parts[index];
    store.Queue(session, kind, part.ExtractValue());
  }
}
void Drain(Store& store, Client& client, const Session& session) {
  while (!stopped) {
    const auto events = store.Pending(session.id);
    if (events.empty()) {
      return;
    }
    for (const auto& event : events) {
      if (stopped) {
        return;
      }
      Builder body;
      body["id"] = event.id;
      body["sequence"] = event.sequence;
      body["kind"] = event.kind;
      body["payload"] = Parse(event.payload);
      const auto result =
          client.Request("POST", "/api/v1/sessions/" + session.id + "/events",
                         body.ExtractValue());
      const auto receipt = Parse(result.body);
      if (receipt["id"].As<std::string>() != event.id ||
          receipt["sequence"].As<long long>() != event.sequence) {
        throw Failure("invalid event acknowledgement; queue preserved");
      }
      store.Ack(session.id, event.sequence);
    }
  }
}
void Sync(Store& store, Client& client) {
  for (const auto& session : store.Sessions()) {
    if (stopped) {
      return;
    }
    if (!session.created) {
      Builder body;
      body["id"] = session.id;
      body["title"] = session.title;
      body["device_id"] = session.device;
      body["provider"] = "codex";
      const auto result =
          client.Request("POST", "/api/v1/sessions", body.ExtractValue());
      if (Parse(result.body)["id"].As<std::string>() != session.id) {
        throw Failure("invalid session acknowledgement");
      }
      store.Created(session.id);
    }
    Drain(store, client, session);
  }
  // Deliver saved events from every session before allocating terminals.
  // Later offline sessions may own all available queue capacity.
  for (const auto& session : store.Sessions()) {
    if (session.state != "running" && !session.terminal && !stopped) {
      Builder terminal;
      terminal["state"] = session.state;
      store.Queue(session.id, "status", terminal.ExtractValue(), true);
      Drain(store, client, session);
    }
  }
}
Json Capabilities(const std::string& version) {
  Builder result;
  result["provider"] = "codex";
  result["client_version"] = version;
  result["transport"] = "exec-jsonl";
  result["start"] = true;
  result["resume"] = false;
  result["interactive_input"] = false;
  result["cancel"] = true;
  result["sandbox"] = "read-only";
  return result.ExtractValue();
}
}  // namespace

int Main(int argc, char** argv) {
  if (argc < 2 || std::string(argv[1]) == "--help") {
    std::cout << "athena-agentd <login|register|probe|run|sync|watch|status> "
                 "[--state DIR]\n"
                 "login --server URL --email EMAIL [--ca-file PEM] "
                 "(password from stdin)\n"
                 "register --name NAME [--codex PATH]\n"
                 "run --project DIR --prompt-file FILE --title TITLE "
                 "[--offline] [--codex PATH]\n"
                 "watch retries pending uploads until SIGINT or SIGTERM\n";
    return 0;
  }
  const std::string command(argv[1]);
  std::map<std::string, std::string> options;
  for (int index = 2; index < argc; ++index) {
    const std::string key(argv[index]);
    if (key == "--offline") {
      options[key] = "true";
    } else if ((key == "--state" || key == "--server" || key == "--email" ||
                key == "--name" || key == "--codex" || key == "--project" ||
                key == "--prompt-file" || key == "--title" ||
                key == "--ca-file" || key == "--archive-task") &&
               index + 1 < argc) {
      options[key] = argv[++index];
    } else {
      throw Failure("unknown or incomplete argument");
    }
  }
  auto required = [&](const std::string& key) {
    if (options[key].empty()) {
      throw Failure("missing " + key);
    }
    return options[key];
  };
  const auto codex = options.contains("--codex") ? options["--codex"] : "codex";
  if (options.contains("--archive-task") && command != "run") {
    throw Failure("--archive-task is supported only with run");
  }
  if (options.contains("--ca-file") && command != "login") {
    throw Failure("--ca-file is supported only with login");
  }
  if (command == "probe") {
    std::cout << Encode(Capabilities(Probe(codex))) << '\n';
    return 0;
  }
  std::string directory = options["--state"];
  if (directory.empty()) {
    const char* state = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    if (state && !*state) {
      state = nullptr;
    }
    if (home && !*home) {
      home = nullptr;
    }
    if (!state && !home) {
      throw Failure("provide --state when HOME is unset");
    }
    directory = std::string(state ? state : home) +
                (state ? "/athena/agentd" : "/.local/state/athena/agentd");
  }
  directory = std::filesystem::absolute(directory).lexically_normal().string();
  Store store(directory);
  auto ca_file = store.Get("ca_file");
  if (options.contains("--ca-file")) {
    if (!Server(required("--server")).starts_with("https://")) {
      throw Failure("--ca-file requires an HTTPS server");
    }
    ca_file = std::filesystem::canonical(required("--ca-file")).string();
    if (!std::filesystem::is_regular_file(ca_file)) {
      throw Failure("CA file must be a regular PEM file");
    }
  }
  Client client(store, ca_file);
  Redactor redactor;
  if (command == "login") {
    const auto server = Server(required("--server"));
    if (!store.Get("server").empty() && store.Get("server") != server) {
      throw Failure("use a separate state directory for another server");
    }
    if (isatty(STDIN_FILENO)) {
      throw Failure("provide the password through stdin");
    }
    std::string password;
    std::getline(std::cin, password);
    if (password.empty() || password.size() > 4096) {
      throw Failure("invalid password input");
    }
    Builder body;
    body["email"] = required("--email");
    body["password"] = password;
    const auto reply =
        client.Raw(server, "POST", "/auth/login", Encode(body.ExtractValue()));
    if (reply.status != 200) {
      throw Failure("login failed");
    }
    store.Credentials(Parse(reply.body), server, ca_file);
    std::cout << "Login saved in private local state\n";
    return 0;
  }
  if (command == "status") {
    Builder result;
    result["pending_events"] = store.PendingCount();
    result["device_id"] = store.Get("device");
    Builder sessions(Type::kArray);
    for (const auto& session : store.Sessions()) {
      Builder row;
      row["id"] = session.id;
      row["state"] = session.state;
      sessions.PushBack(row.ExtractValue());
    }
    result["sessions"] = sessions.ExtractValue();
    std::cout << Encode(result.ExtractValue()) << '\n';
    return 0;
  }
  if (command == "register") {
    const auto version = Probe(codex), name = required("--name");
    if (name.size() > 200 || !userver::utils::text::IsUtf8(name)) {
      throw Failure("device name exceeds UTF-8 byte limit");
    }
    if (!store.Get("device_token").empty()) {
      throw Failure("device already registered in this local state");
    }
    for (int attempt = 0; attempt < 2; ++attempt) {
      // Persist the recovery phase before DELETE: both a lost response and
      // a crash after revocation must resume with DELETE, never POST.
      auto revoking = store.Get("revoking_device");
      if (!revoking.empty()) {
        client.Request("DELETE", "/api/v1/devices/" + revoking);
        store.Set("pending_device", "");
        store.Set("revoking_device", "");
      }
      auto id = store.Get("pending_device");
      if (id.empty()) {
        id = NewId();
        store.Set("pending_device", id);
      }
      Builder body;
      body["id"] = id;
      body["name"] = name;
      body["platform"] = "linux";
      body["agent_version"] = version;
      const auto reply =
          client.Request("POST", "/api/v1/devices", body.ExtractValue());
      const auto response = Parse(reply.body);
      if (reply.status == 201 && response.HasMember("device_token")) {
        if (response["id"].As<std::string>() != id) {
          throw Failure("invalid device acknowledgement");
        }
        store.Device(id, response["device_token"].As<std::string>());
        std::cout << "Device registered " << id << '\n';
        return 0;
      }
      // A previous response was lost. Revoke that credential before issuing
      // another.
      store.Set("revoking_device", id);
      client.Request("DELETE", "/api/v1/devices/" + id);
      store.Set("pending_device", "");
      store.Set("revoking_device", "");
    }
    throw Failure("device registration was not confirmed");
  }
  if (store.Get("device").empty() || store.Get("device_token").empty()) {
    throw Failure("register a device first");
  }
  if (command == "sync") {
    Sync(store, client);
    std::cout << "Pending events " << store.PendingCount() << '\n';
    return stopped ? 130 : 0;
  }
  if (command == "watch") {
    int delay = 1;
    while (!stopped) {
      try {
        Sync(store, client);
        delay = 1;
      } catch (const Failure& failure) {
        if (!failure.retry) {
          throw;
        }
        delay = std::min(delay * 2, 30);
      }
      for (int second = 0; second < delay && !stopped; ++second) {
        poll(nullptr, 0, 1000);
      }
    }
    return 0;
  }
  if (command != "run") {
    throw Failure("unknown command");
  }
  const auto version = Probe(codex);
  const auto project =
      std::filesystem::canonical(required("--project")).string();
  if (!std::filesystem::is_directory(project)) {
    throw Failure("project must be a directory");
  }
  std::ifstream file(required("--prompt-file"), std::ios::binary);
  if (!file) {
    throw Failure("cannot read prompt file");
  }
  std::string prompt(65537, '\0');
  file.read(prompt.data(), static_cast<std::streamsize>(prompt.size()));
  prompt.resize(static_cast<std::size_t>(file.gcount()));
  if (prompt.empty() || prompt.size() > 65536 ||
      !userver::utils::text::IsUtf8(prompt)) {
    throw Failure("prompt must be valid UTF-8, at most 64 KiB");
  }
  auto title = required("--title");
  if (title.size() > 200 || !userver::utils::text::IsUtf8(title)) {
    throw Failure("title exceeds UTF-8 byte limit");
  }
  title = redactor.Apply(Builder(title).ExtractValue()).As<std::string>();
  if (title.empty() || title.size() > 200) {
    throw Failure("redacted title exceeds UTF-8 byte limit");
  }
  const auto archive_task = options["--archive-task"];
  if (!archive_task.empty() && (archive_task.size() != 32 ||
                                archive_task.find_first_not_of(
                                    "0123456789abcdef") != std::string::npos)) {
    throw Failure("invalid archive task ID");
  }
  const auto session = store.Create(title, archive_task);
  std::cout << "Session " << session << std::endl;
  const bool online = !options.contains("--offline");
  using Clock = std::chrono::steady_clock;
  Clock::time_point next_retry{};
  int retry_delay = 1;
  auto flush = [&] {
    if (!online || Clock::now() < next_retry) {
      return;
    }
    try {
      Sync(store, client);
      next_retry = {};
      retry_delay = 1;
    } catch (const Failure& failure) {
      if (!failure.retry) {
        throw;
      }
      next_retry = Clock::now() + std::chrono::seconds(retry_delay);
      retry_delay = std::min(retry_delay * 2, 30);
    }
  };
  bool failed_turn = false, completed_turn = false, finished = false;
  try {
    Queue(store, redactor, session, "status", Capabilities(version));
    Builder input;
    input["role"] = "user";
    input["text"] = prompt;
    Queue(store, redactor, session, "message", input.ExtractValue());
    flush();
    const auto code = Process(
        {codex, "exec", "--json", "--color", "never", "--sandbox", "read-only",
         "--no-subagents", "--cd", project, "-"},
        prompt,
        [&](const std::string& line) {
          Json event;
          try {
            event = Parse(line);
          } catch (const std::exception&) {
            throw Failure("Codex produced invalid JSONL");
          }
          if (!event.IsObject() || !event["type"].IsString()) {
            throw Failure("Codex produced an unsupported event");
          }
          const auto type = event["type"].As<std::string>();
          const auto item = event.HasMember("item")
                                ? event["item"]
                                : Builder(Type::kObject).ExtractValue();
          const auto item_type =
              item.HasMember("type") ? item["type"].As<std::string>() : "";
          if (type.find("reasoning") != std::string::npos ||
              item_type.find("reasoning") != std::string::npos) {
            return;
          }
          std::string kind = "status";
          if (type == "turn.completed") {
            kind = "usage";
            completed_turn = true;
          } else if (type == "turn.failed" || type == "error") {
            kind = "error";
            failed_turn = failed_turn || type == "turn.failed";
          } else if (item_type == "agent_message") {
            kind = "message";
          } else if (type == "item.started") {
            kind = "tool_call";
          } else if (type == "item.completed") {
            kind = "tool_result";
          }
          Builder payload;
          payload["provider"] = "codex";
          payload["event"] = event;
          Queue(store, redactor, session, kind, payload.ExtractValue());
          flush();
        },
        [&] {
          if (next_retry != Clock::time_point{}) {
            flush();
          }
        });
    const bool success = code == 0 && completed_turn && !failed_turn;
    store.Finish(session, success ? "completed" : "failed");
    finished = true;
    flush();
    std::cout << "Captured session; pending events " << store.PendingCount()
              << '\n';
    return success ? 0 : 1;
  } catch (...) {
    if (!finished) {
      store.Finish(session, stopped ? "cancelled" : "failed");
    }
    throw;
  }
}
}  // namespace agentd
int main(int argc, char** argv) {
  std::signal(SIGINT, agentd::Signal);
  std::signal(SIGTERM, agentd::Signal);
  std::signal(SIGPIPE, SIG_IGN);
  if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
    return 1;
  }
  int result = 1;
  try {
    result = agentd::Main(argc, argv);
  } catch (const userver::formats::json::Exception&) {
    std::cerr << "Invalid protocol response; local state preserved\n";
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = agentd::stopped ? 130 : 1;
  }
  curl_global_cleanup();
  return result;
}
