#!/usr/bin/env bash
# The Linux files of a release, from build/ (made with Qt in $QT_DIR): an AppDir with the program, its data and its
# own Qt (linuxdeploy), the AppImage from it, and .deb, .rpm and Arch packages of the same AppDir (nfpm).
# With $CHANNEL (a tag, or nightly on main) they are named after it and put into the package registry of the project.
set -euo pipefail
cd "$(dirname "$0")/../.."

channel="${CHANNEL:-dev}"
if [ -n "${CI_COMMIT_TAG:-}" ]; then
  export VERSION="${CI_COMMIT_TAG#v}"
else  # the version of CMakeLists.txt as a prerelease: the next release, or a tag of it, counts as newer
  base=$(sed -n 's/^project(resin_slicer VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
  stamp=$(date -u -d "${CI_COMMIT_TIMESTAMP:-now}" +%Y%m%d%H%M)
  export VERSION="$base-$channel.$stamp.g${CI_COMMIT_SHORT_SHA:-local}"  # g: a hash of digits alone may start with 0
fi
echo "version $VERSION"
name="resin-slicer-$channel"
tools="$PWD/.packaging-tools"
mkdir -p "$tools"

# the AppDir: the program next to its data, as on Windows (it reads printers/, supports/... next to itself)
rm -rf AppDir
mkdir -p AppDir/usr/bin
cp build/bin/resin_slicer AppDir/usr/bin/
cp -r build/bin/printers build/bin/supports build/bin/lang build/bin/lychee build/bin/feedback build/bin/fonts AppDir/usr/bin/

fetch() { [ -f "$tools/$2" ] || wget -q -O "$tools/$2" "$1"; chmod +x "$tools/$2"; }
fetch https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage linuxdeploy
fetch https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-x86_64.AppImage linuxdeploy-plugin-qt
export PATH="$tools:$PATH" APPIMAGE_EXTRACT_AND_RUN=1
export QMAKE="$QT_DIR/bin/qmake" LD_LIBRARY_PATH="$QT_DIR/lib:${LD_LIBRARY_PATH:-}"
export EXTRA_QT_MODULES="svg" EXTRA_QT_PLUGINS="iconengines;imageformats"
export OUTPUT="$name-x86_64.AppImage"
linuxdeploy --appdir AppDir -e AppDir/usr/bin/resin_slicer -d packaging/linux/resin_slicer.desktop \
  -i packaging/linux/resin_slicer.png --plugin qt --output appimage

# the packages: the same AppDir under /opt
if [ ! -x "$tools/nfpm" ]; then
  wget -q -O "$tools/nfpm.tar.gz" https://github.com/goreleaser/nfpm/releases/download/v2.40.0/nfpm_2.40.0_Linux_x86_64.tar.gz
  tar -xzf "$tools/nfpm.tar.gz" -C "$tools" nfpm
fi
nfpm package -f packaging/linux/nfpm.yaml -p deb -t "$name-amd64.deb"
nfpm package -f packaging/linux/nfpm.yaml -p rpm -t "$name-x86_64.rpm"
nfpm package -f packaging/linux/nfpm.yaml -p archlinux -t "$name-x86_64.pkg.tar.zst"
ls -la "$name"-*

files=("$name-x86_64.AppImage" "$name-amd64.deb" "$name-x86_64.rpm" "$name-x86_64.pkg.tar.zst")
if [ "$channel" = nightly ]; then  # what the nightly channel of the program reads (app/UpdateCore.h); sent last
  python3 -c 'import json, os, sys; json.dump({"version": os.environ["VERSION"], "commit": os.environ.get("CI_COMMIT_SHA", ""),
    "date": os.environ.get("CI_COMMIT_TIMESTAMP", ""), "title": os.environ.get("CI_COMMIT_TITLE", ""),
    "files": sys.argv[1:]}, sys.stdout)' "${files[@]}" > nightly-linux.json
  files+=(nightly-linux.json)
fi

# GitLab CI: into the package registry. GitHub Actions (.github/workflows/build.yml) publishes the files itself
if [ -n "${CHANNEL:-}" ] && [ -n "${CI_JOB_TOKEN:-}" ]; then
  for f in "${files[@]}"; do
    curl --fail -sS --header "JOB-TOKEN: $CI_JOB_TOKEN" --upload-file "$f" "$PACKAGE_BASE/$f"
    echo
  done
fi
