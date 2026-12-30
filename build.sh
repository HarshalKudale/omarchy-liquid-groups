#!/bin/bash
# For working on it: builds build/liquid.so (or testkit) for test/.
#   LIQUID_BUILDER=<distrobox> ./build.sh [liquid|testkit]
cd "$(dirname "$(readlink -f "$0")")" || exit 1
for target in "${@:-liquid}"; do
  bin/liquid-groups build "$PWD/build/$target.so" "$target" || exit 1
  echo "built build/$target.so"
done
