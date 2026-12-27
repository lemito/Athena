#include "view.hpp"

#include <notes.hpp>

namespace handlers::bookkeeper::notes_id::patch {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[::bookkeeper::kNotes];
  return athena::openapi::Respond<Response>(::bookkeeper::TryNotes([&] {
    return service.Update(request.Authorization.value_or(""), request.id,
                          request.body);
  }));
}
}  // namespace handlers::bookkeeper::notes_id::patch
