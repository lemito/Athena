/**
 * @file gen.hpp
 * @author lemito
 * @brief Small library for generate unique id
 * @version 0.1
 * @date 2026-07-09
 * 
 * @copyright Copyright (c) 2026
 * 
 */

#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

class NotMutex {
 public:
  void lock() {}
  void unlock() {}
};

template <uint64_t XEPOCH = 1767225600000ULL, typename Locker = NotMutex>
class SnowflakeIdGenerator {
  using lock_t = Locker;

  static constexpr uint64_t EPOCH_ = XEPOCH;

  static constexpr uint64_t NODE_ID_BITS = 10ULL;
  static constexpr uint64_t MAX_NODE_ID = (1ULL << NODE_ID_BITS) - 1;

  static constexpr uint64_t SEQUENCE_BITS = 12ULL;
  static constexpr uint64_t NODE_ID_SHIFT = SEQUENCE_BITS;
  static constexpr uint64_t TIMESTAMP_LEFT_SHIFT = SEQUENCE_BITS + NODE_ID_BITS;
  static constexpr uint64_t SEQUENCE_MASK = (1ULL << SEQUENCE_BITS) - 1;

  using time_point = std::chrono::time_point<std::chrono::steady_clock>;

  time_point start_time_point_ = std::chrono::steady_clock::now();
  uint64_t start_millsecond_ =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count();

  uint64_t last_timestamp_ = static_cast<uint64_t>(-1);
  uint64_t node_id_ = 0;
  uint64_t sequence_ = 0;
  mutable lock_t mtx_;

  uint64_t GetMilliseconds() const noexcept {
    auto diff = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start_time_point_);
    return start_millsecond_ + diff.count();
  }

  uint64_t WaitUntilMilliseconds(uint64_t last) const noexcept {
    auto ts = GetMilliseconds();
    while (ts <= last) {
      std::this_thread::yield();
      ts = GetMilliseconds();
    }
    return ts;
  }

 public:
  explicit SnowflakeIdGenerator(uint64_t node_id) : node_id_(node_id) {
    if (node_id_ > MAX_NODE_ID) {
      throw std::runtime_error("node id can't be greater than " +
                               std::to_string(MAX_NODE_ID));
    }
  }

  SnowflakeIdGenerator(const SnowflakeIdGenerator&) = delete;
  SnowflakeIdGenerator& operator=(const SnowflakeIdGenerator&) = delete;

  uint64_t NextId() {
    std::lock_guard<lock_t> lock(mtx_);

    auto ts = GetMilliseconds();
    if (ts == last_timestamp_) {
      sequence_ = (sequence_ + 1) & SEQUENCE_MASK;
      if (sequence_ == 0) {
        ts = WaitUntilMilliseconds(last_timestamp_);
      }
    } else {
      sequence_ = 0;
    }

    last_timestamp_ = ts;

    return ((ts - XEPOCH) << TIMESTAMP_LEFT_SHIFT) |
           (node_id_ << NODE_ID_SHIFT) | sequence_;
  }

  uint64_t NodeId() const noexcept { return node_id_; }

  std::string NextIdString() {
    auto id = NextId();
    std::array<char, 17> buf_{0};
    std::snprintf(buf_.data(), sizeof(buf_), "%016lx", id);
    return std::string(buf_.data(), 16);
  }
};