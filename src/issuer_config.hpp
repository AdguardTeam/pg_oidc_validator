#pragma once

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// One explicitly trusted JWT issuer.
struct issuer_config {
  // Stable local identifier. Used to qualify authenticated identities and to
  // namespace caches, so it must be unique and must not contain ':'.
  std::string name;
  // Issuers that share a profile are trusted by the same pg_hba.conf rule.
  // Defaults to the issuer's name, which trusts exactly one issuer.
  std::string profile;
  // The exact value expected in the JWT `iss` claim.
  std::string issuer;
  // Explicit JWKS endpoint. When empty, OIDC discovery is used.
  std::string jwks_uri;
  // The token audience must contain at least one of these values.
  std::vector<std::string> audiences;
  // Require a Kubernetes ServiceAccount subject and consistent projected-token
  // claims.
  bool kubernetes = false;
  // Claims that compose the reported identity, in order. Empty means the `sub`
  // claim, which is the historical behavior. A Kubernetes issuer must use
  // `sub`; a non-Kubernetes issuer (Vault) can use the deterministic claims its
  // OIDC template publishes, for example ["cluster", "kubernetes_namespace",
  // "service"].
  std::vector<std::string> identity_claims;

  [[nodiscard]] bool needs_discovery() const { return jwks_uri.empty(); }
};

// Parses and validates pg_oidc_validator.issuers.
//
// The value is a JSON array of objects:
//   [{"name": "...", "issuer": "...", "jwks_uri": "...",
//     "audiences": ["..."], "kubernetes": true,
//     "identity_claims": ["cluster", "kubernetes_namespace", "service"]}]
//
// `jwks_uri`, `kubernetes` and `identity_claims` are optional. Errors are reported by exception
// and always name the offending entry, never token contents.
class issuer_registry {
 public:
  issuer_registry() = default;

  static issuer_registry parse(std::string_view json, bool allow_insecure_http);

  [[nodiscard]] bool empty() const { return issuers_.empty(); }
  [[nodiscard]] const std::vector<issuer_config>& all() const { return issuers_; }

  [[nodiscard]] const issuer_config* find_by_issuer(std::string_view issuer) const;

  // Resolves the pg_hba.conf `issuer` option, which must be the exact issuer URL
  // of a configured entry. Returns every issuer that shares that entry's profile.
  [[nodiscard]] std::vector<const issuer_config*> select_for_rule(std::string_view hba_issuer) const;

 private:
  std::vector<issuer_config> issuers_;
  std::unordered_map<std::string, size_t> by_issuer_;
};
