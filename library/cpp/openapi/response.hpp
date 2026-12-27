#pragma once

#include <stdexcept>
#include <variant>

#include <userver/formats/json/value.hpp>

namespace athena::openapi {

// Bridges a domain/storage result or an upstream reply to the response types
// generated for an operation. Parsing and serialization use Chaotic codecs.
struct Result {
  int status{200};
  userver::formats::json::Value body;
};

namespace impl {
template <typename Response>
Response Parse(const Result& result) {
  Response response;
  if constexpr (requires { response.body; }) {
    response.body = result.body.As<decltype(response.body)>();
  }
  if constexpr (requires { response.Cache_Control; }) {
    response.Cache_Control = "no-store";
  }
  return response;
}

template <typename Response, std::size_t Index = 0>
Response Select(const Result& result) {
  if constexpr (Index < std::variant_size_v<Response>) {
    using Alternative = std::variant_alternative_t<Index, Response>;
    if (static_cast<int>(Alternative::kStatus) == result.status) {
      return Parse<Alternative>(result);
    }
    return Select<Response, Index + 1>(result);
  } else {
    throw std::runtime_error("Undeclared OpenAPI response status");
  }
}
}  // namespace impl

template <typename Response>
Response Respond(const Result& result) {
  return impl::Select<Response>(result);
}

}  // namespace athena::openapi
