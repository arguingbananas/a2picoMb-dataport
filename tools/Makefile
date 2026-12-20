# The data port's 6502 programs, assembled with cc65: make -C tools [SLOT=5]
SLOT ?= 5
all: dpplay2.bin dpup.bin dpplayd.bin dpplaymv.bin
dpplay2.bin: dpplay2.s dpplay.cfg
	cl65 -t none -C dpplay.cfg -D SLOT=$(SLOT) -o $@ $<
dpup.bin: dpup.s dpup.cfg
	cl65 -t none -C dpup.cfg -D SLOT=$(SLOT) -o $@ $<
dpplayd.bin: dpplayd.s mv.cfg
	cl65 -t none -C mv.cfg -D SLOT=$(SLOT) -o $@ $<
dpplaymv.bin: dpplaymv.s mv.cfg
	cl65 -t none -C mv.cfg -D SLOT=$(SLOT) -o $@ $<
clean:
	rm -f *.bin *.o
.PHONY: all clean
