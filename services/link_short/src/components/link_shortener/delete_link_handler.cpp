#include "LinkShortenerService.hpp"

#include <userver/ugrpc/server/call_context.hpp>

namespace link_shortener {

LinkShortenerService::DeleteLinkResult LinkShortenerService::DeleteLink(
    userver::ugrpc::server::CallContext& /*context*/,
    DeleteLinkRequest&& request)
{
    try {
        repo_.DeleteLink(request.short_code(), request.user_id());
        return google::protobuf::Empty{};

    } catch (const std::exception& e) {
        return grpc::Status(grpc::StatusCode::INTERNAL, e.what());
    }
}
 
}  // namespace link_shortener
