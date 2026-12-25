#!/bin/bash
# build_turnip_thor.sh - build Mesa Turnip at a pinned Mesa commit for the AYN Thor Max
# (Snapdragon 8 Gen 2, Adreno 740) and package it for Alpine's GPU driver installer.
#
# usage: build_turnip_thor.sh [work dir]          (default: ./turnip-thor)
#
# environment (all optional):
#   ANDROID_NDK_HOME  the NDK (default: the newest under $ANDROID_HOME/ndk; the APK's 28.2.13676358 is fine)
#   MESA_REPO         where to fetch Mesa (default: upstream)
#   MESA_COMMIT       default 01638af585 (Mesa main of 2026-11-17; before 2026-11-29, 1c87c60187, main of
#                     2026-11-09 standing in for TurnipZ 0.3.0's fork commit bc775a5c79)
#   MESA_FALLBACK     <branch>@<YYYY-MM-DD>: when MESA_COMMIT isn't in MESA_REPO, build that branch's last
#                     commit of that day instead (the workflow uses main@2026-11-17)
#   THOR_PATCHES      a folder of *.patch files applied on top, in name order (default: ./patches)
#   PKG_VERSION       the zip's packageVersion (default 1)
#   DRIVER_SUFFIX     appended to meta.json's name and the zip's name, so a test driver installs beside the bundled one (default: none)
#
# Needs: git, python3 (3.9+), pkg-config, flex, bison and glslangValidator (macOS: brew install flex bison
# glslang, and put $(brew --prefix bison)/bin first on PATH; Apple's bison 2.3 is too old; Debian/Ubuntu:
# apt install flex bison pkg-config glslang-tools).
set -euo pipefail

W=${1:-$PWD/turnip-thor}; mkdir -p "$W"; W=$(cd "$W" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
MESA_REPO=${MESA_REPO:-https://gitlab.freedesktop.org/mesa/mesa.git}
MESA_COMMIT=${MESA_COMMIT:-01638af585}
THOR_PATCHES=${THOR_PATCHES:-$HERE/patches}
PKG_VERSION=${PKG_VERSION:-1}
API=33                                    # the Thor Max runs Android 13; Alpine's APK needs 33 too

die() { echo "error: $*" >&2; exit 1; }

# ---- the NDK
if [ -z "${ANDROID_NDK_HOME:-}" ]; then
    SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}
    ANDROID_NDK_HOME=$(ls -d "$SDK"/ndk/* 2>/dev/null | sort -V | tail -1 || true)
fi
[ -d "${ANDROID_NDK_HOME:-}" ] || die "no NDK: set ANDROID_NDK_HOME"
case "$(uname -s)" in Darwin) HOST=darwin-x86_64 ;; Linux) HOST=linux-x86_64 ;; *) die "unsupported host $(uname -s)" ;; esac
TC=$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/$HOST
[ -x "$TC/bin/clang" ] || die "no NDK clang at $TC/bin/clang"
echo "NDK: $ANDROID_NDK_HOME"

for t in git python3 pkg-config flex bison glslangValidator; do command -v $t >/dev/null || die "$t not found"; done
BV=$(bison --version | head -1 | grep -o '[0-9][0-9.]*' | head -1)
case "$BV" in 1.*|2.[0-3]*) die "bison $BV is too old (macOS: brew install bison; put its bin first on PATH)";; esac

# ---- Python tools Mesa's build needs, in a venv of their own
if [ ! -x "$W/venv/bin/meson" ]; then
    python3 -m venv "$W/venv"
    "$W/venv/bin/pip" install -q --upgrade pip
    "$W/venv/bin/pip" install -q "meson==1.12.1" ninja mako pyyaml packaging   # meson 1.13.0 (2026-12-20) fails the NDK compiler sanity check (-static-libstdc++ unused under -Werror); 1.12.1 built 2.0.687
fi
export PATH="$W/venv/bin:$PATH"

# ---- Mesa at the pinned commit
M=$W/mesa
# A stalled transfer (gitlab.freedesktop.org has hung for 30+ minutes) fails after 60 s under 1 KB/s and is tried again, up to 5 times
export GIT_HTTP_LOW_SPEED_LIMIT=1000 GIT_HTTP_LOW_SPEED_TIME=60
for try in 1 2 3 4 5; do
    [ -d "$M/.git" ] && break
    git clone --filter=blob:none "$MESA_REPO" "$M" && break
    rm -rf "$M"; echo "Mesa clone failed (try $try of 5): again in $((try * 20)) s"; sleep $((try * 20))
done
[ -d "$M/.git" ] || die "could not clone $MESA_REPO"
cd "$M"
git cat-file -e "$MESA_COMMIT^{commit}" 2>/dev/null || git fetch -q origin || true
if ! git cat-file -e "$MESA_COMMIT^{commit}" 2>/dev/null; then
    [ -n "${MESA_FALLBACK:-}" ] || die "$MESA_COMMIT is not in $MESA_REPO: set MESA_REPO to the repository that has it, or MESA_FALLBACK=<branch>@<date>, and rerun"
    FB_BRANCH=${MESA_FALLBACK%@*}; FB_DATE=${MESA_FALLBACK#*@}
    FB=$(git rev-list -1 --before="$FB_DATE 23:59:59 +0000" "origin/$FB_BRANCH") || true
    [ -n "$FB" ] || die "no $FB_BRANCH commit on or before $FB_DATE in $MESA_REPO"
    echo "note: $MESA_COMMIT is not in $MESA_REPO; using $FB_BRANCH as of $FB_DATE instead: $(git log -1 --format='%h %cs' "$FB")"
    MESA_COMMIT=$FB
fi
git reset -q --hard
git clean -q -fdx -e build-thor
git checkout -q --detach "$MESA_COMMIT"
echo "Mesa: $(git log -1 --format='%h %cs %s') (VERSION $(cat VERSION 2>/dev/null))"

# ---- Thor patches (see the README; patches/build-id.txt pins the pipeline cache key, below)
NP=0
if [ -d "$THOR_PATCHES" ]; then
    for p in "$THOR_PATCHES"/*.patch; do
        [ -e "$p" ] || continue
        echo "patch: $(basename "$p")"; git apply --index "$p" || die "$(basename "$p") does not apply at $MESA_COMMIT"; NP=$((NP + 1))
    done
fi

# ---- cross file: Android arm64, API 33, NDK clang, tuned for the 8 Gen 2's cores
#   -mtune only (no new instructions): Cortex-X3 is the prime core the replay thread runs on;
#   the code stays plain armv8-a, so it runs on every core, the A510s included
#   -Wno-c++11-narrowing: clang makes it an error; Turnip's tu_cs.h and freedreno_lrz_layout.h narrow on
#   purpose (uint16_t / uint32_t fields in initializer lists), which GCC, Mesa's usual compiler, only warns about
CF=$W/android-aarch64-thor.ini
TUNE="'-mtune=cortex-x3'"
cat > "$CF" <<EOF
[binaries]
ar = '$TC/bin/llvm-ar'
c = ['$TC/bin/aarch64-linux-android$API-clang']
cpp = ['$TC/bin/aarch64-linux-android$API-clang++', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-static-libstdc++']
c_ld = 'lld'
cpp_ld = 'lld'
strip = '$TC/bin/llvm-strip'
pkg-config = ['env', 'PKG_CONFIG_LIBDIR=$W/no-pkgconfig', '$(command -v pkg-config)']

[built-in options]
c_args = [$TUNE]
cpp_args = [$TUNE, '-Wno-c++11-narrowing']

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
EOF
mkdir -p "$W/no-pkgconfig"

# ---- options: Turnip only, KGSL (Android's Qualcomm kernel driver), Android stubs (no AOSP tree).
# Options are passed only when this commit's meson.options has them, so a renamed or removed one
# doesn't stop the build
OPTF=meson.options; [ -f "$OPTF" ] || OPTF=meson_options.txt
KNOWN=$(python3 -c "import re,sys; print(' '.join(re.findall(r'option\(\s*[\'\"]([^\'\"]+)[\'\"]', open(sys.argv[1]).read())))" "$OPTF")
has() { case " $KNOWN " in *" $1 "*) return 0;; esac; return 1; }
OPTS=(-Dbuildtype=release -Db_ndebug=true -Dstrip=true)
# (no LTO: Mesa refuses it, "Building Mesa with LTO is not supported")
for kv in platforms=android platform-sdk-version=$API android-stub=true gallium-drivers= vulkan-drivers=freedreno \
          freedreno-kmds=kgsl vulkan-beta=true egl=disabled gles1=disabled gles2=disabled glx=disabled \
          opengl=false gbm=disabled llvm=disabled android-libbacktrace=disabled valgrind=disabled \
          libunwind=disabled lmsensors=disabled zstd=disabled expat=disabled build-tests=false; do
    k=${kv%%=*}; if has "$k"; then OPTS+=("-D$kv"); else echo "option $k: not at this commit, skipped"; fi
done

# ---- the pinned build id (patches/build-id.txt). Turnip makes its pipeline cache key (pipelineCacheUUID) from the library's build id, so
# any change to the driver's code empties the game's shader cache; Mesa's tu-build-id option sets those bytes instead, and pinned to an
# earlier build's, the key and the cache stay. A patch that changes no compiled shader is listed there as runtime-only with its SHA-256; one
# that does is listed as compiles, and came with a new build-id (one cold cache). A new or changed patch stops the build; the pin belongs to one
# Mesa commit
PIN=$THOR_PATCHES/build-id.txt; PINNED=
sha() { if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1; }
if [ -f "$PIN" ]; then
    pc=$(awk '$1=="commit"{print $2}' "$PIN"); pid=$(awk '$1=="build-id"{print $2}' "$PIN")
    [ -n "$pc" ] && [[ "$pid" =~ ^[0-9a-f]{40}$ ]] || die "build-id.txt needs a commit line and a 40-hex build-id line"
    case "$(git rev-parse HEAD)" in "$pc"*) ;; *) die "build-id.txt pins the build id of Mesa $pc, this is $(git rev-parse --short=10 HEAD): another Mesa commit makes other shaders; remove the file (one cold start) or pin a build of this commit";; esac
    for p in "$THOR_PATCHES"/*.patch; do
        [ -e "$p" ] || continue
        b=$(basename "$p"); want=$(awk -v b="$b" '($1=="runtime-only" || $1=="compiles") && $2==b {print $3}' "$PIN"); kind=$(awk -v b="$b" '$2==b {print $1}' "$PIN")
        [ -n "$want" ] || die "$b is not listed in build-id.txt: if it changes no compiled shader, add it as runtime-only with its SHA-256; if it does, as compiles with a new build-id"
        [ "$want" = "$(sha "$p")" ] || die "$b changed since build-id.txt listed it ($kind): a runtime-only patch must still change no compiled shader; a compiles patch that changed needs a new build-id too; then update its SHA-256 there"
    done
    has tu-build-id || die "this Mesa commit has no tu-build-id option: remove build-id.txt"
    OPTS+=("-Dtu-build-id=$pid"); PINNED=$pid
    echo "build id pinned to $pid (build-id.txt): the pipeline cache key of that build"
fi
rm -rf build-thor
meson setup build-thor --cross-file "$CF" "${OPTS[@]}"
ninja -C build-thor src/freedreno/vulkan/libvulkan_freedreno.so

SO=build-thor/src/freedreno/vulkan/libvulkan_freedreno.so
[ -f "$SO" ] || die "no $SO"
"$TC/bin/llvm-strip" --strip-unneeded "$SO"
# (each read whole first: with pipefail, grep -q closing the pipe early made llvm-readelf die of SIGPIPE, and a good library failed a check now and then)
dyn=$("$TC/bin/llvm-readelf" -d "$SO") || die "llvm-readelf could not read $SO"
grep -q 'SONAME.*libvulkan_freedreno.so' <<<"$dyn" || die "unexpected SONAME"
hdr=$("$TC/bin/llvm-readelf" -h "$SO") || die "llvm-readelf could not read $SO"
grep -q 'AArch64' <<<"$hdr" || die "not an arm64 library"

# ---- the zip Alpine's Settings > GPU driver > Install... takes (the same layout as r7 and TurnipZ)
# "label" (2.0.695) is what the app shows (GpuDriver.Info.label): the Mesa commit's day, its hash and the patch count. "name" stays as it was: it names the
# driver's folder, its pipeline cache and the games' choice of it, so a new label does not start a cold cache
MV=$(cat VERSION 2>/dev/null || echo unknown); H=$(git rev-parse --short=10 HEAD)
TAG=thor-$H; [ "$NP" -gt 0 ] && TAG=$TAG-p$NP
OUT=$W/out; rm -rf "$OUT/pkg"; mkdir -p "$OUT/pkg"
cp "$SO" "$OUT/pkg/libvulkan_freedreno.so"
cat > "$OUT/pkg/meta.json" <<EOF
{
  "schemaVersion": 1,
  "name": "Alpine Turnip $MV - Thor Max ($H)${DRIVER_SUFFIX:+ $DRIVER_SUFFIX}",
  "label": "Alpine Turnip \u00b7 Mesa $(git log -1 --format=%cs) ($H) \u00b7 $NP patches${DRIVER_SUFFIX:+ \u00b7 $DRIVER_SUFFIX}",
  "description": "Mesa $MV at $H ($(git log -1 --format=%cs)), $NP Thor patches${PINNED:+, pipeline cache key of build $PINNED}; built for the AYN Thor Max (Snapdragon 8 Gen 2, Adreno 740), KGSL, release build tuned for Cortex-X3",
  "author": "Mesa contributors; Thor Max build",
  "packageVersion": "$PKG_VERSION",
  "vendor": "Mesa",
  "driverVersion": "$MV-$TAG",
  "minApi": $API,
  "libraryName": "libvulkan_freedreno.so"
}
EOF
# The zip's name carries the patch count (…-<hash>-p<n>.zip): the Alpine APK reinstalls its bundled driver when the asset's name changes (AlpineBundle.ensureDriver),
# so a build with a new patch on the same Mesa commit is installed. The folder it goes to is named by meta.json's "name", unchanged, so the game's choice of it stays
Z=$OUT/Alpine-Turnip-$MV-Thor-Max-${TAG#thor-}${DRIVER_SUFFIX:+-$(echo "$DRIVER_SUFFIX" | tr -c "A-Za-z0-9\n" -)}.zip; rm -f "$Z"
(cd "$OUT/pkg" && zip -q -X "$Z" libvulkan_freedreno.so meta.json)
echo
echo "built: $Z"
command -v shasum >/dev/null && shasum -a 256 "$Z" || sha256sum "$Z"
echo "install: copy it to the Thor, then Alpine > Settings > GPU driver > Install... > Pick a zip..."
echo "         and select it in the game's Performance > Speed > GPU driver"
