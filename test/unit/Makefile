# Unit tests for the parts of pg_oidc_validator that do not need a running server.
#
# Two binaries are built:
#   pg_oidc_validator_unit_tests  configuration, JWKS, claim and cache helpers
#   jwk_test                      JWK parsing, key selection and scopes
#
# The first links pure C++ translation units only. The second needs the
# PostgreSQL server headers because src/jwk.cpp includes postgres.h.

PG_CONFIG ?= pg_config
CXX ?= g++
CXXFLAGS ?= -std=c++23 -O1 -g -Wall -Wextra -Werror
SANITIZE ?=

PG_INCLUDES := -I$(shell $(PG_CONFIG) --includedir-server) -I$(shell $(PG_CONFIG) --includedir)
PROJECT_INCLUDES := -I../../src -I../../jwt-cpp/include -DPICOJSON_USE_INT64
LDLIBS += -lssl -lcrypto

SOURCES = \
	test_main.cpp \
	test_issuer_config.cpp \
	test_jwk_verify.cpp \
	test_log_utils.cpp \
	test_workload_auth.cpp \
	../../src/issuer_config.cpp \
	../../src/jwk_verify.cpp \
	../../src/url_scheme.cpp \
	../../src/workload_auth.cpp

BINARY = pg_oidc_validator_unit_tests

JWK_SOURCES = jwk_test.cpp ../../src/jwk.cpp
JWK_BINARY = jwk_test

.PHONY: all clean check run

all: $(BINARY) $(JWK_BINARY)

$(BINARY): $(SOURCES) $(wildcard *.hpp ../../src/*.hpp)
	$(CXX) -std=c++23 $(PROJECT_INCLUDES) $(CXXFLAGS) $(SANITIZE) -o $@ $(SOURCES) $(SANITIZE) $(LDLIBS)

$(JWK_BINARY): $(JWK_SOURCES) $(wildcard *.hpp ../../src/*.hpp)
	$(CXX) -std=c++23 -D_GNU_SOURCE $(PG_INCLUDES) $(PROJECT_INCLUDES) $(CXXFLAGS) -Wno-unused-function $(SANITIZE) \
		-o $@ $(JWK_SOURCES) $(SANITIZE) $(LDLIBS)

check: $(BINARY) $(JWK_BINARY)
	./$(BINARY)
	./$(JWK_BINARY)

run: check

clean:
	rm -f $(BINARY) $(JWK_BINARY)
