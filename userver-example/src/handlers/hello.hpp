#pragma once

#include <userver/server/handlers/http_handler_base.hpp>

namespace handlers::hello {

class Hello final : public userver::server::handlers::HttpHandlerBase {
public:
    static std::string GetName() { return "hello"; }

    Hello(const userver::components::ComponentConfig& config,
          const userver::components::ComponentContext& context);

    // Handle GET /hello
    std::string HandleRequestThrow(const userver::server::http::HttpRequest& request,
                                   userver::server::request::RequestContext& context) const override;
};

}  // namespace handlers::hello