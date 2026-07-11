#pragma once

#include <userver/components/loggable_component_base.hpp>

class S3ApiSampleComponent : public components::LoggableComponentBase {
public:
    // `kName` is used as the component name in static config
    static constexpr std::string_view kName = "s3-sample-component";
 
    S3ApiSampleComponent(const components::ComponentConfig& config, const components::ComponentContext& context);
 
    s3api::ClientPtr GetClient();
 
    static yaml_config::Schema GetStaticConfigSchema();
 
private:
    SnowflakeIdGenerator gen;
};