#include "view.hpp"

#include <notes.hpp>

namespace handlers::bookkeeper::notes_id::get {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[::bookkeeper::kNotes];
  return athena::openapi::Respond<Response>(::bookkeeper::TryNotes([&] {
    return service.Get(request.Authorization.value_or(""), request.id);
  }));
}
}  // namespace handlers::bookkeeper::notes_id::get
