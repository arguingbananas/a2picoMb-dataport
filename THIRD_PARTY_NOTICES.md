# Third-party notices

The firmware this project builds (`.uf2`) contains code from the projects below, as well as this
project's own code (`LICENSE`). Their licenses ask for these notices to go with every copy,
including binaries, so they are collected here and included in every release.

This list covers the USB-DEV and USB-DEV-DP variants, the ones releases contain. The Bluetooth
variant (BT) also links BTstack, the CYW43 driver and lwIP from the Pico SDK, under their own
licenses (BTstack's and the CYW43 driver's are limited to use with Raspberry Pi's chips); releases
don't include it. The Wi-Fi variant (USB-DEV-DP-WIFI) links the CYW43 driver with the radio's own
firmware, and lwIP; with updates over Wi-Fi (`A2PICOMB_OTA`) also Monocypher (BSD-2-Clause or CC0-1.0,
`third_party/monocypher/LICENCE.md`). Releases don't include it either. **If one ever does, their notices must be added
here first.**

| Component | Where it comes from | License |
| --- | --- | --- |
| a2picoMb | [shunkita/a2picoMb](https://github.com/shunkita/a2picoMb) (this repository's base) | MIT (`LICENSE`) |
| a2pico library | [oliverschmidt/a2pico](https://github.com/oliverschmidt/a2pico), pinned in `CMakeLists.txt` | MIT |
| ayumi (AY-3-8910 emulation) | [true-grue/ayumi](https://github.com/true-grue/ayumi), in `mb_core/` | MIT |
| SSI-263 speech | [relmer/Casso](https://github.com/relmer/Casso), adapted in `mb_core/` | MIT |
| Raspberry Pi Pico SDK 2.3.1 | [raspberrypi/pico-sdk](https://github.com/raspberrypi/pico-sdk) | BSD-3-Clause |
| TinyUSB (in the Pico SDK) | [hathach/tinyusb](https://github.com/hathach/tinyusb) | MIT |
| printf (in the Pico SDK) | [mpaland/printf](https://github.com/mpaland/printf) | MIT |
| newlib C library (the toolchain's) | [sourceware.org/newlib](https://sourceware.org/newlib/) | BSD-style; see below |
| libgcc (the toolchain's) | GCC | GPL-3.0 with the GCC Runtime Library Exception: no notice needed |

## a2pico library

Copyright (c) 2022, 2026 Oliver Schmidt (https://a2retro.de/)

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## ayumi

Copyright (c) Peter Sovietov, http://sovietov.com

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## SSI-263 speech (from Casso)

Copyright (c) 2024-2026 Robert Elmer

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## Raspberry Pi Pico SDK

Copyright 2020 (c) 2020 Raspberry Pi (Trading) Ltd.

Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
   disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following
   disclaimer in the documentation and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote products
   derived from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

## TinyUSB

Copyright (c) 2018-2019 Ha Thach (tinyusb.org)
Copyright (c) 2019 Nathan Conrad
Copyright (c) 2019 Sylvain Munaut
Copyright (c) 2020 Peter Lawrence
Copyright (c) 2020 Reinhard Panhuber, Jerzy Kasenberg
Copyright (c) 2020 Jacob Berg Potter
Copyright (c) 2020 Raspberry Pi (Trading) Ltd.
Copyright (c) 2021 XMOS LIMITED
Copyright (c) 2021 Koji KITAYAMA
Copyright (c) 2023 HiFiPhile
Copyright (c) 2024 Hardy Griech

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## printf

Copyright (c) 2014-2019 Marco Paland (info@paland.com), PALANDesign Hannover, Germany

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## newlib

The firmware links parts of newlib, the C library of the Arm GNU toolchain (Ubuntu 24.04's
`libnewlib-arm-none-eabi`, version 4.4.0). newlib's files come under several BSD-style licenses, some of
which ask for their notice to go with binaries. Every release includes `NOTICE-newlib.txt`, the
package's complete list of those notices (`/usr/share/doc/libnewlib-arm-none-eabi/copyright` on
Debian and Ubuntu).
