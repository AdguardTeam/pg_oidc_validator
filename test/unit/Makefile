# Unit tests for the parts of pg_oidc_validator that do not need a running server.
#
# These tests link the pure C++ translation units only; nothing from the
# PostgreSQL backend is required.

CXX ?= g++
CXXFLAGS ?= -std=c++23 -O1 -g -Wall -Wextra -Werror
CPPFLAGS += -I../../src -I../../jwt-cpp/include -DPICOJSON_USE_INT64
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

.PHONY: all clean check

all: $(BINARY)

$(BINARY): $(SOURCES) $(wildcard *.hpp ../../src/*.hpp)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -o $@ $(SOURCES) $(LDLIBS)

check: $(BINARY)
	./$(BINARY)

clean:
	rm -f $(BINARY)
