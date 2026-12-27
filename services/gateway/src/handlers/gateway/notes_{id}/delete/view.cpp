#include "view.hpp"

#include <auth_checker.hpp>
#include <clients/bookkeeper/exceptions.hpp>
#include <clients/bookkeeper/requests.hpp>
#include <notes_proxy.hpp>

namespace handlers::gateway::notes_id::delete_ {
Response View::Handle(Request&& request, Deps&& deps, RequestContext& context) {
  const auto* authorization =
      context.GetDataOptional(::gateway::kAuthorizationHeader);
  if (!authorization || authorization->empty()) {
    return athena::openapi::Respond<Response>(
        {401,
         userver::formats::json::FromString(R"({"error":"unauthorized"})")});
  }
  namespace api = ::clients::bookkeeper::notes_id::delete_;
  api::Request upstream;
  upstream.Authorization = *authorization;
  upstream.id = std::move(request.id);
  upstream.version = std::move(request.version);
  return deps[::gateway::kNotesProxy].Forward<Response>(
      upstream, api::SerializeRequest, api::Exception::kHandlerInfo);
}
}  // namespace handlers::gateway::notes_id::delete_
