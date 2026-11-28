#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# Fetch the McASP and EDMA PCM driver sources that match the target kernel
# from the BeagleBoard.org kernel tree and apply the Botic 7 changes.
#
#   mcasp/fetch.sh [kernel-release]     (default: uname -r)
#
# If the download fails (no network, unknown version) the copy bundled in
# mcasp/vendor/ (BeagleBoard 6.12.34-ti-arm32-r12) is used instead.
set -e
KVER=${1:-$(uname -r)}
HERE=$(cd "$(dirname "$0")" && pwd)
ORIG="$HERE/orig"
GEN="$HERE/gen"
FILES="davinci-mcasp.c davinci-mcasp.h edma-pcm.c edma-pcm.h sdma-pcm.h udma-pcm.h"
BASE="https://raw.githubusercontent.com/beagleboard/linux/v${KVER}/sound/soc/ti"

rm -rf "$ORIG" "$GEN"
mkdir -p "$ORIG" "$GEN"

ok=1
for f in $FILES; do
	if ! wget -q -O "$ORIG/$f" "$BASE/$f" 2>/dev/null && \
	   ! curl -fsSL -o "$ORIG/$f" "$BASE/$f" 2>/dev/null; then
		ok=0
		break
	fi
done

if [ "$ok" = 1 ]; then
	echo "mcasp: using BeagleBoard sources for v${KVER}"
else
	echo "mcasp: WARNING: could not download McASP sources for v${KVER}," >&2
	echo "mcasp:          falling back to bundled 6.12.34-ti-arm32-r12 copy" >&2
	cp "$HERE"/vendor/* "$ORIG/"
fi

for f in $FILES; do
	case "$f" in
	*.h) cp "$ORIG/$f" "$GEN/$f" ;;
	esac
done
python3 -I "$HERE/apply-botic7.py" mcasp "$ORIG/davinci-mcasp.c" "$GEN/davinci-mcasp.c"
python3 -I "$HERE/apply-botic7.py" edma  "$ORIG/edma-pcm.c" "$GEN/edma-pcm.c"
echo "mcasp: Botic 7 McASP/EDMA drivers written to $GEN/"
