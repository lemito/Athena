#include "view.hpp"

#include <hub.hpp>

namespace handlers::agenthub::listsessions {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[::agenthub::kHub];
  return athena::openapi::Respond<Response>(::agenthub::TryHub([&] {
    return service.List(request.Authorization.value_or(""), false,
                        request.after.value_or(""));
  }));
}
}  // namespace handlers::agenthub::listsessions
