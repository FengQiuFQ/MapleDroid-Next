#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Carson invokes this within the initialized official app UID. No ADB or cleanup.
set -eu
[ "$#" -eq 4 ] || { echo 'usage: entry.sh STAGE A_or_B KERNEL_SHA256 NEW_TRIAL' >&2; exit 64; }
STAGE=$1
ARM=$2
EXPECTED=$3
TRIAL=$4
case "$STAGE" in
  /data/user/0/dev.idroid.panel/files/dev/wordspan-decide2) FILES=/data/user/0/dev.idroid.panel/files ;;
  /data/data/dev.idroid.panel/files/dev/wordspan-decide2) FILES=/data/data/dev.idroid.panel/files ;;
  *) echo 'unexpected stage' >&2; exit 65 ;;
esac
case "$ARM" in A|B) ;; *) exit 65 ;; esac
case "$EXPECTED" in ''|*[!a-f0-9]*) exit 65 ;; esac
[ "${#EXPECTED}" -eq 64 ] || exit 65
case "$TRIAL" in ''|*[!a-z0-9_-]*) exit 65 ;; esac
[ "$(id -u)" -ne 0 ] && [ "$(stat -c %u "$FILES")" = "$(id -u)" ] || exit 66
[ "$(realpath "$STAGE")" = "$(realpath "$FILES")/dev/wordspan-decide2" ] || exit 66
KERNEL=$STAGE/$ARM/libikernel.so
[ "$(realpath "$KERNEL")" = "$(realpath "$STAGE")/$ARM/libikernel.so" ] || exit 66
[ "$(sha256sum "$KERNEL" | cut -d ' ' -f 1)" = "$EXPECTED" ] || exit 67
[ -x "$KERNEL" ] && [ -f "$FILES/root/sbin/launchd" ] || exit 67
cd "$FILES"
[ "$(cat display-mode)" = 1170x2574@3 ] && [ "$(head -n 1 gpu-driver)" = system ] || exit 68
# The owner prepares a fresh host at @dev.idroid.panel.diracwordspan first.
# The owner also verifies idle state, thermal status and no surviving prior kernel.
mkdir "$STAGE/$TRIAL"
exec env IDROID_QA_WORDSPAN=1 "$KERNEL" --root "$FILES/root" --scratch "$STAGE/$TRIAL" --panel-port 0 --panel-socket "$FILES/panel.sock" --audio-socket "$FILES/audio.sock" --gpu @dev.idroid.panel.diracwordspan --gpu-not cameracaptured --phone-display 1170x2574@3 --refresh 120 --system-env CA_DISABLE_PRECOMPILED_PIPELINES=1 --system-env CA_DISABLE_COMPRESSED_CG_IMAGES=1 --system-env RB_DISABLE_GPU=1 --system-env CA_DISABLE_COMPUTE_BLUR=1 --system-env CA_DISABLE_BACKDROP_COMPUTE=1 --system-env CA_DISABLE_COMPUTE_COPY_BASE_MIP=1 --system-env CA_DISABLE_COMPUTE_DOWNSAMPLE_BLUR=1 /sbin/launchd
