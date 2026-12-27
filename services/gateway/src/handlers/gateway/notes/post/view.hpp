#pragma once

#include <handlers/gateway/notes/post/requests.hpp>
#include <handlers/gateway/notes/post/responses.hpp>
#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/server/request/request_context.hpp>

namespace handlers::gateway::notes::post {
struct HandlerTag;
class View final {
 public:
  using Deps =
      userver::chaotic::openapi::server::dependencies::ForHandler<HandlerTag>;
  using RequestContext = userver::server::request::RequestContext;
  static Response Handle(Request&& request, Deps&& deps,
                         RequestContext& context);
};
}  // namespace handlers::gateway::notes::post
