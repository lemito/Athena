#include "view.hpp"

#include <userver/logging/log.hpp>
#include <userver/ydb/exceptions.hpp>

#include "components/link_repository/LinkRepository.hpp"
#include "link_service_component.hpp"

namespace handlers::link_short::short_code::get {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext&) {
  auto& repo = deps[link_shortener::kLinkRepoDep];
  try {
    auto destination = repo.RecordClick(request.short_code);
    if (!destination) {
      return Response404{};
    }
    return Response302{.Location = std::move(*destination)};
  } catch (const userver::ydb::BaseError&) {
    LOG_LIMITED_WARNING() << "Could not persist a link click";
    return Response503{};
  }
}

}  // namespace handlers::link_short::short_code::get
