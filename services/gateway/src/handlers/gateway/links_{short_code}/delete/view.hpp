#pragma once

#include <handlers/gateway/links_{short_code}/delete/requests.hpp>
#include <handlers/gateway/links_{short_code}/delete/responses.hpp>
#include <string>
#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/server/http/http_request.hpp>
#include <userver/server/request/request_context.hpp>

namespace handlers::gateway::links_short_code::delete_ {

struct HandlerTag;

class View final {
 public:
  using Deps = USERVER_NAMESPACE::chaotic::openapi::server::dependencies::ForHandler<HandlerTag>;

  static Response Handle(Request&& request, Deps&& deps,
                         userver::server::request::RequestContext& context);

  /* Uncomment, if you want to define a custom logging for request/response body.
   * E.g. you want to log several fields, but omit the others (secrets, etc.).
   *

  static std::string GetResponseForLogging(
      const Response& response,
      const std::string& serialized_response,
      USERVER_NAMESPACE::server::request::RequestContext& context);
  */
};

}  // namespace handlers::gateway::links_short_code::delete_
