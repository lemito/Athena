#include "view.hpp"

#include <agenthub_proxy.hpp>
#include <auth_checker.hpp>
#include <clients/agenthub/exceptions.hpp>
#include <clients/agenthub/requests.hpp>

namespace handlers::gateway::listevents {
Response View::Handle(Request&& request, Deps&& deps, RequestContext& context) {
  const auto* authorization =
      context.GetDataOptional(::gateway::kAuthorizationHeader);
  if (!authorization || authorization->empty()) {
    return athena::openapi::Respond<Response>(
        {401,
         userver::formats::json::FromString(R"({"code":"unauthorized"})")});
  }
  namespace api = ::clients::agenthub::listevents;
  api::Request upstream;
  upstream.Authorization = *authorization;
  upstream.session = std::move(request.session);
  upstream.after = std::move(request.after);
  return deps[::gateway::kAgentHubProxy].Forward<Response>(
      upstream, api::SerializeRequest, api::Exception::kHandlerInfo);
}
}  // namespace handlers::gateway::listevents
