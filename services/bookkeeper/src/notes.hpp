#pragma once

#include <handlers/bookkeeper/openapi.hpp>
#include <library/cpp/auth/token_verifier.hpp>
#include <library/cpp/openapi/response.hpp>
#include <userver/chaotic/openapi/server/dependencies.hpp>
#include <userver/components/component_base.hpp>
#include <userver/utils/function_ref.hpp>
#include "ytsaurus.hpp"

namespace bookkeeper {
class Notes final : public userver::components::ComponentBase {
 public:
  static constexpr std::string_view kName = "notes";
  Notes(const userver::components::ComponentConfig&,
        const userver::components::ComponentContext&);
  static userver::yaml_config::Schema GetStaticConfigSchema();
  athena::openapi::Result List(std::string_view authorization, std::string tag,
                               int64_t limit, std::string cursor,
                               std::string query = {}) const;
  athena::openapi::Result Create(
      std::string_view authorization,
      const handlers::bookkeeper::NoteContent&) const;
  athena::openapi::Result Get(std::string_view authorization,
                              const std::string& id) const;
  athena::openapi::Result Update(std::string_view authorization,
                                 const std::string& id,
                                 const handlers::bookkeeper::NoteUpdate&) const;
  athena::openapi::Result Delete(std::string_view authorization,
                                 const std::string& id, int64_t version) const;
  void Ready() const {
    storage_.Ready();
  }

 private:
  std::string Owner(std::string_view authorization) const;
  auth::TokenVerifier verifier_;
  Ytsaurus storage_;
};

inline constexpr userver::chaotic::openapi::server::dependencies::FactoryTag<
    const Notes&>
    kNotes;
athena::openapi::Result TryNotes(
    userver::utils::function_ref<athena::openapi::Result()> call);
}  // namespace bookkeeper
