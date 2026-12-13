#!/bin/sh
# Builds OpenBeken for BK7231N with the WS2811BB strip driver and the HdmiSync driver.
# Usage: sh fw/build.sh <version>      (from the AmbiHack root; output in
#        firmware/OpenBK7231T_App/output/<version>/, log in firmware/build_<version>.log)
# Needs git and Docker with the image "openbk_build" (OpenBeken's docker/ Dockerfile,
# built with UID=1000 USERNAME=builder).
set -e
VERSION=${1:?usage: sh fw/build.sh <version>}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
APP=$ROOT/firmware/OpenBK7231T_App

if [ ! -d "$APP" ]; then
	git clone https://github.com/openshwprojects/OpenBK7231T_App.git "$APP"
	cd "$APP"
	git -c core.autocrlf=false checkout -b hdmisync be4f2e5
	git config core.autocrlf false; git config core.eol lf
	git fetch origin pull/2312/head:ws2811bb          # WS2811BB driver
	git merge --no-edit ws2811bb
	git submodule update --init sdk/OpenBK7231N
	git config submodule.sdk/OpenBK7231N.update none  # keep the SDK PR below on the next build
	cd sdk/OpenBK7231N
	git config core.autocrlf false; git config core.eol lf
	git fetch origin pull/30/head:itcm                 # ITCM linker line WS2811BB needs
	git merge --ff-only itcm
fi

cd "$APP"
cp "$ROOT"/fw/src/drv_hdmisync.c "$ROOT"/fw/src/hdmisync_map.c "$ROOT"/fw/src/hdmisync_map.h src/driver/
find src libraries -name '*.o' -delete   # objects left in the source tree are not re-copied to Debug/obj: link fails
git apply --check "$ROOT/fw/openbeken.patch" 2>/dev/null && git apply "$ROOT/fw/openbeken.patch"

HOSTAPP=$(pwd -W 2>/dev/null || pwd)   # Git Bash on Windows: D:/... for Docker
MSYS_NO_PATHCONV=1 docker run --rm -v "$HOSTAPP:/OpenBK7231T_App" \
	--env TARGET_SDKS=OpenBK7231N --env APP_VERSION="$VERSION" openbk_build bash -c \
	"git config --global --add safe.directory '*'; for d in /OpenBK7231T_App /OpenBK7231T_App/libraries/berry /OpenBK7231T_App/sdk/OpenBK7231N; do git config --global --add safe.directory \$d; done; exec /build_target_platforms.sh" \
	> "$ROOT/firmware/build_$VERSION.log" 2>&1
ls -l "$APP/output/$VERSION/OpenBK7231N_$VERSION.rbl" "$APP/output/$VERSION/OpenBK7231N_QIO_$VERSION.bin"  # fails if the build failed
