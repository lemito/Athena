#include "view.hpp"

#include <clients/gateway/exceptions.hpp>
#include <clients/gateway/requests.hpp>
#include <clients/gateway/responses.hpp>
#include <clients/gateway/client.hpp>

namespace handlers::gateway::short_code::get {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext&) {
  auto& client = deps[::clients::gateway::kDependency];
  try {
    const auto response = client.ShortCodeGet({.short_code = std::move(request.short_code)});
    return Response302{.Location = response.Location};
  } catch (const ::clients::gateway::short_code::get::Response404&) {
    return Response404{};
  } catch (const ::clients::gateway::short_code::get::Response503&) {
    return Response503{};
  } catch (const ::clients::gateway::short_code::get::TimeoutException&) {
    return Response503{};
  }
}

}  // namespace handlers::gateway::short_code::get
