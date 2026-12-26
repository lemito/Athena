#pragma once

#include <handlers/gateway/links_{short_code}_analytics/get/requests.hpp>
#include <handlers/gateway/links_{short_code}_analytics/get/responses.hpp>
#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/server/request/request_context.hpp>

namespace handlers::gateway::links_short_code_analytics::get {
struct HandlerTag;
class View final {
 public:
  using Deps = userver::chaotic::openapi::server::dependencies::ForHandler<HandlerTag>;
  static Response Handle(Request&& request, Deps&& deps,
                         userver::server::request::RequestContext& context);
};
}  // namespace handlers::gateway::links_short_code_analytics::get
