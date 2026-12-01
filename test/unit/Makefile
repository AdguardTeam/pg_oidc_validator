PG_CONFIG ?= pg_config
CXX ?= g++
CXXFLAGS ?= -O2 -g
SANITIZE ?=

PG_INCLUDES := -I$(shell $(PG_CONFIG) --includedir-server) -I$(shell $(PG_CONFIG) --includedir)
PROJECT_INCLUDES := -I../../src -I../../jwt-cpp/include
WARNINGS := -Wall -Wextra -Wno-unused-parameter

SOURCES := jwk_test.cpp ../../src/jwk.cpp
HEADERS := ../../src/jwk.hpp

all: run

jwk_test: $(SOURCES) $(HEADERS)
	$(CXX) -std=c++23 -D_GNU_SOURCE $(WARNINGS) $(CXXFLAGS) $(SANITIZE) \
		$(PG_INCLUDES) $(PROJECT_INCLUDES) \
		-o $@ $(SOURCES) $(SANITIZE) -lssl -lcrypto

run: jwk_test
	./jwk_test

.PHONY: all run clean
clean:
	rm -f jwk_test
