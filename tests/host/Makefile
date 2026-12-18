# Host unit tests for mb_core and the data port (no Pico SDK needed): make -C tests/host
CC ?= cc
ROOT := ../..
CFLAGS ?= -std=c11 -O1 -g -Wall -Wextra -Wno-unused-parameter
SRC := test_mb_core.c stubs.c $(ROOT)/mb_core/src/mb_core.c $(ROOT)/mb_core/src/via6522.c \
       $(ROOT)/mb_core/src/ssi263.c $(ROOT)/mb_core/src/ssi263_synth.c $(ROOT)/mb_core/src/ayumi.c

DP_SRC := test_dataport.c $(ROOT)/dataport/dataport.c $(ROOT)/dataport/clipdec.c

# The replay test uses the real AY synthesis (ay_audio.c) in place of stubs.c's stand-in. Its output
# is compared bit for bit, so floating point must not be contracted into fused multiply-adds, which
# some compilers do by default on some targets (the results would differ by a bit here and there).
REPLAY_SRC := test_replay.c $(ROOT)/mb_core/src/mb_core.c $(ROOT)/mb_core/src/via6522.c \
       $(ROOT)/mb_core/src/ssi263.c $(ROOT)/mb_core/src/ssi263_synth.c $(ROOT)/mb_core/src/ayumi.c \
       $(ROOT)/mb_core/src/ay_audio.c
REPLAY_FLAGS := -ffp-contract=off

test: test_mb_core test_dataport test_replay
	./test_mb_core
	./test_dataport
	./test_replay ../replay

test_mb_core: $(SRC) stubs.h $(wildcard $(ROOT)/mb_core/include/*.h)
	$(CC) $(CFLAGS) -I$(ROOT)/mb_core/include -I$(ROOT)/mb_core/src -o $@ $(SRC) -lm

# The data port, with stand-ins for the a2pico library and the Pico SDK headers it includes.
test_dataport: $(DP_SRC) $(wildcard $(ROOT)/dataport/*.h) $(wildcard dp_stubs/*.h dp_stubs/*/*.h)
	$(CC) $(CFLAGS) -Idp_stubs -I$(ROOT)/dataport -DDP_TEST_HOOK=dp_test_hook -o $@ $(DP_SRC)

test_replay: $(REPLAY_SRC) $(wildcard $(ROOT)/mb_core/include/*.h) replay_stubs/pico/stdlib.h
	$(CC) $(CFLAGS) $(REPLAY_FLAGS) -Ireplay_stubs -I$(ROOT)/mb_core/include -I$(ROOT)/mb_core/src -o $@ $(REPLAY_SRC) -lm

clean:
	rm -f test_mb_core test_dataport test_replay

.PHONY: test clean
