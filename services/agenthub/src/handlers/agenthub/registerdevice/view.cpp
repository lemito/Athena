#include "view.hpp"

#include <hub.hpp>

namespace handlers::agenthub::registerdevice {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[::agenthub::kHub];
  return athena::openapi::Respond<Response>(::agenthub::TryHub([&] {
    return service.RegisterDevice(request.Authorization.value_or(""),
                                  request.body);
  }));
}
}  // namespace handlers::agenthub::registerdevice
