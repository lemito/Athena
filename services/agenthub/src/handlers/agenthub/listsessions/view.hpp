#pragma once

#include <handlers/agenthub/listsessions/requests.hpp>
#include <handlers/agenthub/listsessions/responses.hpp>
#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/server/request/request_context.hpp>

namespace handlers::agenthub::listsessions {
struct HandlerTag;
class View final {
 public:
  using Deps =
      userver::chaotic::openapi::server::dependencies::ForHandler<HandlerTag>;
  using RequestContext = userver::server::request::RequestContext;
  static Response Handle(Request&& request, Deps&& deps,
                         RequestContext& context);
};
}  // namespace handlers::agenthub::listsessions
