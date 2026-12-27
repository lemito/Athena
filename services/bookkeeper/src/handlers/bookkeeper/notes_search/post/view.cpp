#include "view.hpp"

#include <notes.hpp>

namespace handlers::bookkeeper::notes_search::post {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[::bookkeeper::kNotes];
  return athena::openapi::Respond<Response>(::bookkeeper::TryNotes([&] {
    return service.List(request.Authorization.value_or(""),
                        request.body.tag.value_or(""), request.body.limit,
                        request.body.cursor.value_or(""), request.body.query);
  }));
}
}  // namespace handlers::bookkeeper::notes_search::post
