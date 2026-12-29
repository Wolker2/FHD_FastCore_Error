#!/usr/bin/env bash
set -euo pipefail
mkdir -p build/out
cd Native
i686-w64-mingw32-gcc -O2 -ffreestanding -fno-builtin -fno-stack-protector -mno-stack-arg-probe -fno-leading-underscore -c fast_core.c fast_paths.c fast_ext.c fc_resolver.c fce_report.c orphan_cleanup.c resource_guard.c save_recovery.c scene_recovery.c script_recovery.c
i686-w64-mingw32-gcc -O2 -ffreestanding -fno-builtin -c fce_bridge.c
i686-w64-mingw32-gcc -shared -nostdlib -Wl,--kill-at,--image-base,0x10000000,-e,_DllMain@12 -o ../build/out/FHD_FastCore_Error.FHDPlugin.dll fast_core.o fast_paths.o fast_ext.o fc_resolver.o fce_report.o orphan_cleanup.o resource_guard.o save_recovery.o scene_recovery.o script_recovery.o fce_bridge.o -lkernel32
rm -f *.o
echo 'Built build/out/FHD_FastCore_Error.FHDPlugin.dll'
