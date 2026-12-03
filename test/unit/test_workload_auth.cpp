#include <algorithm>
#include <chrono>
#include <ctime>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "test_framework.hpp"
#include "token_helpers.hpp"
#include "workload_auth.hpp"

namespace {

const long test_now = static_cast<long>(std::time(nullptr));
constexpr long test_skew = 30;

// The accepted time-claim range is the narrower of the calendar range and the
// system clock range. The clock is nanoseconds (year 2262) on Linux but can be
// microseconds (year 294247) in other standard libraries, so the bound is
// computed here instead of hardcoding a platform-specific value.
constexpr long long system_clock_seconds =
    std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::duration::max()).count();
constexpr double latest_claim_time = std::min(253402300799.0, static_cast<double>(system_clock_seconds) - 3600.0);
constexpr double earliest_claim_time = std::max(-62135596800.0, -static_cast<double>(system_clock_seconds) + 3600.0);

issuer_config make_issuer(const std::string& name, const std::string& url, bool kubernetes = false,
                          std::vector<std::string> identity_claims = {}) {
  issuer_config config;
  config.name = name;
  config.issuer = url;
  config.jwks_uri = url + "/jwks";
  config.audiences = {"agrd-postgres"};
  config.kubernetes = kubernetes;
  config.identity_claims = std::move(identity_claims);
  return config;
}

struct harness {
  std::vector<issuer_config> issuers;
  std::vector<const issuer_config*> trusted;
  std::map<std::string, std::vector<signing_key>> keys_by_issuer;
  std::vector<signing_key> default_keys = testutil::fixture_keys();
  std::vector<signing_key> rotated_keys;
  bool refresh_allowed = false;
  int load_calls = 0;
  int refresh_calls = 0;

  harness& add(const issuer_config& config) {
    issuers.push_back(config);
    return *this;
  }

  harness& trust_all() {
    trusted.clear();

    for (const auto& issuer : issuers) {
      trusted.push_back(&issuer);
    }

    return *this;
  }

  harness& only(const std::string& name) {
    trusted.clear();

    for (const auto& issuer : issuers) {
      if (issuer.name == name) {
        trusted.push_back(&issuer);
      }
    }

    return *this;
  }

  std::vector<signing_key> keys_for(const issuer_config& issuer) const {
    const auto it = keys_by_issuer.find(issuer.name);

    if (it != keys_by_issuer.end()) {
      return it->second;
    }

    return default_keys;
  }

  workload_validation run(const std::string& token, long now = test_now, long skew = test_skew) {
    return validate_workload_token(
        trusted, token,
        [&](const issuer_config& issuer) {
          ++load_calls;
          return keys_for(issuer);
        },
        [&](const issuer_config&) -> std::optional<std::vector<signing_key>> {
          ++refresh_calls;

          if (!refresh_allowed) {
            return std::nullopt;
          }

          keys_by_issuer.clear();
          default_keys = rotated_keys;
          return default_keys;
        },
        now, skew);
  }
};

harness two_issuer_harness() {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal"));
  h.add(make_issuer("prod-us", "https://oidc.prod-us.example.internal"));
  h.add(make_issuer("dev", "https://oidc.dev.example.internal", true));
  h.trust_all();
  return h;
}

}  // namespace

TEST(accepts_valid_service_account_token) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  const auto result = h.run(testutil::make_token({}));

  CHECK_EQ(result.identity, std::string("prod-eu:system:serviceaccount:prod:dnsbackend-service"));
  CHECK_EQ(result.issuer_name, std::string("prod-eu"));
  CHECK_EQ(result.subject, std::string("system:serviceaccount:prod:dnsbackend-service"));
  CHECK_EQ(h.load_calls, 1);
  CHECK_EQ(h.refresh_calls, 0);
}

TEST(accepts_tokens_from_each_trusted_issuer) {
  auto h = two_issuer_harness();

  auto options = testutil::token_options{};
  options.issuer = "https://oidc.prod-us.example.internal";
  const auto us = h.run(testutil::make_token(options));
  CHECK_EQ(us.identity, std::string("prod-us:system:serviceaccount:prod:dnsbackend-service"));

  options.issuer = "https://oidc.dev.example.internal";
  options.subject = "system:serviceaccount:dev:dnsbackend-service";
  options.kube_namespace = "dev";
  options.kube_service_account = "dnsbackend-service";
  const auto dev = h.run(testutil::make_token(options));
  CHECK_EQ(dev.identity, std::string("dev:system:serviceaccount:dev:dnsbackend-service"));
}

TEST(same_service_account_in_different_clusters_gets_distinct_identity) {
  auto h = two_issuer_harness();

  auto eu_options = testutil::token_options{};
  eu_options.issuer = "https://oidc.prod-eu.example.internal";

  auto us_options = eu_options;
  us_options.issuer = "https://oidc.prod-us.example.internal";

  const auto eu = h.run(testutil::make_token(eu_options));
  const auto us = h.run(testutil::make_token(us_options));

  CHECK(eu.identity != us.identity);
  CHECK_EQ(eu.subject, us.subject);
  CHECK_EQ(eu.identity, std::string("prod-eu:system:serviceaccount:prod:dnsbackend-service"));
  CHECK_EQ(us.identity, std::string("prod-us:system:serviceaccount:prod:dnsbackend-service"));
}

TEST(composes_the_identity_from_vault_claims) {
  harness h;
  h.add(make_issuer("vault", "https://vault.test/v1/identity/oidc", false,
                    {"cluster", "kubernetes_namespace", "service"}))
      .trust_all();

  auto options = testutil::token_options{};
  options.issuer = "https://vault.test/v1/identity/oidc";
  options.subject = "vault-entity-id";
  options.include_kube_claims = false;
  options.extra_claims = {
      {"cluster", "vibe"}, {"kubernetes_namespace", "dev-tools"}, {"service", "httpdebugger-service"}};

  const auto result = h.run(testutil::make_token(options));

  CHECK_EQ(result.identity, std::string("vault:vibe:dev-tools:httpdebugger-service"));
  CHECK_EQ(result.subject, std::string("vibe:dev-tools:httpdebugger-service"));
}

TEST(accepts_an_explicit_sub_identity_claim_for_a_kubernetes_issuer) {
  harness h;
  h.add(make_issuer("dev", "https://oidc.dev.example.internal", true, {"sub"})).trust_all();

  auto options = testutil::token_options{};
  options.issuer = "https://oidc.dev.example.internal";

  const auto result = h.run(testutil::make_token(options));

  CHECK_EQ(result.identity, std::string("dev:system:serviceaccount:prod:dnsbackend-service"));
  CHECK_EQ(result.subject, std::string("system:serviceaccount:prod:dnsbackend-service"));
}

TEST(accepts_a_space_inside_a_configured_identity_claim) {
  harness h;
  h.add(make_issuer("vault", "https://vault.test/v1/identity/oidc", false,
                    {"cluster", "kubernetes_namespace", "service"}))
      .trust_all();

  auto options = testutil::token_options{};
  options.issuer = "https://vault.test/v1/identity/oidc";
  options.subject = "vault-entity-id";
  options.include_kube_claims = false;
  options.extra_claims = {{"cluster", "vibe"}, {"kubernetes_namespace", "dev-tools"}, {"service", "billing worker"}};

  const auto result = h.run(testutil::make_token(options));

  CHECK_EQ(result.identity, std::string("vault:vibe:dev-tools:billing worker"));
}

TEST(accepts_four_claims_of_the_maximum_length) {
  harness h;
  h.add(make_issuer("vault", "https://vault.test/v1/identity/oidc", false,
                    {"cluster", "kubernetes_namespace", "service", "region"}))
      .trust_all();

  auto options = testutil::token_options{};
  options.issuer = "https://vault.test/v1/identity/oidc";
  options.subject = "vault-entity-id";
  options.include_kube_claims = false;
  options.extra_claims = {
      {"cluster", std::string(512, 'a')},
      {"kubernetes_namespace", std::string(512, 'b')},
      {"service", std::string(512, 'c')},
      {"region", std::string(512, 'd')},
  };

  const auto result = h.run(testutil::make_token(options));

  CHECK_EQ(result.subject.length(), std::size_t{4} * 512 + 3);
  CHECK_EQ(result.identity.length(), result.subject.length() + 6);
}

TEST(rejects_a_configured_identity_claim_longer_than_512_characters) {
  harness h;
  h.add(make_issuer("vault", "https://vault.test/v1/identity/oidc", false,
                    {"cluster", "kubernetes_namespace", "service"}))
      .trust_all();

  auto options = testutil::token_options{};
  options.issuer = "https://vault.test/v1/identity/oidc";
  options.subject = "vault-entity-id";
  options.include_kube_claims = false;
  options.extra_claims = {
      {"cluster", "vibe"}, {"kubernetes_namespace", "dev-tools"}, {"service", std::string(513, 's')}};

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "no usable \"service\" claim");
}

TEST(requires_every_configured_identity_claim) {
  harness h;
  h.add(make_issuer("vault", "https://vault.test/v1/identity/oidc", false,
                    {"cluster", "kubernetes_namespace", "service"}))
      .trust_all();

  auto options = testutil::token_options{};
  options.issuer = "https://vault.test/v1/identity/oidc";
  options.subject = "vault-entity-id";
  options.include_kube_claims = false;
  options.extra_claims = {{"cluster", "vibe"}, {"kubernetes_namespace", "dev-tools"}};

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "no usable \"service\" claim");
}

TEST(rejects_a_delimiter_inside_a_configured_identity_claim) {
  harness h;
  h.add(make_issuer("vault", "https://vault.test/v1/identity/oidc", false,
                    {"cluster", "kubernetes_namespace", "service"}))
      .trust_all();

  auto options = testutil::token_options{};
  options.issuer = "https://vault.test/v1/identity/oidc";
  options.subject = "vault-entity-id";
  options.include_kube_claims = false;
  options.extra_claims = {{"cluster", "other:vibe"}, {"kubernetes_namespace", "dev-tools"}, {"service", "svc"}};

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "no usable \"cluster\" claim");
}

TEST(rejects_untrusted_issuer) {
  auto h = two_issuer_harness();
  h.only("prod-eu");

  auto options = testutil::token_options{};
  options.issuer = "https://oidc.prod-us.example.internal";

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "is not trusted by this authentication rule");
}

TEST(rejects_unknown_issuer) {
  auto h = two_issuer_harness();

  auto options = testutil::token_options{};
  options.issuer = "https://attacker.example.internal";

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "is not trusted by this authentication rule");
}

TEST(rejects_keys_from_another_issuer) {
  auto h = two_issuer_harness();
  h.keys_by_issuer["prod-eu"] = {testutil::fixture_keys()[0]};  // only key-a
  h.keys_by_issuer["prod-us"] = {testutil::fixture_keys()[1]};  // only key-b
  h.only("prod-eu");

  // A token signed by prod-us' key, but claiming to be from prod-eu.
  auto options = testutil::token_options{};
  options.kid = "key-b";
  options.private_key_pem = rsa_key_b_pem;

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "no usable signing key for kid \"key-b\"");
}

TEST(rejects_invalid_signature) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  auto options = testutil::token_options{};
  options.private_key_pem = rsa_key_b_pem;  // key-a's kid, key-b's signature
  options.kid = "key-a";

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "signature verification failed");
  CHECK_EQ(h.refresh_calls, 0);
}

TEST(rejects_wrong_audience) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  auto options = testutil::token_options{};
  options.audience = "kubernetes-api";

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "is not allowed for issuer \"prod-eu\"");
}

TEST(rejects_missing_audience) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  auto options = testutil::token_options{};
  options.include_aud = false;

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "no usable audience");
}

TEST(accepts_string_and_array_audiences) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  auto options = testutil::token_options{};
  CHECK_NOTHROW(h.run(testutil::make_token(options)));

  options.string_audience = false;
  CHECK_NOTHROW(h.run(testutil::make_token(options)));

  options.audience = "kubernetes-api";
  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "is not allowed");
}

TEST(rejects_temporal_failures) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  auto expired = testutil::token_options{};
  expired.issued_at = test_now - 3600;
  expired.expires_at = test_now - 60;
  CHECK_THROWS_WITH(h.run(testutil::make_token(expired)), "token has expired");

  auto future = testutil::token_options{};
  future.issued_at = test_now + 3600;
  future.expires_at = test_now + 7200;
  CHECK_THROWS_WITH(h.run(testutil::make_token(future)), "token was issued in the future");

  auto not_yet_valid = testutil::token_options{};
  not_yet_valid.issued_at = test_now - 10;
  not_yet_valid.expires_at = test_now + 600;
  auto payload = testutil::default_payload(not_yet_valid);
  payload["nbf"] = picojson::value(static_cast<double>(test_now + 120));
  not_yet_valid.raw_payload = picojson::value(payload).serialize();
  CHECK_THROWS_WITH(h.run(testutil::make_token(not_yet_valid)), "not valid yet");

  auto missing_exp = testutil::token_options{};
  missing_exp.include_exp = false;
  CHECK_THROWS_WITH(h.run(testutil::make_token(missing_exp)), "no expiration");

  auto missing_iat = testutil::token_options{};
  missing_iat.include_iat = false;
  CHECK_THROWS_WITH(h.run(testutil::make_token(missing_iat)), "no issued-at");

  auto inverted = testutil::token_options{};
  inverted.issued_at = test_now + 20;
  inverted.expires_at = test_now + 10;
  CHECK_THROWS_WITH(h.run(testutil::make_token(inverted)), "lifetime is invalid");
}

TEST(allows_bounded_clock_skew) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  auto options = testutil::token_options{};
  options.expires_at = test_now - 5;

  CHECK_NOTHROW(h.run(testutil::make_token(options), test_now, 60));
  CHECK_THROWS_WITH(h.run(testutil::make_token(options), test_now, 0), "token has expired");
}

TEST(rejects_missing_or_malformed_subject) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  auto options = testutil::token_options{};
  auto payload = testutil::default_payload(options);
  payload.erase("sub");
  options.raw_payload = picojson::value(payload).serialize();

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "no usable subject");

  auto spaced = testutil::token_options{};
  spaced.subject = "serviceaccount prod";

  CHECK_THROWS_WITH(h.run(testutil::make_token(spaced)), "no usable subject");
}

TEST(rejects_out_of_range_time_claims) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  auto options = testutil::token_options{};
  options.raw_payload = R"JSON({"iss":"https://oidc.prod-eu.example.internal","aud":"agrd-postgres",
    "sub":"system:serviceaccount:prod:dnsbackend-service","iat":1,"exp":1e999})JSON";

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "not a well-formed JWT");
}

TEST(rejects_time_claims_outside_the_calendar_range) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  auto options = testutil::token_options{};
  options.raw_payload = R"JSON({"iss":"https://oidc.prod-eu.example.internal","aud":"agrd-postgres",
    "sub":"system:serviceaccount:prod:dnsbackend-service","iat":1,"exp":1e100})JSON";

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "outside the supported range");
}

TEST(rejects_time_claims_beyond_the_clock_range) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  const std::string prefix = R"JSON({"iss":"https://oidc.prod-eu.example.internal","aud":"agrd-postgres",)JSON"
                             R"JSON("sub":"system:serviceaccount:prod:dnsbackend-service","iat":1,)JSON";
  const auto beyond_latest = std::to_string(static_cast<long long>(latest_claim_time) + 1);
  const auto beyond_earliest = std::to_string(static_cast<long long>(earliest_claim_time) - 1);

  for (const auto& claim : {R"JSON("exp":)JSON" + beyond_latest, R"JSON("exp":)JSON" + beyond_earliest,
                            R"JSON("nbf":)JSON" + beyond_latest + R"JSON(,"exp":1,"iat":1)JSON"}) {
    auto options = testutil::token_options{};
    options.raw_payload = prefix + claim + "}";

    CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "outside the supported range");
  }
}

TEST(rejects_unsupported_and_unsigned_tokens) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  auto none = testutil::token_options{};
  none.raw_header = R"({"alg":"none","typ":"JWT"})";
  none.alg = "none";
  CHECK_THROWS_WITH(h.run(testutil::make_token(none)), "unsupported JWT algorithm \"none\"");

  auto hmac = testutil::token_options{};
  hmac.alg = "HS256";
  CHECK_THROWS_WITH(h.run(testutil::make_token(hmac)), "unsupported JWT algorithm \"HS256\"");

  auto missing_alg = testutil::token_options{};
  missing_alg.raw_header = R"({"typ":"JWT","kid":"key-a"})";
  CHECK_THROWS_WITH(h.run(testutil::make_token(missing_alg)), "no algorithm");

  CHECK_THROWS_WITH(h.run("not-a-jwt"), "not a well-formed JWT");
  CHECK_THROWS_WITH(h.run(std::string(20 * 1024, 'a')), "too large");
}

TEST(rejects_algorithm_confusion) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  // Header asks for ES256 but the key ID belongs to an RSA key.
  auto options = testutil::token_options{};
  options.alg = "ES256";
  options.kid = "key-a";
  options.private_key_pem = ec_key_pem;

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "no usable signing key");
}

TEST(accepts_ecdsa_tokens) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  auto options = testutil::token_options{};
  options.alg = "ES256";
  options.kid = "ec-key";
  options.private_key_pem = ec_key_pem;

  const auto result = h.run(testutil::make_token(options));
  CHECK_EQ(result.identity, std::string("prod-eu:system:serviceaccount:prod:dnsbackend-service"));
}

TEST(rejects_ambiguous_key_selection) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  auto options = testutil::token_options{};
  options.include_kid = false;

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "ambiguous signing key selection");
}

TEST(rotates_signing_keys_without_restart) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  const auto all_keys = testutil::fixture_keys();
  h.keys_by_issuer["prod-eu"] = {all_keys[0]};
  h.rotated_keys = {all_keys[0], all_keys[1]};
  h.refresh_allowed = true;

  auto options = testutil::token_options{};
  options.kid = "key-b";
  options.private_key_pem = rsa_key_b_pem;

  const auto result = h.run(testutil::make_token(options));
  CHECK_EQ(result.identity, std::string("prod-eu:system:serviceaccount:prod:dnsbackend-service"));
  CHECK_EQ(h.refresh_calls, 1);
  CHECK_EQ(h.load_calls, 1);
}

TEST(refresh_is_not_allowed_when_throttled) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  const auto all_keys = testutil::fixture_keys();
  h.keys_by_issuer["prod-eu"] = {all_keys[0]};
  h.rotated_keys = {all_keys[0], all_keys[1]};
  h.refresh_allowed = false;

  auto options = testutil::token_options{};
  options.kid = "key-b";
  options.private_key_pem = rsa_key_b_pem;

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "no usable signing key for kid \"key-b\"");
  CHECK_EQ(h.refresh_calls, 1);
  CHECK_EQ(h.load_calls, 1);
}

TEST(requires_kubernetes_identity_when_configured) {
  harness h;
  h.add(make_issuer("dev", "https://oidc.dev.example.internal", true)).trust_all();

  auto generic = testutil::token_options{};
  generic.issuer = "https://oidc.dev.example.internal";
  generic.subject = "alice@example.internal";
  generic.include_kube_claims = false;

  CHECK_THROWS_WITH(h.run(testutil::make_token(generic)), "not a Kubernetes ServiceAccount subject");
}

TEST(validates_kubernetes_claim_consistency) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  auto inconsistent = testutil::token_options{};
  inconsistent.kube_namespace = "other";

  CHECK_THROWS_WITH(h.run(testutil::make_token(inconsistent)), "token subject does not match the kubernetes.io claims");

  auto inconsistent_service_account = testutil::token_options{};
  inconsistent_service_account.kube_service_account = "other-service";

  CHECK_THROWS_WITH(h.run(testutil::make_token(inconsistent_service_account)),
                    "token subject does not match the kubernetes.io claims");

  auto non_service_account = testutil::token_options{};
  non_service_account.subject = "alice@example.internal";

  CHECK_THROWS_WITH(h.run(testutil::make_token(non_service_account)),
                    "not a ServiceAccount subject but kubernetes.io claims are present");

  auto malformed = testutil::token_options{};
  auto payload = testutil::default_payload(malformed);
  picojson::object kubernetes;
  kubernetes["namespace"] = picojson::value(std::string("prod"));
  payload["kubernetes.io"] = picojson::value(kubernetes);
  malformed.raw_payload = picojson::value(payload).serialize();

  CHECK_THROWS_WITH(h.run(testutil::make_token(malformed)), "malformed kubernetes.io claim");
}

TEST(keeps_identity_stable_across_token_and_pod_rotation) {
  harness h;
  h.add(make_issuer("prod-eu", "https://oidc.prod-eu.example.internal")).trust_all();

  const auto first = h.run(testutil::make_token({}));

  auto rotated = testutil::token_options{};
  rotated.issued_at = test_now + 10;
  rotated.expires_at = test_now + 700;

  auto payload = testutil::default_payload(rotated);
  picojson::object service_account;
  service_account["name"] = picojson::value(std::string("dnsbackend-service"));
  service_account["uid"] = picojson::value(std::string("replacement-uid"));

  picojson::object pod;
  pod["name"] = picojson::value(std::string("replacement-pod"));
  pod["uid"] = picojson::value(std::string("replacement-pod-uid"));

  picojson::object kubernetes;
  kubernetes["namespace"] = picojson::value(std::string("prod"));
  kubernetes["serviceaccount"] = picojson::value(service_account);
  kubernetes["pod"] = picojson::value(pod);
  payload["kubernetes.io"] = picojson::value(kubernetes);
  rotated.raw_payload = picojson::value(payload).serialize();

  const auto replaced = h.run(testutil::make_token(rotated), test_now + 20);

  CHECK_EQ(first.identity, replaced.identity);
}

TEST(resists_identity_delimiter_injection) {
  auto h = two_issuer_harness();

  auto injection = testutil::token_options{};
  injection.issuer = "https://oidc.prod-us.example.internal";
  injection.subject = "prod-eu:prod:dnsbackend-service";
  injection.include_kube_claims = false;

  const auto injected = h.run(testutil::make_token(injection));

  CHECK_EQ(injected.identity, std::string("prod-us:prod-eu:prod:dnsbackend-service"));
  CHECK(injected.identity != "prod-eu:prod:dnsbackend-service");
  CHECK(injected.identity != "prod-eu:system:serviceaccount:prod:dnsbackend-service");

  auto newline = testutil::token_options{};
  newline.subject = "system:serviceaccount:prod:evil\n2026-01-01 LOG: forged";

  CHECK_THROWS_WITH(h.run(testutil::make_token(newline)), "no usable subject");
}

TEST(rejects_tokens_from_other_audiences_that_share_a_key_id) {
  auto h = two_issuer_harness();
  h.only("dev");

  auto options = testutil::token_options{};
  options.issuer = "https://oidc.prod-eu.example.internal";
  options.audience = "vault";
  options.include_kube_claims = false;

  CHECK_THROWS_WITH(h.run(testutil::make_token(options)), "is not trusted by this authentication rule");
}
