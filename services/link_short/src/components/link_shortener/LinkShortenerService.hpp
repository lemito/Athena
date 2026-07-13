#pragma once

#include <link_shortner_service.usrv.pb.hpp>
#include <string_view>

#include <userver/components/component_fwd.hpp>
#include <userver/ugrpc/server/service_component_base.hpp>

#include <library/cpp/snowflakeId_generator/gen.hpp>

#include "components/link_repository/LinkRepository.hpp"

namespace link_shortener {

class LinkShortenerService final : public LinkShortenerBase {
 public:
  explicit LinkShortenerService(LinkRepository& repo);

  using CreateLinkResult = userver::ugrpc::server::Result<CreateLinkResponse>;
  CreateLinkResult CreateLink(userver::ugrpc::server::CallContext& context,
                              CreateLinkRequest&& request) override;

  using FollowLinkResult = userver::ugrpc::server::Result<FollowLinkResponse>;
  FollowLinkResult FollowLink(userver::ugrpc::server::CallContext& context,
                              FollowLinkRequest&& request) override;

  using DeleteLinkResult =
      userver::ugrpc::server::Result<google::protobuf::Empty>;
  DeleteLinkResult DeleteLink(userver::ugrpc::server::CallContext& context,
                              DeleteLinkRequest&& request) override;

 private:
  LinkRepository& repo_;
  SnowflakeIdGenerator<> gen_;
};

class LinkShortenerComponent final
    : public userver::ugrpc::server::ServiceComponentBase {
 public:
  static constexpr std::string_view kName = "link_shortener-service";

  LinkShortenerComponent(const userver::components::ComponentConfig& config,
                         const userver::components::ComponentContext& context);

  static userver::yaml_config::Schema GetStaticConfigSchema();

 private:
  LinkShortenerService service_;
};

}  // namespace link_shortener
