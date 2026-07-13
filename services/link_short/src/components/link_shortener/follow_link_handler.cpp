#include "LinkShortenerService.hpp"

#include <userver/ugrpc/server/call_context.hpp>

namespace link_shortener {

LinkShortenerService::FollowLinkResult LinkShortenerService::FollowLink(
    userver::ugrpc::server::CallContext& /*context*/,
    FollowLinkRequest&& request) {
  try {
    auto link = repo_.GetLink(request.short_code());
    if (!link) {
      return grpc::Status(grpc::StatusCode::NOT_FOUND, "link not found");
    }

    FollowLinkResponse resp;
    resp.set_long_url(link->long_url);
    return resp;

  } catch (const std::exception& e) {
    return grpc::Status(grpc::StatusCode::INTERNAL, e.what());
  }
}

}  // namespace link_shortener
