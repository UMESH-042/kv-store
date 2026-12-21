#!/usr/bin/env bash
# Optional reproduction of the Linux x86-64 reference build from classic-level 3.0.0.
# The usual "make build/compare" uses the system LevelDB package instead.
set -euo pipefail
cd "$(dirname "$0")/.."
export ldb
ldb=$(realpath "${1:?pass the path to classic-level/deps/leveldb/leveldb-1.20}")
test -f "$ldb/include/leveldb/value_sink.h"
export crc=${2:-sse42}
case "$crc" in sse42|portable) ;; *) echo "Use sse42 or portable" >&2; exit 1 ;; esac
mkdir -p build
objects=$(mktemp -d build/level-XXXXXXXX)
(
    cd "$objects"
    for file in "$ldb"/{db,table,port,util}/*.cc; do
        case "$file" in
            *_test.cc|*/db_bench.cc|*/leveldbutil.cc|*/testutil.cc|*/testharness.cc|*/c.cc) continue ;;
        esac
        printf '%s\0' "$file"
    done | xargs -0 -n1 -P4 bash -ec '
        extra=()
        if [[ "$0" == */port_posix_sse.cc && "$crc" == sse42 ]]; then
            extra=(-msse4.2 -DLEVELDB_PLATFORM_POSIX_SSE)
        fi
        g++ -O2 -DNDEBUG -std=c++17 -pthread -DOS_LINUX -DLEVELDB_PLATFORM_POSIX \
            -I"$ldb" -I"$ldb/include" "${extra[@]}" -c "$0"'
    ar rcs libleveldb.a ./*.o
)
make -B build/compare LEVELDB_CPPFLAGS="-DKV_CLASSIC_LEVEL -isystem \"$ldb/include\"" \
    LEVELDB_LIBS="$objects/libleveldb.a"
mv build/compare "build/compare-$crc"
echo "Built build/compare-$crc"
