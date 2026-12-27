#include "view.hpp"

#include <notes.hpp>

namespace handlers::bookkeeper::bookkeeperready {
Response View::Handle(Request&& request, Deps&& deps, RequestContext&) {
  auto& service = deps[::bookkeeper::kNotes];
  (void)request;
  auto result = ::bookkeeper::TryNotes(
      [&] { return (service.Ready(), athena::openapi::Result{200, {}}); });
  if (result.status != 200) {
    result.status = 503;
  }
  return athena::openapi::Respond<Response>(result);
}
}  // namespace handlers::bookkeeper::bookkeeperready
