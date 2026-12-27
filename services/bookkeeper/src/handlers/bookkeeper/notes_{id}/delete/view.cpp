#include "view.hpp"

#include <notes.hpp>

namespace handlers::bookkeeper::notes_id::delete_ {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[::bookkeeper::kNotes];
  return athena::openapi::Respond<Response>(::bookkeeper::TryNotes([&] {
    return service.Delete(request.Authorization.value_or(""), request.id,
                          request.version);
  }));
}
}  // namespace handlers::bookkeeper::notes_id::delete_
