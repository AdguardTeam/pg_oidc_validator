#pragma once

#include <jwt-cpp/jwt.h>

#include <string>

#if __has_include(<flat_set>)
#include <flat_set>
using scopes_t = std::flat_set<std::string>;
#else
#include <set>
using scopes_t = std::set<std::string>;
#endif

using jwt_verifier = jwt::verifier<jwt::default_clock, jwt::traits::kazuho_picojson>;
using decoded_jwt_t = jwt::decoded_jwt<jwt::traits::kazuho_picojson>;
