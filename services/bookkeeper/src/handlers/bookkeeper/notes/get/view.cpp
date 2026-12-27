#include "view.hpp"

#include <notes.hpp>

namespace handlers::bookkeeper::notes::get {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[::bookkeeper::kNotes];
  return athena::openapi::Respond<Response>(::bookkeeper::TryNotes([&] {
    return service.List(request.Authorization.value_or(""),
                        request.tag.value_or(""), request.limit.value_or(20),
                        request.cursor.value_or(""));
  }));
}
}  // namespace handlers::bookkeeper::notes::get
