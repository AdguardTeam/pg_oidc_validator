libcurl = dependency('libcurl')

add_languages('cpp')

args_update = {
  'dependencies': contrib_mod_args.get('dependencies') + [libcurl],
  'cpp_args': contrib_mod_args.get('cpp_args') + ['-std=c++23', '-DPICOJSON_USE_INT64'],
}

mod_args = contrib_mod_args + args_update

pg_oidc_validator_sources = files(
  'src/pg_oidc_validator.cpp',
  'src/http_client.cpp',
  'src/issuer_config.cpp',
  'src/jwk.cpp',
  'src/jwk_verify.cpp',
  'src/jwks_store.cpp',
  'src/url_scheme.cpp',
  'src/workload_auth.cpp',
)

pg_oidc_validator = shared_module('pg_oidc_validator',
  pg_oidc_validator_sources,
  kwargs: mod_args,
  include_directories: ['jwt-cpp/include/'],
)

contrib_targets += pg_oidc_validator
