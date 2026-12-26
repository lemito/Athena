#include "LinkRepository.hpp"

#include <curl/curl.h>

#include <chrono>
#include <stdexcept>

#include <userver/components/component_config.hpp>
#include <userver/components/component_context.hpp>
#include <userver/yaml_config/merge_schemas.hpp>
#include <userver/ydb/query.hpp>
#include <userver/ydb/table.hpp>
#include <userver/ydb/types.hpp>
#include <userver/crypto/random.hpp>
#include <userver/utils/encoding/hex.hpp>
#include <userver/utils/uuid4.hpp>

#include <library/cpp/events/outbox.hpp>

namespace link_shortener {
namespace {

using userver::ydb::Query;
using userver::ydb::Utf8;

bool IsHttpUrl(const std::string& value) {
  if (value.size() > 2048 || value.find_first_of("\r\n\t \\") != std::string::npos ||
      value.find('\0') != std::string::npos) {
    return false;
  }
  const auto separator = value.find("://");
  if (separator == std::string::npos || separator + 3 == value.size() ||
      value[separator + 3] == '/') {
    return false;
  }
  const std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> url(curl_url(), &curl_url_cleanup);
  if (!url || curl_url_set(url.get(), CURLUPART_URL, value.c_str(), CURLU_DISALLOW_USER) != CURLUE_OK) {
    return false;
  }
  char* raw_scheme = nullptr;
  if (curl_url_get(url.get(), CURLUPART_SCHEME, &raw_scheme, 0) != CURLUE_OK) {
    return false;
  }
  const std::unique_ptr<char, decltype(&curl_free)> scheme(raw_scheme, &curl_free);
  const std::string_view protocol(scheme.get());
  return protocol == "http" || protocol == "https";
}

std::string NewCode() {
  return userver::utils::encoding::ToHex(userver::crypto::GenerateRandomBlock(8));
}

std::string ReadText(userver::ydb::Row& row, std::string_view column) {
  return std::string(row.Get<std::optional<Utf8>>(column).value().GetUnderlying());
}

LinkData ReadLink(userver::ydb::Row row) {
  return {ReadText(row, "id"), ReadText(row, "long_url"), ReadText(row, "short_code"),
          ReadText(row, "owner_id"), row.Get<std::optional<std::int64_t>>("clicks").value_or(0)};
}

}  // namespace

LinkRepository::LinkRepository(const userver::components::ComponentConfig& config,
                               const userver::components::ComponentContext& context)
    : ComponentBase(config, context),
      table_client_(context.FindComponent<userver::ydb::YdbComponent>().GetTableClient("sampledb")),
      public_url_(config["public-url"].As<std::string>()),
      quota_(config["max-links-per-owner"].As<std::uint64_t>()) {
  if (!IsHttpUrl(public_url_) || public_url_.find_first_of("?#") != std::string::npos) {
    throw std::invalid_argument("link-repository public-url must be an absolute HTTP(S) URL");
  }
  if (public_url_.back() != '/') {
    public_url_ += '/';
  }
}

userver::yaml_config::Schema LinkRepository::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<userver::components::ComponentBase>(R"(
type: object
description: Short link storage and public URL construction
additionalProperties: false
properties:
    public-url:
        type: string
        description: Public base URL for redirects
    max-links-per-owner:
        type: integer
        minimum: 1
        description: Limit on the number of links owned by one account
)");
}

std::string LinkRepository::CreateLink(std::string_view url, std::string_view owner_id) {
  const std::string destination(url);
  if (!IsHttpUrl(destination)) {
    throw std::invalid_argument("original_link must be an absolute HTTP(S) URL");
  }

  for (int attempt = 0; attempt < 3; ++attempt) {
    const auto code = NewCode();
    bool taken = false;
    bool quota_exceeded = false;
    table_client_->RetryTx("store_link", {}, [&](userver::ydb::TxActor& tx) {
      auto reserved = tx.Execute(
          Query("DECLARE $code AS Utf8; SELECT short_code FROM `link_codes` "
                "WHERE short_code = $code"),
          "$code", Utf8{code});
      if (!reserved.GetCursor(0).empty()) {
        taken = true;
        return userver::ydb::TxAction::kRollback;
      }
      auto existing = tx.Execute(
          Query("DECLARE $code AS Utf8; SELECT id FROM `links` VIEW short_code_index "
                "WHERE short_code = $code LIMIT 1"),
          "$code", Utf8{code});
      taken = !existing.GetCursor(0).empty();
      if (taken) {
        return userver::ydb::TxAction::kRollback;
      }
      auto quota_result = tx.Execute(
          Query("DECLARE $owner AS Utf8; SELECT COUNT(*) AS used "
                "FROM `links` VIEW owner_links_index WHERE owner_id = $owner"),
          "$owner", Utf8{std::string(owner_id)});
      quota_exceeded = quota_result.GetCursor(0).GetFirstRow().Get<std::uint64_t>("used") >= quota_;
      if (quota_exceeded) {
        return userver::ydb::TxAction::kRollback;
      }
      tx.Execute(
          Query("DECLARE $code AS Utf8; DECLARE $url AS Utf8; DECLARE $owner AS Utf8; "
                "DECLARE $created AS Timestamp; "
                "INSERT INTO `links` (id, short_code, long_url, owner_id, created_at, clicks) "
                "VALUES ($code, $code, $url, $owner, $created, 0l)"),
          "$code", Utf8{code}, "$url", Utf8{destination}, "$owner", Utf8{std::string(owner_id)},
          "$created", std::chrono::system_clock::now());
      tx.Execute(
          Query("DECLARE $code AS Utf8; DECLARE $created AS Timestamp; "
                "INSERT INTO `link_codes` (short_code, created_at) VALUES ($code, $created)"),
          "$code", Utf8{code}, "$created", std::chrono::system_clock::now());
      return userver::ydb::TxAction::kCommit;
    });
    if (quota_exceeded) {
      throw LinkQuotaExceeded{};
    }
    if (!taken) {
      return code;
    }
  }
  throw std::runtime_error("could not allocate a unique short code");
}

std::string LinkRepository::PublicLink(std::string_view code) const {
  return public_url_ + std::string(code);
}

std::optional<std::string> LinkRepository::RecordClick(std::string_view short_code) {
  const auto event_id = userver::utils::generators::GenerateUuid();
  const auto occurred_at = std::chrono::system_clock::now();
  std::optional<std::string> destination;
  table_client_->RetryTx("record_link_click", {}, [&](userver::ydb::TxActor& tx) {
    destination.reset();
    auto response = tx.Execute(
        Query("DECLARE $short_code AS Utf8; "
              "SELECT id, long_url FROM `links` VIEW short_code_index "
              "WHERE short_code = $short_code AND NOT COALESCE(disabled, false) LIMIT 1"),
        "$short_code", Utf8{std::string(short_code)});
    auto cursor = response.GetCursor(0);
    if (cursor.empty()) {
      return userver::ydb::TxAction::kRollback;
    }
    auto row = cursor.GetFirstRow();
    const auto id = ReadText(row, "id");
    destination = ReadText(row, "long_url");
    athena::events::RecordEvent(tx, athena::events::OutboxKind::kLinks, event_id, id,
                                occurred_at);
    return userver::ydb::TxAction::kCommit;
  });
  return destination;
}

std::vector<LinkData> LinkRepository::ListLinks(std::string_view owner_id, std::string_view after,
                                               std::uint64_t limit) {
  auto response = table_client_->ExecuteDataQuery(
      Query("DECLARE $owner AS Utf8; DECLARE $after AS Utf8; DECLARE $limit AS Uint64; "
            "SELECT id, long_url, short_code, owner_id, clicks FROM `links` VIEW owner_links_index "
            "WHERE owner_id = $owner AND id > $after ORDER BY id LIMIT $limit"),
      "$owner", Utf8{std::string(owner_id)}, "$after", Utf8{std::string(after)}, "$limit", limit);
  auto cursor = response.GetCursor(0);
  std::vector<LinkData> links;
  for (auto row : cursor) {
    links.push_back(ReadLink(std::move(row)));
  }
  return links;
}

bool LinkRepository::DeleteLink(std::string_view short_code, std::string_view owner_id) {
  bool removed = false;
  table_client_->RetryTx("delete_link", {}, [&](userver::ydb::TxActor& tx) {
    removed = false;
    auto result = tx.Execute(
        Query("DECLARE $code AS Utf8; DECLARE $owner AS Utf8; "
              "SELECT id FROM `links` VIEW short_code_index "
              "WHERE short_code = $code AND owner_id = $owner LIMIT 1"),
        "$code", Utf8{std::string(short_code)}, "$owner", Utf8{std::string(owner_id)});
    auto cursor = result.GetCursor(0);
    if (cursor.empty()) return userver::ydb::TxAction::kRollback;
    auto row = cursor.GetFirstRow();
    const auto id = ReadText(row, "id");
    // Also reserve codes of links created before the link_codes migration.
    tx.Execute(
        Query("DECLARE $code AS Utf8; UPSERT INTO `link_codes` (short_code, created_at) "
              "VALUES ($code, CurrentUtcTimestamp())"),
        "$code", Utf8{std::string(short_code)});
    tx.Execute(Query("DECLARE $id AS Utf8; DELETE FROM `links` WHERE id = $id"), "$id", Utf8{id});
    removed = true;
    return userver::ydb::TxAction::kCommit;
  });
  return removed;
}

std::optional<std::string> LinkRepository::OwnedLinkId(
    std::string_view short_code, std::string_view owner_id) {
  auto result = table_client_->ExecuteDataQuery(
      Query("DECLARE $code AS Utf8; DECLARE $owner AS Utf8; "
            "SELECT id FROM `links` VIEW short_code_index "
            "WHERE short_code = $code AND owner_id = $owner LIMIT 1"),
      "$code", Utf8{std::string(short_code)}, "$owner", Utf8{std::string(owner_id)});
  auto cursor = result.GetCursor(0);
  if (cursor.empty()) return std::nullopt;
  auto row = cursor.GetFirstRow();
  return ReadText(row, "id");
}

}  // namespace link_shortener
