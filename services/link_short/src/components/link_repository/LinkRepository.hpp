#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <userver/components/component_base.hpp>
#include <userver/ydb/component.hpp>
#include <userver/ydb/table.hpp>

namespace link_shortener {

struct LinkData {
  std::string id;
  std::string long_url;
  std::string short_code;
  std::string owner_id;
  std::uint64_t created_at_ms;
};

class LinkRepository final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "link-repository";

  LinkRepository(const userver::components::ComponentConfig& config,
                 const userver::components::ComponentContext& context);

  void StoreLink(const LinkData& data);

  std::optional<LinkData> GetLink(std::string_view short_code);

  bool DeleteLink(std::string_view short_code, std::string_view owner_id);

  bool IsAliasTaken(std::string_view alias);

 private:
  std::shared_ptr<userver::ydb::TableClient> table_client_;
};

}  // namespace link_shortener
