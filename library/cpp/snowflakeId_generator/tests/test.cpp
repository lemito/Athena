#include <cstdint>
#include <iostream>
#include <ostream>
#include "library/cpp/snowflakeId_generator/gen.hpp"

int main() {
  const uint64_t someId = 0ULL;
  SnowflakeIdGenerator<> gen(someId);
  for (int i = 0; i < 5; i++) {
    std::cout << gen.NextIdString() << std::endl;
  }
  return 0;
}