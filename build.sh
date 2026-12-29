#!/bin/sh
# Builds the test program and the 3DS app (run from the devkitPro shell)
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}; export DEVKITARM=${DEVKITARM:-$DEVKITPRO/devkitARM}; export PATH=$DEVKITARM/bin:$DEVKITPRO/tools/bin:$PATH
cd "$(dirname "$0")/src/port" && sh test/build.sh && make
