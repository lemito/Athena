#include <library/cpp/auth/bearer_token.hpp>

#include <userver/utest/utest.hpp>

namespace {

UTEST(BearerToken, ParsesCanonicalAuthorizationHeader) {
    const auto result = auth::ParseBearerToken("Bearer access-token");

    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.token(), "access-token");
}

UTEST(BearerToken, RejectsMissingHeader) {
    const auto result = auth::ParseBearerToken("");

    EXPECT_FALSE(result.ok());
    EXPECT_EQ(result.error(), auth::BearerTokenError::kMissing);
}

UTEST(BearerToken, RejectsWrongScheme) {
    const auto result = auth::ParseBearerToken("Basic access-token");

    EXPECT_FALSE(result.ok());
    EXPECT_EQ(result.error(), auth::BearerTokenError::kWrongScheme);
}

UTEST(BearerToken, RejectsEmptyToken) {
    const auto result = auth::ParseBearerToken("Bearer   ");

    EXPECT_FALSE(result.ok());
    EXPECT_EQ(result.error(), auth::BearerTokenError::kEmptyToken);
}

UTEST(BearerToken, RejectsTrailingData) {
    const auto result = auth::ParseBearerToken("Bearer access-token extra");

    EXPECT_FALSE(result.ok());
    EXPECT_EQ(result.error(), auth::BearerTokenError::kMalformed);
}

}  // namespace
