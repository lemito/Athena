#pragma once

#include <userver/components/component_config.hpp>
#include <userver/components/component_context.hpp>
#include <userver/server/handlers/http_handler_base.hpp>
#include <userver/server/http/http_response.hpp>
#include <userver/yaml_config/merge_schemas.hpp>
#include <userver/ydb/component.hpp>
#include <userver/ydb/exceptions.hpp>
#include <userver/ydb/table.hpp>

namespace athena {

class YdbReadiness final : public userver::server::handlers::HttpHandlerBase {
 public:
  static constexpr std::string_view kName = "handler-readiness";

  YdbReadiness(const userver::components::ComponentConfig& config,
               const userver::components::ComponentContext& context)
      : HttpHandlerBase(config, context),
        table_(context.FindComponent<userver::ydb::YdbComponent>().GetTableClient("sampledb")),
        query_(config["probe-query"].As<std::string>()) {}

  static userver::yaml_config::Schema GetStaticConfigSchema() {
    return userver::yaml_config::MergeSchemas<userver::server::handlers::HttpHandlerBase>(R"(
type: object
description: Check that the YDB schema required by HTTP handlers is available
additionalProperties: false
properties:
    probe-query:
        type: string
        description: Read-only YDB readiness query
)");
  }

  std::string HandleRequestThrow(const userver::server::http::HttpRequest& request,
                                 userver::server::request::RequestContext&) const override {
    try {
      table_->ExecuteDataQuery(query_);
      return "ready";
    } catch (const userver::ydb::BaseError&) {
      request.GetHttpResponse().SetStatus(userver::http::StatusCode::kServiceUnavailable);
      return "waiting for YDB";
    }
  }

 private:
  std::shared_ptr<userver::ydb::TableClient> table_;
  userver::ydb::Query query_;
};

}  // namespace athena
