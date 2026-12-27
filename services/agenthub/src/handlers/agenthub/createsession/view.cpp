#include "view.hpp"

#include <hub.hpp>

namespace handlers::agenthub::createsession {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[::agenthub::kHub];
  return athena::openapi::Respond<Response>(::agenthub::TryHub([&] {
    return service.CreateSession(request.Authorization.value_or(""),
                                 request.X_Device_Token.value_or(""),
                                 request.body);
  }));
}
}  // namespace handlers::agenthub::createsession
