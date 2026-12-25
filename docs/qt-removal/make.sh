#!/bin/sh
# make with the settings for this work. JOBS and BUILD can be set in the environment.
cd "$(dirname "$0")/../.."
export PATH="/opt/homebrew/bin:$PATH"
exec make DEPENDENCIES_CHECK=off DOWNLOAD_GAMEPACKS=no INSTALL_DLLS=no BUILD="${BUILD:-debug}" SLANGC="${SLANGC:-slangc}" -j"${JOBS:-2}" "$@"
