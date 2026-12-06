#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# Fetch the McASP and EDMA PCM driver sources that match the target kernel
# from the BeagleBoard.org or mainline stable kernel tree and apply the Botic 7 changes.
#
#   mcasp/fetch.sh [kernel-release]     (default: uname -r)
#
# If the download fails (no network, unknown version) the copy bundled in
# mcasp/vendor/ (BeagleBoard 6.12.34-ti-arm32-r12) is used instead, for 6.12 kernels only.
set -e
KVER=${1:-$(uname -r)}
HERE=$(cd "$(dirname "$0")" && pwd)
ORIG="$HERE/orig"
GEN="$HERE/gen"
FILES="davinci-mcasp.c davinci-mcasp.h edma-pcm.c edma-pcm.h sdma-pcm.h udma-pcm.h"
UPSTREAM=${KVER%%-*}	# 6.12.45-bone34 -> 6.12.45

# 1. BeagleBoard TI kernel tag (e.g. 6.12.34-ti-arm32-r12)
# 2. mainline stable tag, for the "bone" kernels (e.g. 6.12.45-bone34),
#    which are built from mainline stable
fetch() {
	for f in $FILES; do
		if ! wget -q -O "$ORIG/$f" "$1/$f" 2>/dev/null && \
		   ! curl -fsSL -o "$ORIG/$f" "$1/$f" 2>/dev/null; then
			return 1
		fi
	done
}

rm -rf "$ORIG" "$GEN"
mkdir -p "$ORIG" "$GEN"

if fetch "https://raw.githubusercontent.com/beagleboard/linux/v${KVER}/sound/soc/ti"; then
	echo "mcasp: using BeagleBoard sources for v${KVER}"
elif fetch "https://raw.githubusercontent.com/gregkh/linux/v${UPSTREAM}/sound/soc/ti"; then
	echo "mcasp: using mainline stable sources for v${UPSTREAM}"
else
	case "$KVER" in
	6.12.*) ;;
	*)
		echo "mcasp: ERROR: could not download McASP sources for ${KVER}," >&2
		echo "mcasp:        and the bundled copy only fits 6.12 kernels." >&2
		echo "mcasp:        Check the network and run make again." >&2
		exit 1 ;;
	esac
	echo "mcasp: WARNING: could not download McASP sources for ${KVER}," >&2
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
