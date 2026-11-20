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

source "$base/common/config/addresses/conf-addr.sh"

bash "$base/scripts/build-minsizerel.sh"

# Here we have two options: Either flash using .elf's or .bin's. Elfs contain their addresses already, bins do not.
# In this case we use bins because pre-verifying does not work correctly with elfs, probably because we are flashing
# multiple elfs which may be overlapping on non-flash memory addresses.
# (pre-verifying means checking the flash if it already contains the binary to be flashed and, if yes, skipping the flashing)
# (verifying means checking if the binary got flashed correctly after flashing)
# Additionally, erase sections used for FMC Sealing to ensure a fresh start. This is done by writing 0xFF bytes to flash
# because the STM32 for some reason does not support the 'openocd -c "flash erase_address ..."' command
openocd -f "$base/st_nucleo_l4.cfg" \
  -c "program \"$base/active-rot/cmake-build-minsizerel-arm-none-eabi/active-rot.bin\" preverify verify $active_rot_code_start" \
  -c "program \"$base/app/cmake-build-minsizerel-arm-none-eabi/app.bin\" preverify verify $app_code_start" \
  -c reset -c shutdown