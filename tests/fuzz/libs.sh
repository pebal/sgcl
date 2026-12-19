# The libraries a harness's oracle needs, read from its includes (sourced
# by run.sh, run_all.sh and memory_replay.sh): <openssl/...> (Homebrew's openssl@3),
# <zlib.h>, <bzlib.h>, <lzma.h> (Homebrew's xz), <unicode/...> (Homebrew's
# icu4c), <pcre2.h> (Homebrew's pcre2, with SGCL_FUZZ_PCRE2 defined, which
# turns the oracle on), <brotli/...>, <webp/...>, <zstd.h>, <lz4*.h>
# (Homebrew's brotli, webp, zstd, lz4), <png.h> (Homebrew's libpng),
# <jpeglib.h> (Homebrew's jpeg-turbo), <gif_lib.h> (Homebrew's giflib),
# <blake3.h> (Homebrew's blake3);
# SGCL_FUZZ_LIBS, when set, is added to them.
#
#   libs=$(sgcl_fuzz_libs "$root/$src")
sgcl_fuzz_libs() {
    brew=${SGCL_BREW:-/opt/homebrew/opt}
    libs=${SGCL_FUZZ_LIBS:-}
    # the harness and the headers of tests/ it includes (an oracle's shared
    # reading, tests/codec/fuzz/libpng_oracle.h), read as one; the
    # repository is what comes before the path's last /tests/, as
    # sgcl_fuzz_memory_row cuts it (a checkout under a directory named
    # tests keeps its own)
    top=/$1
    top=${top%/tests/*}
    top=${top#/}
    top=${top:-.}
    set -- "$(cat "$1" $(sed -n 's|^#include <\(tests/[^>]*\)>.*|'"$top"'/\1|p' "$1"))"
    sgcl_fuzz_has() {
        printf '%s\n' "$1" | grep -q "$2"
    }
    if sgcl_fuzz_has "$1" '#include <openssl/'; then
        libs="$libs -I$brew/openssl@3/include -L$brew/openssl@3/lib -lcrypto"
    fi
    if sgcl_fuzz_has "$1" '#include <zlib.h>'; then
        libs="$libs -lz"
    fi
    if sgcl_fuzz_has "$1" '#include <bzlib.h>'; then
        libs="$libs -lbz2"
    fi
    if sgcl_fuzz_has "$1" '#include <lzma.h>'; then
        libs="$libs -I$brew/xz/include -L$brew/xz/lib -llzma"
    fi
    if sgcl_fuzz_has "$1" '#include <unicode/'; then
        libs="$libs -I$brew/icu4c/include -L$brew/icu4c/lib -licuuc -licui18n"
    fi
    if sgcl_fuzz_has "$1" '#include <pcre2.h>'; then
        libs="$libs -DSGCL_FUZZ_PCRE2 -I$brew/pcre2/include -L$brew/pcre2/lib -lpcre2-8"
    fi
    if sgcl_fuzz_has "$1" '#include <brotli/'; then
        libs="$libs -I$brew/brotli/include -L$brew/brotli/lib -lbrotlidec -lbrotlienc -lbrotlicommon"
    fi
    if sgcl_fuzz_has "$1" '#include <webp/'; then
        libs="$libs -I$brew/webp/include -L$brew/webp/lib -lwebp -lwebpdemux -lsharpyuv"
    fi
    if sgcl_fuzz_has "$1" '#include <zstd.h>'; then
        libs="$libs -I$brew/zstd/include -L$brew/zstd/lib -lzstd"
    fi
    if sgcl_fuzz_has "$1" '#include <lz4'; then
        libs="$libs -I$brew/lz4/include -L$brew/lz4/lib -llz4"
    fi
    if sgcl_fuzz_has "$1" '#include <jpeglib.h>'; then
        libs="$libs -I$brew/jpeg-turbo/include -L$brew/jpeg-turbo/lib -ljpeg"
    fi
    if sgcl_fuzz_has "$1" '#include <png.h>'; then
        libs="$libs -I$brew/libpng/include -L$brew/libpng/lib -lpng"
    fi
    if sgcl_fuzz_has "$1" '#include <gif_lib.h>'; then
        libs="$libs -I$brew/giflib/include -L$brew/giflib/lib -lgif"
    fi
    if sgcl_fuzz_has "$1" '#include <blake3.h>'; then
        libs="$libs -I$brew/blake3/include -L$brew/blake3/lib -lblake3"
    fi
    printf '%s\n' "$libs"
}

# The memory mode's bound of a harness (tests/fuzz/memory_bounds.txt, read
# by run.sh and memory_replay.sh) into the environment memory.cpp reads,
# each variable only when it is not set already. A row is keyed by the
# harness's module path, tests/<module>/fuzz/<name>_fuzz.cpp as
# <module>/<name> (compress/inflate, net/http/http_head). No two harnesses
# share a name (run.sh refuses a second one, DESIGN 1616); the key by path
# stays what the rows use. A row keyed by the bare name is the fallback, for
# a harness whose path has no module row:
#
#   sgcl_fuzz_memory_bounds "$root" "$src"
sgcl_fuzz_memory_bounds() {
    row=$(sgcl_fuzz_memory_row "$1/tests/fuzz/memory_bounds.txt" "$2")
    [ -n "$row" ] || return 0
    set -- $row
    : "${SGCL_FUZZ_MEMORY_UNIT:=$1}" "${SGCL_FUZZ_MEMORY_RATIO:=$2}" "${SGCL_FUZZ_MEMORY_TOTAL_RATIO:=$3}" "${SGCL_FUZZ_MEMORY_SLACK:=$4}"
    export SGCL_FUZZ_MEMORY_UNIT SGCL_FUZZ_MEMORY_RATIO SGCL_FUZZ_MEMORY_TOTAL_RATIO SGCL_FUZZ_MEMORY_SLACK
}

# The row of a harness in a bounds file (its unit, ratio, total_ratio and
# slack), by module path first, then by name; nothing when neither is listed.
# The module path is what follows the path's last /tests/ (as sgcl_fuzz_libs
# cuts it), relative or absolute:
#
#   sgcl_fuzz_memory_row tests/fuzz/memory_bounds.txt tests/compress/fuzz/inflate_fuzz.cpp
sgcl_fuzz_memory_row() {
    key=$(printf '/%s\n' "$2" | sed 's|.*/tests/||; s|/fuzz/|/|; s|_fuzz\.cpp$||')
    awk -v k="$key" -v n="$(basename "$2" _fuzz.cpp)" '
        $1 == k { print $2, $3, $4, $5; found = 1; exit }
        $1 == n && fallback == "" { fallback = $2 " " $3 " " $4 " " $5 }
        END { if (!found && fallback != "") print fallback }
    ' "$1"
}
