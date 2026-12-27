#include "view.hpp"

#include <hub.hpp>

namespace handlers::agenthub::revokedevice {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[::agenthub::kHub];
  return athena::openapi::Respond<Response>(::agenthub::TryHub([&] {
    return service.RevokeDevice(request.Authorization.value_or(""),
                                request.device);
  }));
}
}  // namespace handlers::agenthub::revokedevice
