#include "LinkShortenerService.hpp"

using CreateLinkResult =
    ugrpc::server::Result< ::link_shortener::CreateLinkResponse>;
CreateLinkResult CreateLink(ugrpc::server::CallContext& context,
                            ::link_shortener::CreateLinkRequest&& request) {
  try {
    link_shortener::CreateLinkResponse resp;
    auto& long_url = request.long_url();
    // auto& userId = request.user_id();
    const auto& client_metadata = context.GetServerContext().client_metadata();
    std::string userId;
    auto iter = client_metadata.find("x-user-id");
    if (iter == client_metadata.end()) {
      return grpc::Status(grpc::StatusCode::UNAUTHENTICATED,
                          "user-id not found");
    }

    userId.assign(iter->second.data(), iter->second.length());

    std::optional<std::string> customAlias;
    if (request.has_custom_alias()) {
      customAlias = request.custom_alias();
    } else {
      customAlias = std::nullopt;
    }

    auto* allocated_link = new ::link_shortener::Link();
    allocated_link->set_allocated_long_url(new std::string(long_url));
    allocated_link->set_allocated_created_at(new ::google::protobuf::Timestamp);
    allocated_link->set_allocated_owner_id(new std::string(userId));
    /*
    TODO: реализация сокращалки и добавления в ybd
    оттуда узнаем short_link и id
    */
    allocated_link->set_allocated_short_code(new std::string("TMP"));
    allocated_link->set_allocated_id(new std::string("TMP"));

    resp.set_allocated_link(allocated_link);

    return resp;
  } catch (const std::exception& e) {
    return grpc::Status(grpc::StatusCode::INTERNAL, e.what());
  }
}

link_shortener::FollowLinkRequest FollowLink(
    ugrpc::server::CallContext& context,
    ::link_shortener::FollowLinkRequest&& request) {}

link_shortener::DeleteLinkRequest DeleteLink(
    ugrpc::server::CallContext& context,
    ::link_shortener::DeleteLinkRequest&& request) {}