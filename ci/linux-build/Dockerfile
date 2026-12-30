# The image of build:linux (.gitlab-ci.yml): Ubuntu 22.04 (an old glibc, so the program runs on newer systems too)
# with the build tools, the libraries Qt and its WebEngine load, and Qt 6.8.3 in /opt/qt/6.8.3/gcc_64. The job
# build:image makes it and puts it into the Container Registry of the project, so build:linux no longer spends
# ~5.5 minutes on apt and aqt. After any change here, give LINUX_BUILD_IMAGE in .gitlab-ci.yml a new tag:
# build:image does not replace a tag made from another version of this file.
FROM ubuntu:22.04@sha256:f8094bc50f643efc04935a4bc01e4050c7e117cfaefc6653c8215aa876f7762f

ARG QT_VERSION=6.8.3
ARG AQT_VERSION=3.3.0
ENV DEBIAN_FRONTEND=noninteractive \
    QT_DIR=/opt/qt/${QT_VERSION}/gcc_64

RUN apt-get update -qq \
 && apt-get install -y -qq --no-install-recommends build-essential cmake ninja-build python3-pip wget curl file \
      ca-certificates git zstd libgl1-mesa-dev libegl1-mesa-dev libglib2.0-0 libfontconfig1 libfreetype6 libdbus-1-3 \
      libxkbcommon0 libxkbcommon-x11-0 libx11-xcb1 libxcb-cursor0 libxcb-icccm4 libxcb-image0 libxcb-keysyms1 \
      libxcb-randr0 libxcb-render-util0 libxcb-shape0 libxcb-xinerama0 libxcb-xkb1 \
      libnss3 libasound2 libcups2 libgbm1 libxi6 libxshmfence1 libxcomposite1 libxdamage1 libxrandr2 libxtst6 libxkbfile1 \
 && rm -rf /var/lib/apt/lists/*

# a mirror by name: download.qt.io sends Odessa to ftp.icm.edu.pl, which answers aqt with 403 ("corrupted" archives).
# aqt can hang after the downloads (EOFError in its logging thread): each try is cut at 10 minutes and judged by the
# files, not by its exit code
RUN pip3 install -q --no-cache-dir "aqtinstall==${AQT_VERSION}" \
 && for i in 1 2 3; do \
      timeout -k 30s 10m python3 -m aqt install-qt linux desktop "$QT_VERSION" linux_gcc_64 \
        -m qtwebengine qtwebchannel qtpositioning -b https://mirrors.dotsrc.org/qtproject -O /opt/qt \
        || echo "aqt try $i: exit $?"; \
      [ -x "/opt/qt/$QT_VERSION/gcc_64/bin/qmake" ] && [ -e "/opt/qt/$QT_VERSION/gcc_64/lib/libQt6WebEngineCore.so.6" ] && break; \
      [ "$i" = 3 ] && { echo "Qt install failed 3 times"; exit 1; }; \
      rm -rf /opt/qt; \
    done \
 && rm -rf /root/.cache aqtinstall.log

# build:linux compares this copy with the Dockerfile of its commit and stops if the image is older
COPY Dockerfile /etc/resin-slicer-build/Dockerfile

LABEL org.opencontainers.image.title="resin-slicer linux build" \
      org.opencontainers.image.source="https://gitlab.vorten.ru/so1er/resin-slicer"
