set -eu
arch=$1
case "$arch" in
    arm64) cpu=aarch64; flags="--target=aarch64-linux-gnu -fPIE -fdirect-access-external-data -ffixed-x18 -fsigned-char -fstack-clash-protection -mno-outline-atomics -mfix-cortex-a53-835769" ;;
    x86_64) cpu=x86_64; flags="--target=x86_64-linux-gnu -fPIE -mno-red-zone -fdirect-access-external-data" ;;
    wasm32) cpu=i386; flags="--target=wasm32-wasip1-threads -matomics -mbulk-memory -pthread" ;;
    *) exit 1 ;;
esac
musl=target/musl-1.2.5
dir=target/$arch
mkdir -p "$dir/include/bits"
sed -f "$musl/tools/mkalltypes.sed" "$musl/arch/$cpu/bits/alltypes.h.in" "$musl/include/alltypes.h.in" > "$dir/include/bits/alltypes.h"
flags="$flags -O0 -std=c11 -ffreestanding -fno-stack-protector -fno-math-errno -fno-jump-tables -fno-omit-frame-pointer -ffunction-sections -fdata-sections -fvisibility=hidden -nostdinc -I$dir/include -I$musl/arch/$cpu -I$musl/arch/generic -I$musl/include -isystem $(clang -print-resource-dir)/include -DNDEBUG -D_GNU_SOURCE"
sed -E '
    s/^    ma_decoding_backend_init_file(_w)?__[a-z0-9]+,$/    NULL,/
    /if \(pDecoder->onRead == ma_decoder__on_read_vfs\)/,/^    }/d
    s/(wavResult|mp3Result) = ma_dr_(wav|mp3)_init_file.*;/\1 = MA_FALSE;/
    s/pFlac->dr = ma_dr_flac_open_file.*;/pFlac->dr = NULL;/
    s/pVorbis->stb = stb_vorbis_open_filename.*;/pVorbis->stb = NULL;/
'  native/miniaudio.h > "$dir/include/miniaudio.h"
clang $flags -Wno-shift-op-parentheses -DHA_BUILD -idirafter "${HILEN_STD:-../../std}" -c native/audio.c -o "$dir/audio.o"
exports=$(sed -nE 's/^.*[ *](ha_[a-z_]+)\(.*/-u \1/p' native/ha.h)
if test "$arch" = wasm32; then
    lld -flavor wasm -r "$dir/audio.o" -o "$dir/all.o"
else
    ld.lld -r --gc-sections $exports "$dir/audio.o" -o "$dir/all.o"
fi
llvm-nm -u "$dir/all.o" | awk '{print $NF}' | xargs
cp "$dir/all.o" "native/audio-$arch.o"
