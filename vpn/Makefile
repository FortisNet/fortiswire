CXX ?= g++
CXXFLAGS ?= -O3 -std=c++20 -Wall -Wextra -Wpedantic -Werror -pthread
CPPFLAGS += -Iinclude -Ibench -Itests
OUT ?= build
HEADERS = $(wildcard fortiswire/include/fortiswire/*.hpp include/*.hpp bench/*.hpp tests/*.hpp)
TESTS = segmented unit single_pass scheduler compact aggregate receiver renew worker transport mobile stream stress
TESTS += peer_sources exit_policy agent_dns capacity
ifeq ($(shell uname -s),Linux)
TESTS += roaming handover accelerator accelerator_relay
endif
# The relay test imitates or fails these calls.
RELAY_CALLS = socket bind listen shutdown setsockopt getsockopt getpeername getsockname connect accept4 send recv pread
RELAY_CALLS += epoll_create1 epoll_ctl epoll_wait setrlimit setgroups setgid setuid
RELAY_WRAP = $(addprefix -Wl$(comma)--wrap=,$(RELAY_CALLS))
comma := ,
BENCHES = baseline batch crypto tunnel privacy memory scale churn dispatch queues segments
.PHONY: all check fuzz benchmarks
all: $(addprefix $(OUT)/,$(TESTS))
benchmarks: $(addprefix $(OUT)/,$(BENCHES))
$(OUT):
	mkdir -p $@
$(OUT)/unit $(OUT)/single_pass $(OUT)/scheduler $(OUT)/compact $(OUT)/policy $(OUT)/control $(OUT)/baseline $(OUT)/batch: LDLIBS =
$(OUT)/crypto: LDLIBS = -lcrypto
LDLIBS = -lssl -lcrypto
$(OUT)/%: tests/%.cpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(LDLIBS) -o $@
$(OUT)/%: bench/%.cpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(LDLIBS) -o $@
# Hardened variants of these calls have other names and would escape the wrapping.
RELAY_FLAGS = -U_FORTIFY_SOURCE
$(OUT)/accelerator_relay: LDLIBS += $(RELAY_WRAP)
$(OUT)/accelerator_relay: override CXXFLAGS += $(RELAY_FLAGS)
# Linux only. Fails unless the two tests run every line of the accelerator.
.PHONY: accelerator-coverage accelerator-sanitize
COVERAGE = -std=c++20 -O0 -g $(RELAY_FLAGS) -pthread --coverage -fprofile-update=atomic
accelerator-coverage: tests/accelerator.cpp tests/accelerator_relay.cpp $(HEADERS)
	rm -rf $(OUT)/coverage && mkdir -p $(OUT)/coverage
	$(CXX) $(CPPFLAGS) $(COVERAGE) tests/accelerator.cpp -lssl -lcrypto -o $(OUT)/coverage/accelerator
	$(CXX) $(CPPFLAGS) $(COVERAGE) tests/accelerator_relay.cpp $(RELAY_WRAP) -lssl -lcrypto -o $(OUT)/coverage/accelerator_relay
	sh tests/accelerator_coverage.sh $(OUT)/coverage
# The relay test again, with the address and undefined behaviour checks.
accelerator-sanitize: tests/accelerator_relay.cpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) -std=c++20 -O1 -g $(RELAY_FLAGS) -pthread -fsanitize=address,undefined -fno-sanitize-recover=all \
	  tests/accelerator_relay.cpp $(RELAY_WRAP) -lssl -lcrypto -o $(OUT)/accelerator_checked
	$(OUT)/accelerator_checked
ACCOUNT_PAGE ?= $(abspath ../../account-page)
.PHONY: check-admission
check-admission: $(OUT)/admission $(OUT)/fortis-link
	@set -eu; root="$(CURDIR)"; keys=$$(mktemp -d); trap 'rm -rf "$$keys"' EXIT; \
	  cd "$$keys"; sh "$$root/tests/credentials.sh"; \
	  (cd "$(ACCOUNT_PAGE)" && node_modules/.bin/tsx tools/admission-fixture.ts "$$keys/client.pem" --dual) > ticket; \
	  FORTIS_TEST_LINK="$(abspath $(OUT))/fortis-link" "$(abspath $(OUT))/admission" --dual < ticket

check: all $(OUT)/fortisauth $(OUT)/admission
	$(OUT)/fortisauth < tests/fortisauth.fixture
	@set -eu; root="$(CURDIR)"; keys=$$(mktemp -d); trap 'rm -rf "$$keys"' EXIT; \
	  cd "$$keys"; sh "$$root/tests/credentials.sh"; \
	  for test in $(TESTS); do "$(abspath $(OUT))/$$test"; done

FUZZ_CXX ?= clang++-18
fuzz: | $(OUT)
	mkdir -p $(OUT)/corpus
	$(FUZZ_CXX) $(CPPFLAGS) -std=c++20 -O1 -DSEED tests/fuzz.cpp -o $(OUT)/seed
	$(OUT)/seed > $(OUT)/corpus/aggregate
	$(FUZZ_CXX) $(CPPFLAGS) -std=c++20 -O1 -g -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all tests/fuzz.cpp -o $(OUT)/fuzz
	$(OUT)/fuzz -runs=100000 -seed=441 -max_len=2048 -artifact_prefix=$(OUT)/ $(OUT)/corpus

.PHONY: fortiswire
fortiswire: $(OUT)/fortiswire
# The fixed-route binary does not implement the pool control extension.
# Supervised fixed-route sessions prefer AEGIS on capable machines. The
# managed exit and shared listener have different record and routing APIs.
ifneq ($(AEGIS_DIR),)
# Only managed internet exits use the 1.3 listener. Other test profiles
# retain their original protocol. OPENSSL_API_COMPAT preserves X.509 helpers.
NATIVE := $(OUT)/fortis-link $(OUT)/fortiswired $(OUT)/native13 $(OUT)/native-roaming
ifneq ($(AGENT_LOOPBACK),1)
NATIVE += $(OUT)/fortiswire-agent
endif
$(NATIVE): override CPPFLAGS += -Iinclude -DFW_NATIVE_DTLS13 -DOPENSSL_API_COMPAT=30500
$(OUT)/native13 $(OUT)/native-roaming: override CPPFLAGS += -DFW_AEGIS_MANAGED -I$(AEGIS_DIR)/src/include
$(OUT)/native13 $(OUT)/native-roaming: override LDLIBS += $(OUT)/libaegis.a
$(OUT)/native13 $(OUT)/native-roaming: $(OUT)/libaegis.a
$(OUT)/native-roaming: tests/roaming.cpp $(HEADERS) | $(OUT)
	$(CXX) -Iinclude $(CPPFLAGS) $(CXXFLAGS) $< $(LDLIBS) -o $@
.PHONY: check-native
check-native: $(OUT)/native13 $(OUT)/native-roaming
	@set -eu; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; cd "$$tmp"; \
	  sh "$(abspath tests/credentials.sh)"; "$(abspath $(OUT))/native13"; "$(abspath $(OUT))/native-roaming"
AEGIS_SRC := $(wildcard $(AEGIS_DIR)/src/aegis*/*.c $(AEGIS_DIR)/src/common/*.c)
$(OUT)/libaegis.a: $(AEGIS_SRC) $(wildcard $(AEGIS_DIR)/src/*/*.h) | $(OUT)
	mkdir -p $(OUT)/aegis-objects
	cd $(OUT)/aegis-objects && $(CC) -O3 -I$(abspath $(AEGIS_DIR))/src/include -c $(abspath $(AEGIS_SRC))
	$(AR) rcs $@ $(OUT)/aegis-objects/*.o
$(OUT)/fortiswire-agent $(OUT)/agent_gateway: $(OUT)/libaegis.a
$(OUT)/fortiswire-agent $(OUT)/agent_gateway: override CPPFLAGS += -I$(AEGIS_DIR)/src/include
$(OUT)/fortiswire-agent $(OUT)/agent_gateway: override LDLIBS += $(OUT)/libaegis.a
ifeq ($(AGENT_LOOPBACK),1)
$(OUT)/fortiswire-agent: override CPPFLAGS += -DFW_AEGIS_LOOPBACK -DFW_REQUIRE_AEGIS
else
$(OUT)/fortiswire-agent: override CPPFLAGS += -DFW_AEGIS_MANAGED
endif
$(OUT)/agent_gateway: override CPPFLAGS += -DFW_AEGIS_LOOPBACK -DFW_REQUIRE_AEGIS
$(OUT)/fortis-link: $(OUT)/libaegis.a
$(OUT)/fortis-link: override CPPFLAGS += -DFW_AEGIS_MANAGED -I$(AEGIS_DIR)/src/include
$(OUT)/fortis-link: override LDLIBS += $(OUT)/libaegis.a
$(OUT)/fortiswired: $(OUT)/libaegis.a
$(OUT)/fortiswired: override CPPFLAGS += -DFW_AEGIS_MANAGED -DFW_KERNEL_GATEWAY -I$(AEGIS_DIR)/src/include
$(OUT)/fortiswired: override LDLIBS += $(OUT)/libaegis.a
# Linux only. Forced descriptor and adapter pressure against the managed
# gateway association, with a local socket in place of the kernel session.
# Run the binary from a directory of disposable tests/credentials.sh output.
$(OUT)/pressure: $(OUT)/libaegis.a
$(OUT)/pressure: override CPPFLAGS += -DFW_AEGIS_MANAGED -DFW_KERNEL_GATEWAY -DFW_PATH_COUNTERS -DFW_GATEWAY_FIXTURE -I$(AEGIS_DIR)/src/include
$(OUT)/pressure: override LDLIBS += $(OUT)/libaegis.a
# Plan phase 7. The gateway's user code for a cache simulator, same fixture.
$(OUT)/gateway_cache: $(OUT)/libaegis.a
$(OUT)/gateway_cache: override CPPFLAGS += -DFW_AEGIS_MANAGED -DFW_KERNEL_GATEWAY -DFW_GATEWAY_FIXTURE -DFW_PATH_COUNTERS -I$(AEGIS_DIR)/src/include
$(OUT)/gateway_cache: override LDLIBS += $(OUT)/libaegis.a
$(OUT)/fortiswire: $(OUT)/libaegis.a
$(OUT)/fortiswire: override CPPFLAGS += -I$(AEGIS_DIR)/src/include
$(OUT)/fortiswire: override LDLIBS += $(OUT)/libaegis.a
else
$(OUT)/fortiswire: override LDLIBS += -laegis
endif
$(OUT)/fortiswire: override CPPFLAGS += -DFORTISWIRE_FIXED_PROFILES -DFW_AEGIS_LOOPBACK
$(OUT)/fortiswire: src/fortiswire.cpp $(wildcard fortiswire/include/fortiswire/*.hpp include/*.hpp) | $(OUT)
	$(CXX) -Iinclude $(CPPFLAGS) $(CXXFLAGS) src/fortiswire.cpp $(LDLIBS) -o $@

.PHONY: fortis-link
fortis-link: $(OUT)/fortis-link
$(OUT)/fortis-link: src/link.cpp $(HEADERS) | $(OUT)
	$(CXX) -Iinclude $(CPPFLAGS) $(CXXFLAGS) $< $(LDLIBS) -o $@

.PHONY: fortiswired
ifneq ($(FORTISAUTH_DEVICE_LIB),)
FORTISAUTH_DIR ?= ../../fortisauth
$(OUT)/fortiswired $(OUT)/admission $(OUT)/fortisauth: override CPPFLAGS += -DFW_SQISIGN_DEVICE -I$(FORTISAUTH_DIR)/include
$(OUT)/fortiswired $(OUT)/admission $(OUT)/fortisauth: override LDLIBS += $(FORTISAUTH_DEVICE_LIB)
endif
fortiswired: $(OUT)/fortiswired
$(OUT)/fortiswired: src/fortiswired.cpp $(HEADERS) $(FORTISAUTH_DEVICE_LIB) | $(OUT)
	$(CXX) -Iinclude $(CPPFLAGS) $(CXXFLAGS) $< $(LDLIBS) -o $@

# Linux only. Run the isolation helper inside a dedicated network namespace.
.PHONY: agent
AGENT_SDK ?= ../../fortisauth/include
agent: $(OUT)/fortiswire-agent $(OUT)/fortiswire-isolate
$(OUT)/fortiswire-agent: agent/controller.cpp agent/health.hpp agent/transport.hpp agent/products.hpp agent/dns.hpp agent/renewal.hpp agent/meter.hpp $(HEADERS) $(AGENT_SDK)/fortisauth/agent*.hpp | $(OUT)
	$(CXX) $(CPPFLAGS) -I$(AGENT_SDK) $(CXXFLAGS) -std=c++23 agent/controller.cpp $(LDLIBS) -o $@
$(OUT)/agent_meter: tests/agent_meter.cpp agent/health.hpp agent/dns.hpp agent/meter.hpp $(AGENT_SDK)/fortisauth/agent*.hpp | $(OUT)
	$(CXX) $(CPPFLAGS) -I$(AGENT_SDK) $(CXXFLAGS) -std=c++23 $< $(LDLIBS) -o $@
$(OUT)/fortiswire-isolate: agent/isolate.cpp agent/dns.hpp | $(OUT)
	$(CXX) $(CXXFLAGS) -std=c++23 $< -o $@
