#!/bin/bash

set -e

export CMAKE_BUILD_TYPE=MinSizeRel

# this part parses the path to this script and uses it to find the absolute path of the repository root
prg=$0
if [ ! -e "$prg" ]; then
  case $prg in
    (*/*) exit 1;;
    (*) prg=$(command -v -- "$prg") || exit;;
  esac
fi
base=$(
  cd -P -- "$(dirname -- "$prg")" && pwd -P
) || exit
prg=$base/$(dirname -- "$prg") || exit
# currently $base points to the folder containing this script, change to the repository root
base="$(dirname "$base")"


app_build="$base/app/cmake-build-minsizerel-arm-none-eabi"
mkdir -p "$app_build"
cd "$app_build"
cmake -G Ninja "$base/app"
cmake --build . --target app.elf -j 6
active_rot_build="$base/active-rot/cmake-build-minsizerel-arm-none-eabi"
mkdir -p "$active_rot_build"
cd "$active_rot_build"
cmake -G Ninja "$base/active-rot"
cmake --build . --target active-rot.elf -j 6