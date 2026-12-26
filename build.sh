#!/bin/sh
# Builds build/dinput8.dll (the loader) and build/first_mod.dll (the example) with w64devkit's 32-bit gcc.
#   sh build.sh          build
#   sh build.sh test     also run the loader and the example in a stand-in game
# W64DEVKIT is where w64devkit (the x86 version) is.
cd "$(dirname "$0")" || exit 1
PATH="$(cd "${W64DEVKIT:-../buildtools/w64devkit}" && pwd)/bin:$PATH"
# The loader reads memory of the game and of Windows as all kinds of things, and the compiler may not think it never does that.
C="gcc -fno-strict-aliasing -fwrapv -fno-delete-null-pointer-checks -O2 -Wall -Wextra -static-libgcc -Wl,--kill-at -Wl,--dynamicbase -Wl,--nxcompat -s"
mkdir -p build
[ "$1" = link ] && { mkdir -p build/link; $C -DTEST_LINK -shared -o build/link/dinput8.dll loader.c -lgdi32 -ldxguid -luuid; exit; }        # for testing: takes pictures when a mod asks
$C -shared -o build/dinput8.dll loader.c -lgdi32 -ldxguid -luuid & a=$!
$C -shared -o build/first_mod.dll first_mod.c & b=$!
wait $a && wait $b || exit 1
[ "$1" = test ] || exit 0
rm -rf testrun; mkdir -p testrun/Mods
$C -DLOADER_TEST -shared -o testrun/dinput8.dll loader.c -lgdi32 -ldxguid -luuid && cp build/first_mod.dll testrun/Mods/ && $C -shared -o testrun/openvr_api.dll fake_vr.c &&
$C -o testrun/MegatonRainfall.exe host_test.c -ld3d11 -ldinput8 -ldxguid -luuid || exit 1
cd testrun && ./MegatonRainfall.exe; r=$?; cat Mods/loader_log.txt; ls Mods; exit $r
