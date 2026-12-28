#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace agenthub::jobs {

enum class State {
  kQueued,
  kRunning,
  kReview,
  kCompleted,
  kFailed,
  kCancelled
};
enum class Status { kChanged, kUnchanged, kMissing, kConflict, kInvalid };

struct Job {
  std::string input;
  bool external_action;
  State state{State::kQueued};
  std::int64_t attempt{0};
  std::string device{};
  std::int64_t lease_until_us{0};
  std::string result{};
};

struct Submit {
  std::string input;
  bool external_action{true};
};
struct Inspect {};
struct Cancel {};
// An owner may record a verified outcome, never automatically retry an effect.
struct Resolve {
  std::int64_t attempt;
  State outcome;
  std::string result;
};
using OwnerCommand = std::variant<Submit, Inspect, Cancel, Resolve>;

struct Claim {};
struct Renew {
  std::int64_t attempt;
};
struct Finish {
  std::int64_t attempt;
  State outcome;
  std::string result;
};
using DeviceCommand = std::variant<Claim, Renew, Finish>;

inline constexpr std::int64_t kLeaseUs = 30'000'000;
inline constexpr std::size_t kMaxBytes = 65536;

std::string_view StateName(State state);
State ParseState(std::string_view name);

// Run inside a serializable read-modify-write transaction. Only kChanged
// writes a row. The clock and the authenticated device come from the service.
Status Apply(std::optional<Job>& job, const OwnerCommand& command,
             std::int64_t now_us);
Status Apply(std::optional<Job>& job, const DeviceCommand& command,
             const std::string& device, std::int64_t now_us);
}  // namespace agenthub::jobs
