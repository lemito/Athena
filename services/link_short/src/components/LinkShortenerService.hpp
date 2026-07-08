#pragma once

#include <link_shortner_service.usrv.pb.hpp>
#include <string_view>
#include <userver/utest/using_namespace_userver.hpp>

#include <userver/components/component_fwd.hpp>
#include <userver/ugrpc/server/service_component_base.hpp>

namespace link_shortener {

/// [service]
class LinkShortenerService final : public LinkShortenerBase {
 public:
  explicit LinkShortenerService();

  using CreateLinkResult =
      ugrpc::server::Result< ::link_shortener::CreateLinkResponse>;
  CreateLinkResult CreateLink(
      ugrpc::server::CallContext& context,
      ::link_shortener::CreateLinkRequest&& request) override;

  using FollowLinkResult =
      ugrpc::server::Result< ::link_shortener::FollowLinkResponse>;
  FollowLinkResult FollowLink(
      ugrpc::server::CallContext& context,
      ::link_shortener::FollowLinkRequest&& request) override;

  using DeleteLinkResult = ugrpc::server::Result< ::google::protobuf::Empty>;
  DeleteLinkResult DeleteLink(
      ugrpc::server::CallContext& context,
      ::link_shortener::DeleteLinkRequest&& request) override;
};
/// [service]

/// [component]
class LinkShortenerComponent final
    : public ugrpc::server::ServiceComponentBase {
 public:
  static constexpr std::string_view kName = "link_shortener-service";

  LinkShortenerComponent(const components::ComponentConfig& config,
                         const components::ComponentContext& context);

  static yaml_config::Schema GetStaticConfigSchema();

 private:
  LinkShortenerService service_;
};
/// [component]

}  // namespace link_shortener