# Host unit tests for mb_core and the data port (no Pico SDK needed): make -C tests/host
CC ?= cc
ROOT := ../..
CFLAGS ?= -std=c11 -O1 -g -Wall -Wextra -Wno-unused-parameter
SRC := test_mb_core.c stubs.c $(ROOT)/mb_core/src/mb_core.c $(ROOT)/mb_core/src/via6522.c \
       $(ROOT)/mb_core/src/ssi263.c $(ROOT)/mb_core/src/ssi263_synth.c $(ROOT)/mb_core/src/ayumi.c

DP_SRC := test_dataport.c $(ROOT)/dataport/dataport.c $(ROOT)/dataport/clipdec.c
DPNET_SRC := test_dp_net.c $(ROOT)/dataport/dp_net.c $(ROOT)/dataport/dataport.c $(ROOT)/dataport/clipdec.c

# The replay test uses the real AY synthesis (ay_audio.c) in place of stubs.c's stand-in. Its output
# is compared bit for bit, so floating point must not be contracted into fused multiply-adds, which
# some compilers do by default on some targets (the results would differ by a bit here and there).
REPLAY_SRC := test_replay.c $(ROOT)/mb_core/src/mb_core.c $(ROOT)/mb_core/src/via6522.c \
       $(ROOT)/mb_core/src/ssi263.c $(ROOT)/mb_core/src/ssi263_synth.c $(ROOT)/mb_core/src/ayumi.c \
       $(ROOT)/mb_core/src/ay_audio.c
REPLAY_FLAGS := -ffp-contract=off

# Where the test programs go (the coverage gate builds its own set elsewhere)
B := .
TESTS := test_mb_core test_mb_core_wifi test_mb_core_clear test_dataport test_dp_net test_wifi_config test_ota test_replay

test: $(addprefix $(B)/,$(TESTS))
	$(B)/test_mb_core
	$(B)/test_mb_core_wifi
	$(B)/test_mb_core_clear
	$(B)/test_dataport
	$(B)/test_dp_net
	$(B)/test_wifi_config
	$(B)/test_ota
	$(B)/test_replay ../replay

$(B)/test_mb_core: $(SRC) stubs.h $(wildcard $(ROOT)/mb_core/include/*.h)
	$(CC) $(CFLAGS) -I$(ROOT)/mb_core/include -I$(ROOT)/mb_core/src -o $@ $(SRC) -lm

# The same tests on the Wi-Fi build's Core 1 steps (mb_core_timeout_irq)
$(B)/test_mb_core_wifi: $(SRC) stubs.h $(wildcard $(ROOT)/mb_core/include/*.h)
	$(CC) $(CFLAGS) -DA2PICOMB_WIFI=1 -I$(ROOT)/mb_core/include -I$(ROOT)/mb_core/src -o $@ $(SRC) -lm

# And with the clearer speech (A2PICOMB_CLEAR_SPEECH)
$(B)/test_mb_core_clear: $(SRC) stubs.h $(wildcard $(ROOT)/mb_core/include/*.h)
	$(CC) $(CFLAGS) -DA2PICOMB_CLEAR_SPEECH=1 -I$(ROOT)/mb_core/include -I$(ROOT)/mb_core/src -o $@ $(SRC) -lm

# The data port, with stand-ins for the a2pico library and the Pico SDK headers it includes.
$(B)/test_dataport: $(DP_SRC) $(wildcard $(ROOT)/dataport/*.h) $(wildcard dp_stubs/*.h dp_stubs/*/*.h)
	$(CC) $(CFLAGS) -Idp_stubs -I$(ROOT)/dataport -DDP_TEST_HOOK=dp_test_hook -DA2PICOMB_RELEASE='"1.2-test"' -o $@ $(DP_SRC)

# The same data port built for Wi-Fi, with the network protocol
$(B)/test_dp_net: $(DPNET_SRC) $(wildcard $(ROOT)/dataport/*.h) $(wildcard dp_stubs/*.h dp_stubs/*/*.h)
	$(CC) $(CFLAGS) -Idp_stubs -I$(ROOT)/dataport -DA2PICOMB_WIFI=1 -DDP_TEST_HOOK=dp_test_hook -o $@ $(DPNET_SRC)

# The Wi-Fi network's commands and record
$(B)/test_wifi_config: test_wifi_config.c $(ROOT)/infra/net/wifi_config.c $(ROOT)/infra/net/wifi_config.h
	$(CC) $(CFLAGS) -I$(ROOT)/infra/net -o $@ test_wifi_config.c $(ROOT)/infra/net/wifi_config.c

# A firmware over the network into the slot not in use
$(B)/test_ota: test_ota.c $(filter-out test_dp_net.c,$(DPNET_SRC)) $(wildcard $(ROOT)/infra/ota/*) $(wildcard $(ROOT)/dataport/*.h)
	$(CC) $(CFLAGS) -Idp_stubs -I$(ROOT)/dataport -I$(ROOT)/infra/ota -I$(ROOT)/third_party/monocypher -DA2PICOMB_WIFI=1 -DA2PICOMB_OTA=1 -DPICO_CRT0_VERSION_MINOR=300 -DDP_TEST_HOOK=dp_test_hook -o $@ \
		test_ota.c $(filter-out test_dp_net.c,$(DPNET_SRC)) $(ROOT)/infra/ota/ota_update.c $(ROOT)/third_party/monocypher/monocypher.c $(ROOT)/third_party/monocypher/monocypher-ed25519.c

$(B)/test_replay: $(REPLAY_SRC) $(wildcard $(ROOT)/mb_core/include/*.h) replay_stubs/pico/stdlib.h
	$(CC) $(CFLAGS) $(REPLAY_FLAGS) -Ireplay_stubs -I$(ROOT)/mb_core/include -I$(ROOT)/mb_core/src -o $@ $(REPLAY_SRC) -lm

# Everything `test` runs, built for gcov in a directory of its own, then the coverage gate (coverage.py).
# Unoptimised, so that every line keeps its own count.
# GCC leaves out an inline function that nothing calls, and its lines with it: -fkeep-inline-functions keeps
# it, but not one with the always_inline attribute, so that is turned into a harmless one (both spellings: glibc has one too).
COV := build-coverage
COVERAGE_FLAGS := -std=c11 -O0 -fkeep-inline-functions -Dalways_inline=unused -D__always_inline__=__unused__ -g --coverage

coverage:
	rm -rf $(COV) && mkdir $(COV)
	$(MAKE) test B=$(COV) CFLAGS="$(COVERAGE_FLAGS)"
	python3 coverage.py $(COV)

clean:
	rm -f $(TESTS)
	rm -rf $(COV)

.PHONY: test coverage clean
