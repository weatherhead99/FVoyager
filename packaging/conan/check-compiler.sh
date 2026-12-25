#!/usr/bin/env bash
# Stops with an error when this machine's compiler is not the one a Conan
# profile in packaging/conan pins (compiler and compiler.version).
#
#   packaging/conan/check-compiler.sh packaging/conan/windows-msvc
#
# The profiles name the compiler rather than detecting it, so that Conan
# picks the same binaries on every run. When the CI image moves to a newer
# compiler, the profile would quietly go on claiming the old one; this check
# makes that a deliberate change instead (update the profile, the lockfile
# and with them the cache keys).
set -euo pipefail

profile=${1:?usage: $0 <profile>}

setting() {   # setting <file> <name>: the value of name=... under [settings]
    sed -n "/^\[settings\]/,/^\[/s/^$2=//p" "$1" | tr -d '\r' | head -n1
}

want_compiler=$(setting "$profile" compiler)
want_version=$(setting "$profile" compiler.version)

conan profile detect --name fv-detected --force > /dev/null 2>&1
detected=$(conan profile path fv-detected)
got_compiler=$(setting "$detected" compiler)
got_version=$(setting "$detected" compiler.version)

echo "Profile $profile: $want_compiler $want_version; this machine: $got_compiler $got_version"
if [[ "$got_compiler" != "$want_compiler" || "$got_version" != "$want_version" ]]; then
    echo "::error::The compiler here ($got_compiler $got_version) is not the one $profile names" \
         "($want_compiler $want_version). Update the profile and its lockfile, or select" \
         "the profile's compiler on this machine." >&2
    exit 1
fi
