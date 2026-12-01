#pragma once

// jwt-cpp includes picojson without PICOJSON_USE_INT64. All translation units
// that touch picojson must agree on the flag, so the build defines it globally
// (PG_CPPFLAGS / cpp_args) and this header only documents the dependency.
#include <picojson/picojson.h>
