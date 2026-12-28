#include "jobs.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>

namespace agenthub::jobs {
namespace {
constexpr std::array<std::string_view, 6> kNames{
    "queued", "running", "needs_review", "completed", "failed", "cancelled"};

bool Expired(const Job& job, std::int64_t now) {
  return job.state == State::kRunning && now >= job.lease_until_us;
}

Status SetState(Job& job, State state) {
  job.state = state;
  job.lease_until_us = 0;
  return Status::kChanged;
}

bool Final(State state) {
  return state == State::kCompleted || state == State::kFailed;
}
}  // namespace

std::string_view StateName(State state) {
  return kNames.at(static_cast<std::size_t>(state));
}

State ParseState(std::string_view name) {
  const auto it = std::find(kNames.begin(), kNames.end(), name);
  if (it == kNames.end()) {
    throw std::runtime_error("Unknown stored job state");
  }
  return static_cast<State>(it - kNames.begin());
}

Status Apply(std::optional<Job>& job, const OwnerCommand& command,
             std::int64_t now) {
  if (const auto* submit = std::get_if<Submit>(&command)) {
    if (submit->input.empty() || submit->input.size() > kMaxBytes) {
      return Status::kInvalid;
    }
    if (!job) {
      job = Job{submit->input, submit->external_action};
      return Status::kChanged;
    }
    if (job->input != submit->input ||
        job->external_action != submit->external_action) {
      return Status::kConflict;
    }
  }
  if (!job) {
    return Status::kMissing;
  }
  if (std::holds_alternative<Cancel>(command)) {
    if (Final(job->state)) {
      return Status::kConflict;
    }
    if (job->state == State::kCancelled || job->state == State::kReview) {
      return Status::kUnchanged;
    }
    return SetState(*job, job->external_action && job->state == State::kRunning
                              ? State::kReview
                              : State::kCancelled);
  }
  if (const auto* resolve = std::get_if<Resolve>(&command)) {
    if ((!Final(resolve->outcome) && resolve->outcome != State::kCancelled) ||
        resolve->result.size() > kMaxBytes) {
      return Status::kInvalid;
    }
    if (!job->external_action || job->attempt != resolve->attempt ||
        job->attempt == 0) {
      return Status::kConflict;
    }
    if (job->state != State::kReview && !Expired(*job, now)) {
      return job->state == resolve->outcome && job->result == resolve->result
                 ? Status::kUnchanged
                 : Status::kConflict;
    }
    job->result = resolve->result;
    return SetState(*job, resolve->outcome);
  }
  if (Expired(*job, now)) {
    return SetState(*job,
                    job->external_action ? State::kReview : State::kQueued);
  }
  return Status::kUnchanged;
}

Status Apply(std::optional<Job>& job, const DeviceCommand& command,
             const std::string& device, std::int64_t now) {
  if (!job) {
    return Status::kMissing;
  }
  if (device.empty() || now < 0 ||
      now > std::numeric_limits<std::int64_t>::max() - kLeaseUs) {
    return Status::kInvalid;
  }
  if (std::holds_alternative<Claim>(command)) {
    if (job->state != State::kQueued &&
        !(Expired(*job, now) && !job->external_action)) {
      return Status::kConflict;
    }
    if (job->attempt == std::numeric_limits<std::int64_t>::max()) {
      return Status::kConflict;
    }
    ++job->attempt;
    job->device = device;
    job->state = State::kRunning;
    job->lease_until_us = now + kLeaseUs;
    return Status::kChanged;
  }
  if (device != job->device || Expired(*job, now)) {
    return Status::kConflict;
  }
  if (const auto* renew = std::get_if<Renew>(&command)) {
    if (job->state != State::kRunning || job->attempt != renew->attempt) {
      return Status::kConflict;
    }
    job->lease_until_us = std::max(job->lease_until_us, now + kLeaseUs);
    return Status::kChanged;
  }
  const auto& finish = std::get<Finish>(command);
  if ((!Final(finish.outcome) &&
       !(job->external_action && finish.outcome == State::kReview)) ||
      finish.result.size() > kMaxBytes) {
    return Status::kInvalid;
  }
  if (job->attempt != finish.attempt) {
    return Status::kConflict;
  }
  if (job->state != State::kRunning) {
    return job->state == finish.outcome && job->result == finish.result
               ? Status::kUnchanged
               : Status::kConflict;
  }
  job->result = finish.result;
  return SetState(*job, finish.outcome);
}
}  // namespace agenthub::jobs
