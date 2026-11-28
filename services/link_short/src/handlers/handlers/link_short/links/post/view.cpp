#include "view.hpp"

#include <chrono>

#include <library/cpp/snowflake_id_generator/gen.hpp>

#include "components/link_repository/LinkRepository.hpp"
#include "fmt/format.h"
#include "handlers/link_short/links/post/responses.hpp"
#include "handlers/link_short/openapi.hpp"
#include "link_service_component.hpp"

namespace handlers::link_short::links::post {

Response View::Handle(Request&& request, Deps&& deps,
                      userver::server::request::RequestContext& context) {
  (void)context;
  std::string_view userId = request.x_user_id;
  if (userId.empty()) {
    throw Response401{};
  }

  if (request.body.original_link.empty()) {
    throw Response400{};
  }

  auto& repo = deps[::link_shortener::kLinkRepoDep];

  SnowflakeIdGenerator<> gen{0};
  auto short_code = gen.NextIdString();

  auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch())
                    .count();

  repo.StoreLink({
      .id = short_code,
      .long_url = request.body.original_link,
      .short_code = short_code,
      .owner_id = request.x_user_id,
      .created_at_ms = static_cast<std::uint64_t>(now_ms),
  });

  return Response201{{
      .short_code = short_code,
      .short_link = fmt::format("https://sh.some-domain.ru/{}", short_code),
  }};
}

}  // namespace handlers::link_short::links::post
