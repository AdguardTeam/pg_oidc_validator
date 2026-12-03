MODULE_big = pg_oidc_validator
PGFILEDESC = "pg_oidc_validator - OAuth token validation for PostgreSQL"

OBJS = \
	src/pg_oidc_validator.o \
	src/http_client.o \
	src/jwk.o \
	src/jwk_verify.o \
	src/jwks_store.o \
	src/issuer_config.o \
	src/url_scheme.o \
	src/workload_auth.o

# Local builds only; ci/build.sh overrides this with the release version.
PG_OIDC_VALIDATOR_VERSION ?= 1.1.0-adg.3

PG_CPPFLAGS = -Ijwt-cpp/include -std=c++23 -DPICOJSON_USE_INT64 \
	-DPG_OIDC_VALIDATOR_VERSION=\"$(PG_OIDC_VALIDATOR_VERSION)\"

USE_PGXS ?= 0

ifeq ($(USE_PGXS), 1)
PG_CONFIG ?= pg_config
PGXS := $(shell $(PG_CONFIG) --pgxs)
include $(PGXS)
else
subdir = contrib/pg_oidc_validator
top_builddir = ../..
include $(top_builddir)/src/Makefile.global
include $(top_srcdir)/contrib/contrib-global.mk
endif

SHLIB_LINK += -lcurl -lssl -lcrypto \
	-Wl,--version-script=$(CURDIR)/src/pg_oidc_validator.map \
	$(EXTRA_SHLIB_LINK)
ifdef USE_LIBCXX
SHLIB_LINK += -Wl,-Bstatic -lc++ -lc++abi -Wl,-Bdynamic
else
SHLIB_LINK += -static-libstdc++
endif

%.o: %.cpp
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) $(PG_CPPFLAGS) -MMD -MP -c -o $@ $<

# Header dependencies, so that a changed header rebuilds every object that uses it.
-include $(OBJS:.o=.d)

oauth_conn_test: src/oauth_conn_test.o
	$(CXX) -o $@ $< -L$(libdir) -lpq

src/oauth_conn_test.o: src/oauth_conn_test.cpp
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -I$(includedir) -std=c++23 -c -o $@ $<

.PHONY: unit-tests

unit-tests:
	$(MAKE) -C test/unit PG_CONFIG="$(or $(PG_CONFIG),pg_config)" check
