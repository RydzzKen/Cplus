#!/bin/sh
set -eu

REPO="RydzzKen/Cplus"
REF=${CPLUS_REF:-master}
REF_KIND=${CPLUS_REF_KIND:-branch}
workdir=

usage() {
    cat <<'EOF'
Usage: sh install.sh [--prefix PATH] [--branch REF | --tag TAG]

Build and install the latest C+ source from GitHub.
By default, installs to $PREFIX on Termux and $HOME/.local elsewhere.

  --prefix PATH   install under PATH (default: $PREFIX on Termux, ~/.local)
  --branch REF    build a branch (default: master; or set CPLUS_REF)
  --tag TAG       build a release tag such as v1.2 (or set CPLUS_REF with
                  CPLUS_REF_KIND=tag)
  -h, --help      show this help

Set CPLUS_ARCHIVE_URL to download a source archive from another URL.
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
        --branch)
            [ "$#" -ge 2 ] || fail "--branch requires a name"
            REF=$2
            REF_KIND=branch
            shift 2
            ;;
        --tag)
            [ "$#" -ge 2 ] || fail "--tag requires a name"
            REF=$2
            REF_KIND=tag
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
case $REF_KIND in
    branch|tag) ;;
    *) fail "CPLUS_REF_KIND must be 'branch' or 'tag'" ;;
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
if ! command -v pkg-config >/dev/null 2>&1 || ! pkg-config --exists libcrypto; then
    printf 'Note: OpenSSL development files were not found; C+ will build without hash/crypto support.\n'
fi
if ! command -v pkg-config >/dev/null 2>&1 || ! pkg-config --exists libssl; then
    printf 'Note: OpenSSL libssl development files were not found; C+ will build without TLS support in net.\n'
fi

umask 022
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
if [ -n "${CPLUS_ARCHIVE_URL:-}" ]; then
    url=$CPLUS_ARCHIVE_URL
else
    case $REF_KIND in
        branch) ref_path=heads ;;
        tag)    ref_path=tags ;;
    esac
    url="https://codeload.github.com/$REPO/tar.gz/refs/$ref_path/$REF"
fi
printf 'Downloading C+ (%s %s)...\n' "$REF_KIND" "$REF"
if [ "$downloader" = curl ]; then
    curl --fail --location --silent --show-error --retry 2 --output "$archive" "$url" ||
        fail "download failed"
else
    wget --quiet --output-document="$archive" "$url" || fail "download failed"
fi

tar -xzf "$archive" -C "$workdir" || fail "could not extract source archive"
source_dir=
for candidate in "$workdir"/*; do
    if [ -d "$candidate" ] && [ -f "$candidate/Makefile" ]; then
        source_dir=$candidate
        break
    fi
done
[ -n "$source_dir" ] || fail "source archive has an unexpected layout"

printf 'Building C+ with %s...\n' "$compiler"
CPLUS_SUPPRESS_INSTALL_PATH_WARNING=1 \
    make -C "$source_dir" CC="$compiler" PREFIX="$prefix" install ||
    fail "build or install failed; try a writable prefix such as --prefix \"$HOME/.local\""

installed=$prefix/bin/cplus
[ -x "$installed" ] || fail "the installed binary '$installed' is missing"
if ! "$installed" -v >/dev/null 2>&1; then
    fail "the installed binary '$installed' cannot run; check its shared library dependencies"
fi

printf 'C+ installed at %s\n' "$installed"
resolved=$(command -v cplus 2>/dev/null || true)
if [ -n "$resolved" ]; then
    resolved_real=$(readlink -f "$resolved" 2>/dev/null || printf '%s' "$resolved")
    installed_real=$(readlink -f "$installed" 2>/dev/null || printf '%s' "$installed")
    if [ "$resolved_real" != "$installed_real" ]; then
        printf 'Warning: the "cplus" found in PATH is %s, not %s.\n' "$resolved" "$installed"
        printf '         Run "hash -r" and put %s/bin before the other location in PATH.\n' "$prefix"
    fi
else
    printf 'Add this to your shell config: export PATH="%s/bin:$PATH"\n' "$prefix"
fi
