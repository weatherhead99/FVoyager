# Builds and tests FVoyager on openSUSE Tumbleweed with distro packages (the
# same recipe as the Linux CI job). Works with podman (and docker).
#
#   podman build -t fvoyager .                                  # build + C++ tests
#   podman build -t fvoyager --build-arg PYTHON_TESTS=1 .       # also the Python client tests
#   podman build --target artifacts -o out .                    # copy the install tree to ./out
#
# See "Building in a container" in README.md for running the GUI from the image.

ARG BASE_IMAGE=registry.opensuse.org/opensuse/tumbleweed:latest

# --- build -------------------------------------------------------------------
FROM ${BASE_IMAGE} AS build

# git/tar/gzip: CMake FetchContent (DIPlib, pybind11, cppzmq if not packaged).
# libcurl-devel: openSUSE's cfitsio links libcurl, and its CMake/pkg-config
# files name libcurl.so, which only the -devel package installs.
# libceres-devel (Ceres Solver) comes from the openSUSE science repository.
RUN zypper --non-interactive addrepo --refresh https://download.opensuse.org/repositories/science/openSUSE_Tumbleweed/science.repo \
 && zypper --non-interactive --gpg-auto-import-keys refresh \
 && zypper --non-interactive install --no-recommends \
      git tar gzip cmake ninja gcc-c++ pkg-config \
      qt6-base-devel qwt6-qt6-devel \
      cfitsio-devel libcurl-devel hdf5-devel wcslib-devel tomlplusplus-devel libceres-devel \
      zeromq-devel cppzmq-devel \
      protobuf-devel python3-devel python3-pip \
 && zypper clean --all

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
RUN zypper --non-interactive install --no-recommends qt6-wayland dejavu-fonts \
 || echo "warning: GUI runtime packages not installed; the GUI may not start in this image"; \
    zypper clean --all

ENV PATH=/opt/fvoyager/bin:${PATH}
# Unset the test default so the GUI uses the forwarded display.
ENV QT_QPA_PLATFORM=
CMD ["fvoyager"]

# --- artifacts: just the install tree, for `podman build -o` ------------------
FROM scratch AS artifacts
COPY --from=build /opt/fvoyager /

# The default target is the build image (it can run the GUI).
FROM build
