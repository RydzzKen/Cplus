#!/bin/sh
set -eu

REPO="RydzzKen/Cplus"
REF=${CPLUS_REF:-master}
workdir=

usage() {
    cat <<'EOF'
Usage: sh install.sh [--prefix PATH]

Build and install the latest C+ source from GitHub.
By default, installs to $PREFIX on Termux and $HOME/.local elsewhere.
Set CPLUS_REF to choose a branch, for example: CPLUS_REF=master sh install.sh
EOF
}

fail() {
    printf 'cplus installer: %s\n' "$*" >&2
    exit 1
}

cleanup() {
    if [ -n "$workdir" ] && [ -d "$workdir" ]; then
        rm -rf "$workdir"
    fi
}

make_temp_dir() {
    base=$1
    [ -d "$base" ] && [ -w "$base" ] || return 1
    base=${base%/}
    [ -n "$base" ] || base=/
    workdir=$(mktemp -d "$base/cplus-install.XXXXXX" 2>/dev/null) || {
        workdir=
        return 1
    }
}

case ${1:-} in
    -h|--help)
        usage
        exit 0
        ;;
esac

prefix=${CPLUS_INSTALL_PREFIX:-}
if [ -z "$prefix" ]; then
    case ${PREFIX:-} in
        */com.termux/files/usr) prefix=$PREFIX ;;
        *) prefix=${HOME:-}/.local ;;
    esac
fi

while [ "$#" -gt 0 ]; do
    case $1 in
        --prefix)
            [ "$#" -ge 2 ] || fail "--prefix requires a path"
            prefix=$2
            shift 2
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            fail "unknown option: $1 (try --help)"
            ;;
    esac
done

[ -n "${HOME:-}" ] || fail "HOME is not set"
case $prefix in
    /*) ;;
    *) fail "install prefix must be an absolute path: $prefix" ;;
esac
case $REF in
    ""|/*|*/|*..*|*[!a-zA-Z0-9._/-]*)
        fail "invalid CPLUS_REF '$REF'"
        ;;
esac

for tool in make tar install mktemp; do
    command -v "$tool" >/dev/null 2>&1 || fail "required command '$tool' is missing"
done
if command -v gcc >/dev/null 2>&1; then
    compiler=gcc
elif command -v clang >/dev/null 2>&1; then
    compiler=clang
elif command -v cc >/dev/null 2>&1; then
    compiler=cc
else
    fail "a C compiler is required (gcc or clang)"
fi
if command -v curl >/dev/null 2>&1; then
    downloader=curl
elif command -v wget >/dev/null 2>&1; then
    downloader=wget
else
    fail "curl or wget is required to download C+"
fi
if ! command -v pkg-config >/dev/null 2>&1 || ! pkg-config --exists libcurl; then
    printf 'Note: libcurl development files were not found; C+ will build without HTTP support.\n'
fi

umask 077
if [ -n "${TMPDIR:-}" ] && make_temp_dir "$TMPDIR"; then
    :
else
    fallback=${HOME}/.cache/cplus/tmp
    mkdir -p "$fallback" || fail "cannot create temporary directory '$fallback'"
    make_temp_dir "$fallback" || fail "cannot create a writable temporary directory"
fi
trap cleanup 0
trap 'exit 1' HUP INT TERM

archive=$workdir/cplus.tar.gz
url="https://codeload.github.com/$REPO/tar.gz/refs/heads/$REF"
printf 'Downloading C+ (%s)...\n' "$REF"
if [ "$downloader" = curl ]; then
    curl --fail --location --silent --show-error --retry 2 --output "$archive" "$url" ||
        fail "download failed"
else
    wget --quiet --output-document="$archive" "$url" || fail "download failed"
fi

tar -xzf "$archive" -C "$workdir" || fail "could not extract source archive"
set -- "$workdir"/Cplus-*
source_dir=$1
[ -d "$source_dir" ] && [ -f "$source_dir/Makefile" ] ||
    fail "source archive has an unexpected layout"

printf 'Building C+ with %s...\n' "$compiler"
make -C "$source_dir" CC="$compiler" PREFIX="$prefix" install ||
    fail "build or install failed; try a writable prefix such as --prefix \"$HOME/.local\""

printf 'C+ installed at %s/bin/cplus\n' "$prefix"
case :${PATH:-}: in
    *:"$prefix/bin":*) ;;
    *) printf 'Add this to your shell config if needed: export PATH="%s/bin:$PATH"\n' "$prefix" ;;
esac
