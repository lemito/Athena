#pragma once

#include <cstdint>
#include <memory>
#include <vector>
#include <optional>
#include <string>
#include <string_view>
#include <stdexcept>

#include <userver/components/component_base.hpp>

#include <userver/ydb/component.hpp>
#include <userver/yaml_config/schema.hpp>

namespace link_shortener {

struct LinkData {
  std::string id;
  std::string long_url;
  std::string short_code;
  std::string owner_id;
  std::int64_t clicks{};
};

class LinkQuotaExceeded final : public std::runtime_error {
 public:
  LinkQuotaExceeded() : std::runtime_error("link quota exceeded") {}
};

class LinkRepository final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "link-repository";

  LinkRepository(const userver::components::ComponentConfig& config,
                 const userver::components::ComponentContext& context);

  static userver::yaml_config::Schema GetStaticConfigSchema();

  std::string CreateLink(std::string_view url, std::string_view owner_id);
  std::string PublicLink(std::string_view code) const;
  std::vector<LinkData> ListLinks(std::string_view owner_id, std::string_view after,
                                  std::uint64_t limit);

  std::optional<std::string> RecordClick(std::string_view short_code);

  bool DeleteLink(std::string_view short_code, std::string_view owner_id);
  std::optional<std::string> OwnedLinkId(std::string_view short_code, std::string_view owner_id);


 private:
  std::shared_ptr<userver::ydb::TableClient> table_client_;
  std::string public_url_;
  std::uint64_t quota_;
};

}  // namespace link_shortener
