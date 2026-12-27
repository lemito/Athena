#pragma once

#include <string>
#include <string_view>
#include <userver/ydb/table.hpp>
#include "auth_service_component.hpp"

namespace auth_service {
// Personal workspace provisioning shares the account transaction while the
// platform foundation is hosted in the auth process.
std::string EnsurePersonalWorkspace(userver::ydb::TxActor& tx,
                                    std::string_view user_id);

}  // namespace auth_service
