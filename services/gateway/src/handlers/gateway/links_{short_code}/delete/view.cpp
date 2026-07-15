#include "view.hpp"

namespace handlers::gateway::links_short_code::delete_ {

Response View::Handle(Request&& /*request*/, Deps&& /*deps*/) {
  // Handle request using dependencies from Deps (clients, caches, configs, databases...)
  return {};
}

/*

std::string View::GetResponseForLogging(
    const Response& response,
    const std::string& serialized_response,
    USERVER_NAMESPACE::server::request::RequestContext& context) {
    (void)response;
    (void)serialized_response;
    (void)context;
    return {};
}
*/

}  // namespace handlers::gateway::links_short_code::delete_
