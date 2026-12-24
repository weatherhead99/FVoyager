# Builds and tests FVoyager on Fedora 45 with distro packages (the same
# recipe as the Linux CI job). Works with podman (and docker).
#
#   podman build -t fvoyager .                                  # build + C++ tests
#   podman build -t fvoyager --build-arg PYTHON_TESTS=1 .       # also the Python client tests
#   podman build --target artifacts -o out .                    # copy the install tree to ./out
#
# See "Building in a container" in README.md for running the GUI from the image.

ARG BASE_IMAGE=docker.io/library/fedora:45

# --- build -------------------------------------------------------------------
FROM ${BASE_IMAGE} AS build

# git/tar/gzip: CMake FetchContent (DIPlib).
# python3-pip: only for the Python client tests (PYTHON_TESTS=1).
# libcurl-devel: cfitsio links libcurl, and its CMake/pkg-config files can
# name libcurl.so, which only the -devel package installs.
RUN dnf -y install --setopt=install_weak_deps=False \
      git tar gzip cmake ninja-build gcc-c++ pkgconf-pkg-config \
      qt6-qtbase-devel qwt-qt6-devel \
      cfitsio-devel libcurl-devel hdf5-devel wcslib-devel tomlplusplus-devel ceres-solver-devel \
      zeromq-devel cppzmq-devel \
      protobuf-devel python3-pip \
 && dnf clean all

WORKDIR /src
COPY . .

# Release build installed into /opt/fvoyager. FV_WARNINGS_AS_ERRORS=ON turns
# FVoyager's own warnings into errors (third-party headers are not affected).
ARG CMAKE_ARGS="-DFV_WARNINGS_AS_ERRORS=OFF"
RUN cmake --preset linux-release -DCMAKE_INSTALL_PREFIX=/opt/fvoyager ${CMAKE_ARGS} \
 && cmake --build --preset linux-release \
 && cmake --install build/linux-release

# Tests run without a display.
ENV QT_QPA_PLATFORM=offscreen
RUN ctest --preset linux-release

ARG PYTHON_TESTS=0
RUN if [ "${PYTHON_TESTS}" = "1" ]; then \
      python3 -m venv /opt/venv \
      && /opt/venv/bin/pip install --no-cache-dir -e "./python[test]" \
      && /opt/venv/bin/python -m pytest -q -p no:cacheprovider python/tests; \
    fi

# Every library the installed app needs must resolve (e.g. a fetched DIPlib).
RUN if ldd /opt/fvoyager/bin/fvoyager /opt/fvoyager/lib*/fvoyager/plugins/*.so | grep 'not found'; then exit 1; fi \
 && /opt/fvoyager/bin/fvoyager --self-test \
 && /opt/fvoyager/bin/fvoyager --list-plugins

# For running the GUI from the image: Qt's Wayland plugin and a font. Not
# needed to build, so a failure here only warns.
RUN dnf -y install --setopt=install_weak_deps=False qt6-qtwayland dejavu-sans-fonts \
 || echo "warning: GUI runtime packages not installed; the GUI may not start in this image"; \
    dnf clean all

ENV PATH=/opt/fvoyager/bin:${PATH}
# Unset the test default so the GUI uses the forwarded display.
ENV QT_QPA_PLATFORM=
CMD ["fvoyager"]

# --- artifacts: just the install tree, for `podman build -o` ------------------
FROM scratch AS artifacts
COPY --from=build /opt/fvoyager /

# The default target is the build image (it can run the GUI).
FROM build
