#include "LinkShortenerService.hpp"

#include <chrono>

#include <userver/ugrpc/server/call_context.hpp>

namespace link_shortener {

LinkShortenerService::CreateLinkResult LinkShortenerService::CreateLink(
    userver::ugrpc::server::CallContext& context, CreateLinkRequest&& request) {
  try {
    const auto& metadata = context.GetServerContext().client_metadata();
    auto iter = metadata.find("x-user-id");
    if (iter == metadata.end()) {
      return grpc::Status(grpc::StatusCode::UNAUTHENTICATED,
                          "x-user-id metadata not found");
    }
    std::string user_id(iter->second.data(), iter->second.length());

    std::string snowflake_id = gen_.NextIdString();

    std::string short_code;
    if (request.has_custom_alias()) {
      const auto& alias = request.custom_alias();
      if (repo_.IsAliasTaken(alias)) {
        return grpc::Status(grpc::StatusCode::ALREADY_EXISTS,
                            "custom alias already taken");
      }
      short_code = alias;
    } else {
      short_code = snowflake_id;
    }

    auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::system_clock::now().time_since_epoch())
                      .count();

    LinkData data{.id = snowflake_id,
                  .long_url = request.long_url(),
                  .short_code = short_code,
                  .owner_id = user_id,
                  .created_at_ms = static_cast<std::uint64_t>(now_ms)};

    repo_.StoreLink(data);

    CreateLinkResponse resp;
    auto* link = resp.mutable_link();
    link->set_id(data.id);
    link->set_long_url(data.long_url);
    link->set_short_code(data.short_code);
    link->set_owner_id(data.owner_id);
    link->mutable_created_at()->set_seconds(now_ms / 1000);
    link->mutable_created_at()->set_nanos((now_ms % 1000) * 1000000);

    return resp;

  } catch (const std::exception& e) {
    return grpc::Status(grpc::StatusCode::INTERNAL, e.what());
  }
}

}  // namespace link_shortener
