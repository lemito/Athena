#include "view.hpp"

#include <notes.hpp>

namespace handlers::bookkeeper::notes::post {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[::bookkeeper::kNotes];
  return athena::openapi::Respond<Response>(::bookkeeper::TryNotes([&] {
    return service.Create(request.Authorization.value_or(""), request.body);
  }));
}
}  // namespace handlers::bookkeeper::notes::post
