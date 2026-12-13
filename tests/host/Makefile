# Host unit tests for mb_core and the data port (no Pico SDK needed): make -C tests/host
CC ?= cc
ROOT := ../..
CFLAGS ?= -std=c11 -O1 -g -Wall -Wextra -Wno-unused-parameter
SRC := test_mb_core.c stubs.c $(ROOT)/mb_core/src/mb_core.c $(ROOT)/mb_core/src/via6522.c \
       $(ROOT)/mb_core/src/ssi263.c $(ROOT)/mb_core/src/ssi263_synth.c $(ROOT)/mb_core/src/ayumi.c

DP_SRC := test_dataport.c $(ROOT)/dataport/dataport.c $(ROOT)/dataport/clipdec.c

test: test_mb_core test_dataport
	./test_mb_core
	./test_dataport

test_mb_core: $(SRC) stubs.h $(wildcard $(ROOT)/mb_core/include/*.h)
	$(CC) $(CFLAGS) -I$(ROOT)/mb_core/include -I$(ROOT)/mb_core/src -o $@ $(SRC) -lm

# The data port, with stand-ins for the a2pico library and the Pico SDK headers it includes.
test_dataport: $(DP_SRC) $(wildcard $(ROOT)/dataport/*.h) $(wildcard dp_stubs/*.h dp_stubs/*/*.h)
	$(CC) $(CFLAGS) -Idp_stubs -I$(ROOT)/dataport -DDP_TEST_HOOK=dp_test_hook -o $@ $(DP_SRC)

clean:
	rm -f test_mb_core test_dataport

.PHONY: test clean
