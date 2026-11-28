#include "hello_component.hpp"

#include <userver/formats/json/parse.hpp>
#include <userver/formats/json/serialize.hpp>
#include <userver/server/handlers/http_handler_base.hpp>

namespace hello {

HelloComponent::HelloComponent(const userver::components::ComponentConfig& config,
                               const userver::components::ComponentContext& context)
    : userver::components::ComponentBase(config, context) {}

std::string HelloComponent::HandleRequestThrow(
    const userver::server::http::HttpRequest& request,
    userver::server::request::RequestContext& context) const {
    using namespace userver::formats::json;

    Json::Value response;
    response["message"] = "Hello from userver example!";

    request.GetResponseHeader().SetContentType("application/json");
    return SerializeJson(response);
}

}  // namespace hello