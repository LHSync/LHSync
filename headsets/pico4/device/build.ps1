# From the root of LHSync a5e2bcf on Windows, with Zig 0.12.1 and adb on PATH.
# Keep the two pulled Android link libraries local. Do not redistribute them.
$ErrorActionPreference='Stop'
$src='headsets/pico4/device'
$dst='build/pico4'
New-Item -ItemType Directory -Force $dst | Out-Null
foreach($lib in 'libc.so','libdl.so','libandroid.so'){
    adb pull "/system/lib64/$lib" "$dst/$lib"
    if($LASTEXITCODE){throw 'Cannot pull Android libraries'}
}
zig cc -target aarch64-linux-android -ffreestanding -fPIE -O2 -Iheadsets/pico4 -c "$src/reader.c" -o "$dst/reader.o"
if($LASTEXITCODE){throw 'Reader compile failed'}
zig ld.lld -pie --dynamic-linker=/system/bin/linker64 -o "$dst/p4reader" "$dst/reader.o" "$dst/libc.so" "$dst/libdl.so" "$dst/libandroid.so"
if($LASTEXITCODE){throw 'Reader link failed'}
zig cc -target aarch64-linux-musl -static -O2 -Iheadsets/common -DLHSYNC_PICO4 '-DLHSYNC_PART_VERSION=\"2.0.0\"' headsets/common/lhsyncd.c headsets/common/peers.c headsets/common/link_lines.c headsets/common/relay_lines.c "$src/pico.c" -o "$dst/p4daemon"
if($LASTEXITCODE){throw 'Daemon compile failed'}
Copy-Item "$src/*.cmd","$src/Launch.ps1","$src/README-RU.txt","$src/service.sh","$src/module.prop",LICENSE $dst
