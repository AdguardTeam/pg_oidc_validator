// Unit tests for the JWT, JWKS and scope helpers in src/jwk.cpp.
//
// These tests do not need a running PostgreSQL server. They compile the real
// implementation against the PostgreSQL headers and the vendored jwt-cpp.
#include "jwk.hpp"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

int failures = 0;
int checks = 0;

void report(bool ok, const char* expression, int line) {
    ++checks;
    if (!ok) {
        ++failures;
        std::cerr << "FAIL line " << line << ": " << expression << '\n';
    }
}

#define CHECK(expression) report((expression), #expression, __LINE__)

#define CHECK_THROWS(expression)                                        \
    do {                                                                \
        bool threw = false;                                             \
        try {                                                          \
            (void)(expression);                                        \
        } catch (const std::exception&) {                              \
            threw = true;                                              \
        }                                                              \
        report(threw, "throws: " #expression, __LINE__);                \
    } while (false)

picojson::value parse_json(const std::string& text) {
    picojson::value value;
    const std::string error = picojson::parse(value, text);
    if (!error.empty()) {
        throw std::runtime_error("invalid test JSON: " + error);
    }
    return value;
}

std::string make_jwks(const std::string& key_json) {
    return R"({"keys":[)" + key_json + R"(]})";
}

std::string make_hmac_jwks(const std::string& kid, const std::string& jwk_secret,
                           const std::string& use = "sig", const std::string& alg = "HS256") {
    return make_jwks(R"({"kty":"oct","kid":")" + kid + R"(","use":")" + use + R"(","alg":")" + alg +
                     R"(","k":")" + jwk_secret + R"("})");
}

std::string sign_hs256(const std::string& secret, const std::string& issuer) {
    return jwt::create()
        .set_issuer(issuer)
        .set_type("JWT")
        .set_payload_claim("sub", picojson::value("alice"))
        .set_issued_now()
        .set_expires_in(std::chrono::seconds(300))
        .sign(jwt::algorithm::hs256{secret});
}

void test_issuer_info_url() {
    CHECK(issuer_info_url("https://issuer.example") == "https://issuer.example/.well-known/openid-configuration");
    CHECK(issuer_info_url("https://issuer.example/") == "https://issuer.example//.well-known/openid-configuration");
    CHECK(issuer_info_url("https://issuer.example/.well-known/openid-configuration") ==
          "https://issuer.example/.well-known/openid-configuration");
    CHECK(issuer_info_url("https://issuer.example/tenant/.well-known/openid-configuration") ==
          "https://issuer.example/tenant/.well-known/openid-configuration");
}

void test_parse_jwt_scopes() {
    const auto from_array = parse_jwt_scopes(parse_json(R"(["openid","pgscope"])"));
    CHECK(from_array.size() == 2);
    CHECK(from_array.contains("openid"));
    CHECK(from_array.contains("pgscope"));

    const auto from_string = parse_jwt_scopes(parse_json(R"("openid pgscope extra")"));
    CHECK(from_string.size() == 3);
    CHECK(from_string.contains("extra"));

    CHECK(parse_jwt_scopes(parse_json(R"("")")).empty());
    CHECK(parse_jwt_scopes(parse_json("null")).empty());
    CHECK(parse_jwt_scopes(parse_json("42")).empty());

    CHECK(parse_jwt_scopes(parse_json(R"(["a b"])")).contains("a b"));
}

void test_azure_scopes() {
    const scopes_t required{"openid", "api://app/read"};
    const scopes_t received{"read"};
    CHECK(azure_scopes_match(required, received));
    CHECK(azure_scopes_match(scopes_t{"openid"}, scopes_t{}));
    CHECK(!azure_scopes_match(required, scopes_t{"write"}));
    CHECK(!azure_scopes_match(scopes_t{"api://app/read"}, scopes_t{}));
    CHECK(azure_scopes_match(scopes_t{"api://app/"}, scopes_t{}));
    CHECK(issuer_is_azure("https://login.microsoftonline.com/tenant/v2.0"));
    CHECK(issuer_is_azure("https://sts.windows.net/tenant/"));
    CHECK(!issuer_is_azure("https://issuer.example"));
}

void test_hmac_key_selection() {
    const std::string secret = "unit-test-hmac-secret-0123456789";
    const std::string encoded =
        jwt::base::trim<jwt::alphabet::base64url>(jwt::base::encode<jwt::alphabet::base64url>(secret));
    const std::string issuer = "https://issuer.example";
    const std::string token = sign_hs256(secret, issuer);

    {
        const auto jwks = parse_json(make_hmac_jwks("hs1", encoded));
        const auto verifier = configure_verifier_with_jwks(issuer, jwks, "hs1");
        verifier.verify(jwt::decode(token));
    }

    {
        const auto jwks = parse_json(make_hmac_jwks("other", encoded));
        const auto verifier = configure_verifier_with_jwks(issuer, jwks, "hs1");
        CHECK_THROWS(verifier.verify(jwt::decode(token)));
    }

    {
        const auto jwks = parse_json(make_hmac_jwks("hs1", encoded, "enc"));
        const auto verifier = configure_verifier_with_jwks(issuer, jwks, "hs1");
        CHECK_THROWS(verifier.verify(jwt::decode(token)));
    }

    {
        const auto jwks = parse_json(make_hmac_jwks("hs1", encoded));
        const auto verifier = configure_verifier_with_jwks("https://other.example", jwks, "hs1");
        CHECK_THROWS(verifier.verify(jwt::decode(token)));
    }

    {
        const auto jwks = parse_json(R"({"keys":[{"kty":"oct","use":"sig","alg":"HS256","k":"abc"}]})");
        CHECK_THROWS(configure_verifier_with_jwks(issuer, jwks, "hs1"));
    }

    {
        const auto jwks = parse_json(R"({"keys":[{"kty":"oct","kid":"hs1","alg":"HS512","k":"abc"}]})");
        CHECK_THROWS(configure_verifier_with_jwks(issuer, jwks, "hs1"));
    }

    {
        const auto jwks = parse_json(make_hmac_jwks("hs1", "not valid base64url!"));
        CHECK_THROWS(configure_verifier_with_jwks(issuer, jwks, "hs1"));
    }

    {
        const auto jwks = parse_json(make_hmac_jwks("hs1", ""));
        CHECK_THROWS(configure_verifier_with_jwks(issuer, jwks, "hs1"));
    }

    {
        const auto jwks = parse_json(R"({"keys":[{"kty":"OKP","kid":"hs1","use":"sig","alg":"EdDSA"}]})");
        CHECK_THROWS(configure_verifier_with_jwks(issuer, jwks, "hs1"));
    }

    {
        const auto jwks = parse_json(R"({"keys":[{"kty":"RSA","kid":"rsa1","use":"sig"}]})");
        CHECK_THROWS(configure_verifier_with_jwks(issuer, jwks, "rsa1"));
    }

    {
        const auto jwks = parse_json(
            R"({"keys":[{"kty":"EC","kid":"ec1","use":"sig","crv":"P-999","x":"AA","y":"AA","alg":"ES256"}]})");
        CHECK_THROWS(configure_verifier_with_jwks(issuer, jwks, "ec1"));
    }

    {
        const auto jwks = parse_json(R"({"keys":[{"kty":"oct","kid":"hs1","use":"sig","alg":"HS256"}]})");
        CHECK_THROWS(configure_verifier_with_jwks(issuer, jwks, "hs1"));
    }

    {
        const auto jwks = parse_json(R"({"no-keys":[]})");
        CHECK_THROWS(configure_verifier_with_jwks(issuer, jwks, "hs1"));
    }

    {
        const auto jwks = parse_json(R"({"keys":"not-an-array"})");
        CHECK_THROWS(configure_verifier_with_jwks(issuer, jwks, "hs1"));
    }

    {
        const auto jwks = parse_json(R"(["not-an-object"])");
        CHECK_THROWS(configure_verifier_with_jwks(issuer, jwks, "hs1"));
    }
}

}  // namespace

int main() {
    test_issuer_info_url();
    test_parse_jwt_scopes();
    test_azure_scopes();
    test_hmac_key_selection();

    if (failures != 0) {
        std::cerr << failures << " of " << checks << " checks failed\n";
        return 1;
    }

    std::cout << checks << " checks passed\n";
    return 0;
}
