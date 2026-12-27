#include "view.hpp"

#include <auth_checker.hpp>
#include <clients/bookkeeper/exceptions.hpp>
#include <clients/bookkeeper/requests.hpp>
#include <notes_proxy.hpp>

namespace handlers::gateway::notes::get {
Response View::Handle(Request&& request, Deps&& deps, RequestContext& context) {
  const auto* authorization =
      context.GetDataOptional(::gateway::kAuthorizationHeader);
  if (!authorization || authorization->empty()) {
    return athena::openapi::Respond<Response>(
        {401,
         userver::formats::json::FromString(R"({"error":"unauthorized"})")});
  }
  namespace api = ::clients::bookkeeper::notes::get;
  api::Request upstream;
  upstream.Authorization = *authorization;
  upstream.tag = std::move(request.tag);
  upstream.limit = std::move(request.limit);
  upstream.cursor = std::move(request.cursor);
  return deps[::gateway::kNotesProxy].Forward<Response>(
      upstream, api::SerializeRequest, api::Exception::kHandlerInfo);
}
}  // namespace handlers::gateway::notes::get
