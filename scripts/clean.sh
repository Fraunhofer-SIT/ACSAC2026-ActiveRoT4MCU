#!/bin/bash

set -e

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

cd "$base/app"
rm -rf cmake-build-*
cd "$base/active-rot"
rm -rf cmake-build-*