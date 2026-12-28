#pragma once

#include <handlers/agenthub/openapi.hpp>
#include <library/cpp/auth/token_verifier.hpp>
#include <library/cpp/openapi/response.hpp>
#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/clients/http/client.hpp>
#include <userver/components/component_base.hpp>
#include <userver/utils/function_ref.hpp>
#include <userver/ydb/table.hpp>
#include "jobs.hpp"

namespace agenthub {
class Hub final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "agenthub";
  Hub(const userver::components::ComponentConfig&,
      const userver::components::ComponentContext&);
  static userver::yaml_config::Schema GetStaticConfigSchema();
  athena::openapi::Result List(std::string_view authorization, bool devices,
                               const std::string& after) const;
  athena::openapi::Result RegisterDevice(
      std::string_view authorization,
      const handlers::agenthub::DeviceRegistration&) const;
  athena::openapi::Result RevokeDevice(std::string_view authorization,
                                       const std::string& device) const;
  athena::openapi::Result CreateSession(
      std::string_view authorization, const std::string& token,
      const handlers::agenthub::SessionInput&) const;
  athena::openapi::Result ListEvents(std::string_view authorization,
                                     const std::string& session,
                                     int64_t after) const;
  athena::openapi::Result AppendEvent(std::string_view authorization,
                                      const std::string& session,
                                      const std::string& token,
                                      const handlers::agenthub::Event&) const;

  // Internal H3 operations. No remote dispatch until the I3 access checks.
  jobs::Job OwnerJob(std::string_view authorization,
                     const std::string& request_id,
                     const jobs::OwnerCommand& command) const;
  jobs::Job DeviceJob(std::string_view authorization,
                      const std::string& request_id, const std::string& device,
                      const std::string& token, const std::string& session,
                      const jobs::DeviceCommand& command) const;

 private:
  std::string Workspace(std::string_view authorization) const;
  auth::TokenVerifier verifier_;
  userver::clients::http::Client& http_;
  std::string auth_url_;
  std::shared_ptr<userver::ydb::TableClient> table_;
};

inline constexpr userver::chaotic::openapi::server::dependencies::FactoryTag<
    const Hub&>
    kHub;
athena::openapi::Result TryHub(
    userver::utils::function_ref<athena::openapi::Result()> call);
}  // namespace agenthub
