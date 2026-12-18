# Apple II test programs (6502), assembled with cc65: make -C tests/hardware [SLOT=5]
SLOT ?= 5
all: mbstress.bin mbexp.bin mbtone.bin aysample.bin phi0test.bin viatimer.bin dpwindow.bin replay.bin
%.bin: %.s mbtest.cfg
	cl65 -t none -C mbtest.cfg -D SLOT=$(SLOT) -o $@ $<
# Bigger than mbtest.cfg's 1 KB: $6000-$7FFF
viatimer.bin: viatimer.s viatimer.cfg
	cl65 -t none -C viatimer.cfg -D SLOT=$(SLOT) -o $@ $<
clean:
	rm -f *.bin *.o
.PHONY: all clean
