#include "view.hpp"

#include <agenthub_proxy.hpp>
#include <auth_checker.hpp>
#include <clients/agenthub/exceptions.hpp>
#include <clients/agenthub/requests.hpp>

namespace handlers::gateway::registerdevice {
Response View::Handle(Request&& request, Deps&& deps, RequestContext& context) {
  const auto* authorization =
      context.GetDataOptional(::gateway::kAuthorizationHeader);
  if (!authorization || authorization->empty()) {
    return athena::openapi::Respond<Response>(
        {401,
         userver::formats::json::FromString(R"({"code":"unauthorized"})")});
  }
  namespace api = ::clients::agenthub::registerdevice;
  api::Request upstream;
  upstream.Authorization = *authorization;
  upstream.body = userver::formats::json::ValueBuilder(request.body)
                      .ExtractValue()
                      .As<decltype(upstream.body)>();
  return deps[::gateway::kAgentHubProxy].Forward<Response>(
      upstream, api::SerializeRequest, api::Exception::kHandlerInfo);
}
}  // namespace handlers::gateway::registerdevice
