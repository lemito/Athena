#pragma once

#include <userver/components/component_base.hpp>
#include <userver/formats/json/dom.hpp>
#include <userver/server/handlers/http_handler_base.hpp>

namespace hello {

class HelloComponent final : public userver::components::ComponentBase {
public:
    static std::string GetName() { return "hello"; }

    HelloComponent(const userver::components::ComponentConfig& config,
                   const userver::components::ComponentContext& context);
    ~HelloComponent() override = default;

private:
    // Handler for GET /hello
    std::string HandleRequestThrow(const userver::server::http::HttpRequest& request,
                                   userver::server::request::RequestContext& context) const;
};

}  // namespace hello