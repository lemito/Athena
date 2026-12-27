#pragma once

#include <chrono>
#include <string>
#include <string_view>

#include <library/cpp/openapi/response.hpp>
#include <userver/clients/http/client.hpp>
#include <userver/clients/http/request.hpp>
#include <userver/clients/http/response.hpp>
#include <userver/formats/json.hpp>

namespace athena::openapi {

// SerializeRequest owns URL, query, headers and body encoding. The pinned
// chaotic-openapi client template still needs an explicit HTTP method.
template <typename Response, typename Request, typename Serialize>
Response Proxy(userver::clients::http::Client& client,
               const std::string& base_url, const Request& request,
               Serialize serialize, std::string_view operation,
               const char* unavailable) {
  try {
    auto upstream = client.CreateRequest();
    upstream.timeout(std::chrono::seconds{9}).retry(1).follow_redirects(false);
    serialize(request, base_url, upstream);
    upstream.headers({{"Content-Type", "application/json"}});
    const auto separator = operation.find(' ');
    upstream.SetUrlTemplate(std::string(operation.substr(separator + 1)));
    upstream.set_custom_http_request_method(
        std::string(operation.substr(0, separator)));
    const auto reply = upstream.perform();
    const auto status = static_cast<int>(reply->status_code());
    return Respond<Response>(
        {status, status == 204
                     ? userver::formats::json::Value{}
                     : userver::formats::json::FromString(reply->body())});
  } catch (const std::exception&) {
    return Respond<Response>(
        {503, userver::formats::json::FromString(unavailable)});
  }
}
}  // namespace athena::openapi
