#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
umask 022
export TMPDIR="$PWD/build/tmp" HOME="$PWD/build/home"
mkdir -p build/{module,tmp,home}
sdk="$PWD/../keyboard/.sdk/usr"
export PATH="$PWD/build/tools/usr/bin:$sdk/bin:$PATH"
export LD_LIBRARY_PATH="$PWD/build/tools/usr/lib/x86_64-linux-gnu:$sdk/lib/x86_64-linux-gnu"
kernel=7.0.0-56-generic
cc=x86_64-linux-gnu-gcc-13
sha256sum -c upstream.sha256
flags=()
if [[ -x "$sdk/bin/$cc" ]]; then
    flags=(--sysroot="$sdk/.." -L"$sdk/lib/x86_64-linux-gnu" -L/lib/x86_64-linux-gnu)
fi
"$cc" "${flags[@]}" -Wall -Wextra -Werror -O2 test.c -o build/test
build/test
"$cc" "${flags[@]}" -Wall -Wextra -Werror -O2 test-charge.c -o build/test-charge
build/test-charge
cp upstream/asus-wmi.{c,h} steps.h charge.h battery.h power-state.{c,h} firmware.h transaction.h px13.h build/module/
patch --batch --fuzz=0 -d build/module -p1 < patches/px13.patch
mv build/module/asus-wmi.c build/module/asus-wmi-main.c
printf '%s\n' 'obj-m += asus-wmi.o' 'asus-wmi-y := asus-wmi-main.o power-state.o' > build/module/Kbuild
if [[ ${1:-} == package ]]; then echo "ccflags-y += -DPX13_PACKAGE" >> build/module/Kbuild; fi
make -C "/usr/src/linux-headers-$kernel" M="$PWD/build/module" ARCH=x86 \
    CROSS_COMPILE=x86_64-linux-gnu- CC="$cc" HOSTCC="$cc" KCFLAGS="-ffile-prefix-map=$PWD/build/module=." W=1 modules
