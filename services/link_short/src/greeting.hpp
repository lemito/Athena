#pragma once

#include <string>
#include <string_view>

namespace link_short {

    enum class UserType { kFirstTime,
                          kKnown };

    std::string SayHelloTo(std::string_view name, UserType type);

} // namespace link_short
