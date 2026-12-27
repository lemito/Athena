#pragma once

#include <handlers/bookkeeper/notes_search/post/requests.hpp>
#include <handlers/bookkeeper/notes_search/post/responses.hpp>
#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/server/request/request_context.hpp>

namespace handlers::bookkeeper::notes_search::post {
struct HandlerTag;
class View final {
 public:
  using Deps =
      userver::chaotic::openapi::server::dependencies::ForHandler<HandlerTag>;
  using RequestContext = userver::server::request::RequestContext;
  static Response Handle(Request&& request, Deps&& deps,
                         RequestContext& context);
};
}  // namespace handlers::bookkeeper::notes_search::post
