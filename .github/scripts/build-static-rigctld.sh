#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# Build a self-contained (statically linked) rigctld / rigctl for the
# AnyTone AT-D578UVIII backend.
#
# Runs INSIDE a target container (Debian Trixie armhf, or Ubuntu 22.04 amd64).
# libhamlib is linked statically into the binaries; system libs (libc, libm,
# libusb-1.0) remain dynamic. The resulting rigctld must NOT need libhamlib.so.
#
# Usage: build-static-rigctld.sh <suffix>
#   <suffix> e.g. armhf-trixie, amd64-ubuntu2204 — used in the tarball name.
# ---------------------------------------------------------------------------
set -euo pipefail

SUFFIX="${1:?usage: build-static-rigctld.sh <suffix>}"
SRC=/src
OUT="$SRC/artifacts"

echo "::group::Install build dependencies"
export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get install -y --no-install-recommends \
    build-essential automake autoconf libtool pkg-config \
    git gettext texinfo libusb-1.0-0-dev xz-utils ca-certificates file
echo "::endgroup::"

cd "$SRC"
git config --global --add safe.directory "$SRC"

COMMIT="$(git rev-parse HEAD)"
SHORT="$(git rev-parse --short HEAD)"

echo "::group::bootstrap + configure (static)"
./bootstrap
CONFIGURE_FLAGS="--prefix=/usr/local --disable-shared --enable-static --without-cxx-binding"
./configure $CONFIGURE_FLAGS
echo "::endgroup::"

echo "::group::make libhamlib (static) + rigctl/rigctld"
make -C src -j"$(nproc)"
make -C tests -j"$(nproc)" rigctld rigctl
echo "::endgroup::"

RIGCTLD=tests/rigctld
RIGCTL=tests/rigctl

echo "::group::Verify — rigctld must not link libhamlib"
file "$RIGCTLD"
ldd "$RIGCTLD" | tee "$SRC/ldd-rigctld-$SUFFIX.txt"
if ldd "$RIGCTLD" | grep -qi 'libhamlib'; then
    echo "FATAL: rigctld links libhamlib.so at runtime — not self-contained"
    exit 1
fi
echo "OK: no libhamlib.so dependency"
echo "::endgroup::"

echo "::group::Verify — version and backend presence"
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
strip "$RIGCTLD" "$RIGCTL" || true
mkdir -p "$OUT" pkg
cp "$RIGCTLD" "$RIGCTL" pkg/
cat > pkg/VERSION <<EOF
Hamlib AT-D578UVIII — self-contained (static) rigctld/rigctl
version:          $VERSION_STR
source_repo:      https://github.com/CowboyPilot/Hamlib
source_commit:    $COMMIT
configure_flags:  $CONFIGURE_FLAGS
target:           $SUFFIX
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
