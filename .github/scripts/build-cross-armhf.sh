#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# Cross-compile a self-contained (statically linked) rigctld / rigctl with the
# AnyTone AT-D578UVIII backend for Debian 13 Trixie, 32-bit armhf.
#
# Runs INSIDE an amd64 debian:trixie container on the x86 runner — the compiler
# runs at native speed (no QEMU-system emulation). Only the final arm binaries
# are executed, briefly, for verification, via binfmt/qemu-user (registered on
# the host by docker/setup-qemu-action).
#
# libhamlib is linked statically into the binaries; system libs (libc, libm,
# libusb-1.0) remain dynamic. rigctld must NOT need libhamlib.so at runtime.
#
# Usage: build-cross-armhf.sh <suffix>   (e.g. armhf-trixie)
# ---------------------------------------------------------------------------
set -euo pipefail

SUFFIX="${1:?usage: build-cross-armhf.sh <suffix>}"
SRC=/src
OUT="$SRC/artifacts"
HOST=arm-linux-gnueabihf

echo "::group::Install cross toolchain + armhf runtime deps"
export DEBIAN_FRONTEND=noninteractive
dpkg --add-architecture armhf
apt-get update
apt-get install -y --no-install-recommends \
    crossbuild-essential-armhf make libusb-1.0-0-dev:armhf \
    automake autoconf libtool pkg-config \
    git gettext texinfo xz-utils ca-certificates file
echo "::endgroup::"

cd "$SRC"
git config --global --add safe.directory "$SRC"
COMMIT="$(git rev-parse HEAD)"
SHORT="$(git rev-parse --short HEAD)"

echo "::group::bootstrap + cross configure (static)"
./bootstrap
# Make pkg-config resolve the armhf libusb, not the host's amd64 one
export PKG_CONFIG_PATH="/usr/lib/${HOST}/pkgconfig"
export PKG_CONFIG_LIBDIR="/usr/lib/${HOST}/pkgconfig:/usr/share/pkgconfig"
CONFIGURE_FLAGS="--host=${HOST} --prefix=/usr/local --disable-shared --enable-static --without-cxx-binding"
./configure $CONFIGURE_FLAGS
echo "::endgroup::"

echo "::group::cross-make libhamlib (static) + rigctl/rigctld"
make -C src -j"$(nproc)"
make -C tests -j"$(nproc)" rigctld rigctl
echo "::endgroup::"

RIGCTLD=tests/rigctld
RIGCTL=tests/rigctl

echo "::group::Verify — no libhamlib dependency (readelf, no emulation)"
file "$RIGCTLD"
{
  echo "# ${HOST}-readelf -d  (dynamic NEEDED entries)"
  "${HOST}-readelf" -d "$RIGCTLD" | grep -E 'NEEDED|RUNPATH|RPATH' || true
} | tee "$SRC/ldd-rigctld-$SUFFIX.txt"
if "${HOST}-readelf" -d "$RIGCTLD" | grep -qi 'libhamlib'; then
    echo "FATAL: rigctld NEEDs libhamlib.so — not self-contained"
    exit 1
fi
echo "OK: no libhamlib.so dependency"
echo "::endgroup::"

echo "::group::Verify — version and backend presence (arm exec via binfmt)"
VERSION_STR="$("$RIGCTLD" --version 2>&1 | head -1)"
echo "version: $VERSION_STR"
MODEL_LINE="$("$RIGCTL" -l 2>/dev/null | grep -iE '578' || true)"
if [ -z "$MODEL_LINE" ]; then
    echo "FATAL: AT-D578 backend not found in rigctl -l"
    exit 1
fi
echo "AT-D578 backend:"
echo "$MODEL_LINE"
echo "$MODEL_LINE" > "$SRC/model-$SUFFIX.txt"
echo "::endgroup::"

echo "::group::Strip + package"
"${HOST}-strip" "$RIGCTLD" "$RIGCTL" || true
mkdir -p "$OUT" pkg
cp "$RIGCTLD" "$RIGCTL" pkg/
cat > pkg/VERSION <<EOF
Hamlib AT-D578UVIII — self-contained (static) rigctld/rigctl
version:          $VERSION_STR
source_repo:      https://github.com/CowboyPilot/Hamlib
source_commit:    $COMMIT
configure_flags:  $CONFIGURE_FLAGS
target:           $SUFFIX (cross-compiled on x86)
at_d578_backend:  $MODEL_LINE
built_utc:        $(date -u +%Y-%m-%dT%H:%M:%SZ)
note:             rigctld is statically linked against libhamlib; it does NOT
                  load libhamlib.so at runtime. System libs (libc, libm,
                  libusb-1.0) are linked dynamically.
EOF
cp "$SRC/ldd-rigctld-$SUFFIX.txt" pkg/ldd-rigctld.txt

TARBALL="rigctld-atd578-$SUFFIX-$SHORT.tar.xz"
tar -C pkg -cJf "$OUT/$TARBALL" rigctld rigctl VERSION ldd-rigctld.txt
( cd "$OUT" && sha256sum "$TARBALL" | tee "$TARBALL.sha256" )
echo "built $OUT/$TARBALL"
echo "::endgroup::"
