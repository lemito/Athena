#include "view.hpp"

#include <hub.hpp>

namespace handlers::agenthub::listevents {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[::agenthub::kHub];
  return athena::openapi::Respond<Response>(::agenthub::TryHub([&] {
    return service.ListEvents(request.Authorization.value_or(""),
                              request.session, request.after.value_or(0));
  }));
}
}  // namespace handlers::agenthub::listevents
