# Apple II test programs (6502), assembled with cc65: make -C tests/hardware [SLOT=5]
SLOT ?= 5
all: mbstress.bin mbexp.bin mbtone.bin aysample.bin phi0test.bin viatimer.bin dpwindow.bin replay.bin livestream.bin
%.bin: %.s mbtest.cfg .slot
	cl65 -t none -C mbtest.cfg --asm-define SLOT=$(SLOT) -o $@ $<
# Bigger than mbtest.cfg's 1 KB: $6000-$7FFF
viatimer.bin: viatimer.s viatimer.cfg .slot
	cl65 -t none -C viatimer.cfg --asm-define SLOT=$(SLOT) -o $@ $<
# The slot the programs were last built for: rewritten only when it changes, which rebuilds them
.slot: FORCE
	@echo '$(SLOT)' | cmp -s - $@ || echo '$(SLOT)' > $@
FORCE:
clean:
	rm -f *.bin *.o .slot
.PHONY: all clean FORCE
