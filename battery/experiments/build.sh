#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/{home,tmp,research}
source env.sh
"$CXX" "$CXXFLAGS" -Wall -Wextra -Werror -std=c++20 -O2 -fstack-protector-strong \
    -fPIE -pie -Wl,-z,relro,-z,now experiments/rebc.cpp -L"$SDK/lib/x86_64-linux-gnu" \
    -L/lib/x86_64-linux-gnu -l:libcrypto.so.3 -o build/research/rebc
build/research/rebc --test
