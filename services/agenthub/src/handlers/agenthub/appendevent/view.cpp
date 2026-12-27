#include "view.hpp"

#include <hub.hpp>

namespace handlers::agenthub::appendevent {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[::agenthub::kHub];
  return athena::openapi::Respond<Response>(::agenthub::TryHub([&] {
    return service.AppendEvent(
        request.Authorization.value_or(""), request.session,
        request.X_Device_Token.value_or(""), request.body);
  }));
}
}  // namespace handlers::agenthub::appendevent
