#!/bin/sh
# A Linux package of a channel installed into this clean container the way a user would install it, then checked:
# every library of the program and its Qt plugins is found, and the program starts, draws its window and quits
# (under Xvfb, --screenshot). CI job smoke:packages; by hand in a container: sh packaging/linux/smoke.sh <kind> <channel>
# [file], with a local file, or with CI_API_V4_URL, CI_PROJECT_ID and CI_JOB_TOKEN (or PRIVATE_TOKEN) to download it.
#   kind     deb (Ubuntu, Debian), rpm (Fedora) or arch
#   channel  nightly or a tag (v0.1.12): the name of the files in the package registry (packaging/linux/package.sh)
set -eu
kind="$1"
channel="$2"
file="${3:-}"

case "$kind" in
  deb) name="resin-slicer-$channel-amd64.deb" ;;
  rpm) name="resin-slicer-$channel-x86_64.rpm" ;;
  arch) name="resin-slicer-$channel-x86_64.pkg.tar.zst" ;;
  *) echo "kind: deb, rpm or arch"; exit 2 ;;
esac

# curl to download, the only thing added to the clean system besides the package and what it depends on
if [ -z "$file" ]; then
  if ! command -v curl >/dev/null; then
    case "$kind" in
      deb) apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends curl ca-certificates ;;
      rpm) dnf install -y -q curl ;;
      arch) pacman -Sy --noconfirm --needed curl ;;
    esac
  fi
  if [ -n "${CI_JOB_TOKEN:-}" ]; then auth="JOB-TOKEN: $CI_JOB_TOKEN"; else auth="PRIVATE-TOKEN: ${PRIVATE_TOKEN:-}"; fi
  url="${CI_API_V4_URL}/projects/${CI_PROJECT_ID}/packages/generic/resin-slicer/$channel/$name"
  echo "downloading $url"
  curl --fail -sS -L --header "$auth" -o "$name" "$url"
  file="$name"
fi
case "$file" in /*) ;; *) file="$PWD/$file" ;; esac
ls -l "$file"

# the package manager resolves the dependencies of the package (nfpm.yaml), as on a user's machine
case "$kind" in
  deb) apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends "$file" ;;
  rpm) dnf install -y -q "$file" ;;
  arch) pacman -Sy --noconfirm && pacman -U --noconfirm "$file" ;;
esac

root=/opt/resin-slicer/usr
[ -x "$root/bin/resin_slicer" ] || { echo "no $root/bin/resin_slicer"; exit 1; }
command -v resin_slicer >/dev/null || { echo "resin_slicer is not on PATH"; exit 1; }

# every library the program, its own Qt libraries, plugins and helpers need: a missing one is a dependency that
# nfpm.yaml does not name for this family (as libXi and libcups once were)
missing=$(find "$root" -type f \( -name '*.so' -o -name '*.so.*' -o -perm -u+x \) | while read -r f; do
  ldd "$f" 2>/dev/null | grep 'not found' | sed "s|^[[:space:]]*|$f: |"
done)
if [ -n "$missing" ]; then
  echo "libraries not found:"
  echo "$missing"
  exit 1
fi
echo "all libraries found"

# the program itself, on an X server in memory with the xcb plugin users run it with (the package has no offscreen
# platform): its window drawn and saved, then it quits. Xvfb comes after the check of the libraries, so what it pulls
# in hides nothing there. Settings and user data in this folder, not in the home of root; Qt WebEngine as root needs
# its sandbox off
case "$kind" in
  deb) DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends xvfb ;;
  rpm) dnf install -y -q xorg-x11-server-Xvfb ;;
  arch) pacman -S --noconfirm --needed xorg-server-xvfb ;;
esac
Xvfb :99 -screen 0 1920x1080x24 -nolisten tcp >xvfb.log 2>&1 &
xvfb=$!
i=0
while [ ! -e /tmp/.X11-unix/X99 ] && [ "$i" -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
[ -e /tmp/.X11-unix/X99 ] || { echo "Xvfb did not start"; cat xvfb.log; exit 1; }
export DISPLAY=:99 QT_QPA_PLATFORM=xcb LIBGL_ALWAYS_SOFTWARE=1 QTWEBENGINE_DISABLE_SANDBOX=1
export RS_SETTINGS_FILE="$PWD/smoke-settings.ini" RS_USER_DIR="$PWD/smoke-user"
rm -f smoke.png
rc=0
timeout 180 resin_slicer --screenshot "$PWD/smoke.png" || rc=$?
kill "$xvfb" 2>/dev/null || true
[ "$rc" -eq 0 ] || { echo "resin_slicer exited with $rc"; exit 1; }
[ -s smoke.png ] || { echo "resin_slicer quit without its screenshot"; exit 1; }
ls -l smoke.png
echo "smoke test passed: $kind $channel"
