#include <string>

#include "issuer_config.hpp"
#include "test_framework.hpp"

namespace {

constexpr const char* valid_config = R"JSON([
  {"name":"prod-eu","issuer":"https://oidc.prod-eu.example.internal","profile":"workloads",
   "jwks_uri":"https://oidc.prod-eu.example.internal/openid/v1/jwks","audiences":["agrd-postgres"]},
  {"name":"prod-us","issuer":"https://oidc.prod-us.example.internal","profile":"workloads",
   "jwks_uri":"https://oidc.prod-us.example.internal/openid/v1/jwks","audiences":["agrd-postgres","other"]},
  {"name":"dev","issuer":"https://oidc.dev.example.internal","audiences":["agrd-postgres"],"kubernetes":true}
])JSON";

issuer_registry parse(const char* json, bool allow_insecure_http = false) {
  return issuer_registry::parse(json, allow_insecure_http);
}

}  // namespace

TEST(parses_minimal_configuration) {
  const auto registry = parse(valid_config);

  CHECK(!registry.empty());
  CHECK_EQ(registry.all().size(), static_cast<size_t>(3));
  CHECK_EQ(registry.all()[0].name, std::string("prod-eu"));
  CHECK_EQ(registry.all()[0].issuer, std::string("https://oidc.prod-eu.example.internal"));
  CHECK_EQ(registry.all()[0].audiences.size(), static_cast<size_t>(1));
  CHECK(!registry.all()[0].kubernetes);
  CHECK(registry.all()[2].kubernetes);
  CHECK(registry.all()[2].needs_discovery());
  CHECK(!registry.all()[0].needs_discovery());
}

TEST(parses_identity_claims) {
  const auto registry = parse(R"JSON([
    {"name":"vault","issuer":"https://vault.test/v1/identity/oidc","audiences":["agrd-postgres"],
     "identity_claims":["cluster","kubernetes_namespace","service"]}
  ])JSON");

  CHECK_EQ(registry.all()[0].identity_claims.size(), static_cast<size_t>(3));
  CHECK_EQ(registry.all()[0].identity_claims.front(), std::string("cluster"));
  CHECK_EQ(registry.all()[0].identity_claims.back(), std::string("service"));
}

TEST(rejects_invalid_identity_claims) {
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"vault","issuer":"https://v.example","audiences":["a"],
    "identity_claims":[]}])JSON"),
                    "must not be empty");
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"vault","issuer":"https://v.example","audiences":["a"],
    "identity_claims":"cluster"}])JSON"),
                    "must be an array of strings");
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"vault","issuer":"https://v.example","audiences":["a"],
    "identity_claims":["cluster","cluster"]}])JSON"),
                    "listed more than once");
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"vault","issuer":"https://v.example","audiences":["a"],
    "identity_claims":["bad claim"]}])JSON"),
                    "identity claim must be");
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"vault","issuer":"https://v.example","audiences":["a"],
    "kubernetes":true,"identity_claims":["cluster"]}])JSON"),
                    "must use the \"sub\" identity claim");
}

TEST(accepts_kubernetes_with_the_sub_identity_claim) {
  const auto registry = parse(R"JSON([{"name":"dev","issuer":"https://d.example","audiences":["a"],
    "kubernetes":true,"identity_claims":["sub"]}])JSON");

  CHECK_EQ(registry.all()[0].identity_claims.front(), std::string("sub"));
}

TEST(rejects_invalid_json_and_shapes) {
  CHECK_THROWS_WITH(parse("not json"), "not valid JSON");
  CHECK_THROWS_WITH(parse("{}"), "must be a JSON array");
  CHECK_THROWS_WITH(parse("[]"), "at least one issuer");
  CHECK_THROWS_WITH(parse(R"JSON([1])JSON"), "must be a JSON object");
}

TEST(rejects_duplicate_names) {
  CHECK_THROWS_WITH(parse(R"JSON([
    {"name":"a","issuer":"https://a.example","jwks_uri":"https://a.example/jwks","audiences":["x"]},
    {"name":"a","issuer":"https://b.example","jwks_uri":"https://b.example/jwks","audiences":["x"]}
  ])JSON"),
                    "duplicate name");
}

TEST(rejects_duplicate_issuers) {
  CHECK_THROWS_WITH(parse(R"JSON([
    {"name":"a","issuer":"https://same.example","jwks_uri":"https://same.example/jwks","audiences":["x"]},
    {"name":"b","issuer":"https://same.example","jwks_uri":"https://same.example/jwks2","audiences":["x"]}
  ])JSON"),
                    "duplicate issuer");
}

TEST(rejects_ambiguous_names) {
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"prod:eu","issuer":"https://a.example","jwks_uri":"https://a.example/j",
    "audiences":["x"]}])JSON"),
                    "name must be");
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"","issuer":"https://a.example","jwks_uri":"https://a.example/j",
    "audiences":["x"]}])JSON"),
                    "name must be");
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"-leading","issuer":"https://a.example","jwks_uri":"https://a.example/j",
    "audiences":["x"]}])JSON"),
                    "name must be");
}

TEST(rejects_unknown_and_missing_fields) {
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"a","issuer":"https://a.example","jwks_uri":"https://a.example/j",
    "audiences":["x"],"audiance":["y"]}])JSON"),
                    "unknown field \"audiance\"");
  CHECK_THROWS_WITH(parse(R"JSON([{"issuer":"https://a.example","jwks_uri":"https://a.example/j",
    "audiences":["x"]}])JSON"),
                    "required field \"name\"");
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"a","issuer":"https://a.example","jwks_uri":"https://a.example/j"}])JSON"),
                    "required field \"audiences\"");
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"a","issuer":"https://a.example","jwks_uri":"1","audiences":["x"],
    "kubernetes":"yes"}])JSON"),
                    "must be an https");
}

TEST(rejects_empty_or_invalid_audiences) {
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"a","issuer":"https://a.example","jwks_uri":"https://a.example/j",
    "audiences":[]}])JSON"),
                    "audiences must contain");
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"a","issuer":"https://a.example","jwks_uri":"https://a.example/j",
    "audiences":[1]}])JSON"),
                    "array of strings");
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"a","issuer":"https://a.example","jwks_uri":"https://a.example/j",
    "audiences":["with space"]}])JSON"),
                    "audience must be");
}

TEST(enforces_transport_policy_for_jwks) {
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"a","issuer":"https://a.example","jwks_uri":"http://a.example/j",
    "audiences":["x"]}])JSON"),
                    "plain HTTP");
  CHECK_NOTHROW(parse(R"JSON([{"name":"a","issuer":"https://a.example","jwks_uri":"http://a.example/j",
    "audiences":["x"]}])JSON",
                      true));
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"a","issuer":"https://a.example","jwks_uri":"ftp://a.example/j",
    "audiences":["x"]}])JSON"),
                    "must be an https://, file:// or absolute path URL");
  CHECK_NOTHROW(parse(R"JSON([{"name":"a","issuer":"https://a.example","jwks_uri":"file:///etc/jwks.json",
    "audiences":["x"]}])JSON"));
  CHECK_NOTHROW(parse(R"JSON([{"name":"a","issuer":"https://a.example","jwks_uri":"/etc/pg/jwks.json",
    "audiences":["x"]}])JSON"));
}

TEST(requires_jwks_uri_for_non_http_issuers) {
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"a","issuer":"urn:example:issuer","audiences":["x"]}])JSON"),
                    "jwks_uri is required");
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"a","issuer":"http://a.example","audiences":["x"]}])JSON"),
                    "allow_insecure_http");
  CHECK_NOTHROW(parse(R"JSON([{"name":"a","issuer":"http://a.example","audiences":["x"]}])JSON", true));
}

TEST(selects_every_issuer_in_the_profile) {
  const auto registry = parse(valid_config);

  const auto workloads = registry.select_for_rule("https://oidc.prod-eu.example.internal");
  CHECK_EQ(workloads.size(), static_cast<size_t>(2));
  CHECK_EQ(workloads[0]->name, std::string("prod-eu"));
  CHECK_EQ(workloads[1]->name, std::string("prod-us"));

  const auto dev = registry.select_for_rule("https://oidc.dev.example.internal");
  CHECK_EQ(dev.size(), static_cast<size_t>(1));
  CHECK_EQ(dev[0]->name, std::string("dev"));

  CHECK_THROWS_WITH(registry.select_for_rule("https://unknown.example.internal"), "is not configured");
  CHECK_THROWS_WITH(registry.select_for_rule(""), "is not configured");
  CHECK_THROWS_WITH(registry.select_for_rule("*"), "is not configured");
}

TEST(defaults_profile_to_the_issuer_name) {
  const auto registry = parse(R"JSON([
    {"name":"a","issuer":"https://a.example","jwks_uri":"https://a.example/jwks","audiences":["x"]},
    {"name":"b","issuer":"https://b.example","jwks_uri":"https://b.example/jwks","audiences":["x"]}
  ])JSON");

  CHECK_EQ(registry.all()[0].profile, std::string("a"));
  CHECK_EQ(registry.select_for_rule("https://a.example").size(), static_cast<size_t>(1));
  CHECK_EQ(registry.select_for_rule("https://b.example").size(), static_cast<size_t>(1));
}

TEST(rejects_invalid_profiles) {
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"a","issuer":"https://a.example","jwks_uri":"https://a.example/j",
    "audiences":["x"],"profile":"bad profile"}])JSON"),
                    "profile must be");
  CHECK_THROWS_WITH(parse(R"JSON([{"name":"a","issuer":"https://a.example","jwks_uri":"https://a.example/j",
    "audiences":["x"],"profile":1}])JSON"),
                    "must be a string");
}

TEST(finds_issuers_exactly) {
  const auto registry = parse(valid_config);

  CHECK(registry.find_by_issuer("https://oidc.prod-eu.example.internal") != nullptr);
  CHECK(registry.find_by_issuer("https://oidc.prod-eu.example.internal/") == nullptr);
  CHECK(registry.find_by_issuer("https://OIDC.prod-eu.example.internal") == nullptr);
  CHECK_EQ(registry.find_by_issuer("https://oidc.prod-us.example.internal")->name, std::string("prod-us"));
}
