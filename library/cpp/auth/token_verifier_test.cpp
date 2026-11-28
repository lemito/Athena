#include <library/cpp/auth/token_verifier.hpp>

#include <userver/utest/utest.hpp>

namespace {

const auth::TokenVerificationPolicy kPolicy{
    .issuer = "athena-auth",
    .audience = "athena-gateway",
    .public_key_pem = "not-a-real-key",
};

UTEST(TokenVerifier, RejectsMalformedToken) {
    const auth::TokenVerifier verifier(kPolicy);

    const auto result = verifier.Verify("not-a-jwt");

    EXPECT_FALSE(result.ok());
    EXPECT_EQ(result.error(), auth::TokenVerificationError::kMalformed);
}

UTEST(TokenVerifier, RejectsNonRs256Algorithm) {
    const auth::TokenVerifier verifier(kPolicy);

    const auto result = verifier.Verify(
        "eyJhbGciOiJub25lIiwidHlwIjoiSldUIn0."
        "eyJzdWIiOiJ1c2VyLTEiLCJpc3MiOiJhdGhlbmEtYXV0aCIsImF1ZCI6ImF0aGVuYS1nYXRld2F5Iiw"
        "iZXhwIjo0MTAyNDQ0ODAwLCJqdGkiOiJqdGktMSIsInNpZCI6InNpZC0xIn0.");

    EXPECT_FALSE(result.ok());
    EXPECT_EQ(result.error(), auth::TokenVerificationError::kWrongAlgorithm);
}

UTEST(TokenVerifier, RejectsMissingRequiredClaim) {
    const auth::TokenVerifier verifier(kPolicy);

    const auto result = verifier.Verify(
        "eyJhbGciOiJSUzI1NiIsInR5cCI6IkpXVCJ9."
        "eyJzdWIiOiJ1c2VyLTEiLCJpc3MiOiJhdGhlbmEtYXV0aCIsImF1ZCI6ImF0aGVuYS1nYXRld2F5In0.");

    EXPECT_FALSE(result.ok());
    EXPECT_EQ(result.error(), auth::TokenVerificationError::kMissingClaim);
}

}  // namespace
