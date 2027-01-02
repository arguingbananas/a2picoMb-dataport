# The data port's 6502 programs, assembled with cc65: make -C tools [SLOT=5]
SLOT ?= 5
all: dpplay2.bin dpup.bin dpplayd.bin dpplaymv.bin dplive.bin dpav.bin dpmotion.bin dpinfo.bin dpsetup.bin
dpplay2.bin: dpplay2.s dpplay.cfg .slot
	cl65 -t none -C dpplay.cfg --asm-define SLOT=$(SLOT) -o $@ $<
dpup.bin: dpup.s dpup.cfg .slot
	cl65 -t none -C dpup.cfg --asm-define SLOT=$(SLOT) -o $@ $<
dpplayd.bin: dpplayd.s mv.cfg .slot
	cl65 -t none -C mv.cfg --asm-define SLOT=$(SLOT) -o $@ $<
dpplaymv.bin: dpplaymv.s mv.cfg .slot
	cl65 -t none -C mv.cfg --asm-define SLOT=$(SLOT) -o $@ $<
dplive.bin: dplive.s dpplay.cfg .slot
	cl65 -t none -C dpplay.cfg --asm-define SLOT=$(SLOT) -o $@ $<
dpav.bin: dpav.s dpplay.cfg .slot
	cl65 -t none -C dpplay.cfg --asm-define SLOT=$(SLOT) -o $@ $<
dpmotion.bin: dpmotion.s dpmotion.cfg .slot
	cl65 -t none -C dpmotion.cfg --asm-define SLOT=$(SLOT) -o $@ $<
dpinfo.bin: dpinfo.s dpplay.cfg
	cl65 -t none -C dpplay.cfg -o $@ $<
dpsetup.bin: dpsetup.s dpsetup.cfg
	cl65 -t none -C dpsetup.cfg -o $@ $<
# The slot the programs were last built for: rewritten only when it changes, which rebuilds them
.slot: FORCE
	@echo '$(SLOT)' | cmp -s - $@ || echo '$(SLOT)' > $@
FORCE:
clean:
	rm -f *.bin *.o .slot
.PHONY: all clean FORCE
