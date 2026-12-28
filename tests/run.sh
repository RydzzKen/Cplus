#!/bin/sh
# Test sederhana untuk C+.   Pemakaian: sh tests/run.sh [./cplus]
# - contoh di examples/ dibandingkan dengan tests/expected/NAMA.out
#   (kalau ada tests/expected/NAMA.in, itu dipakai sebagai stdin)
# - sisanya: flag, argumen, kalkulator mode CLI, dan pesan error

CPLUS=${1:-./cplus}
# Hindari test mengotori .cpcache/ repo (Fase 4); test cache khusus boleh override.
export CPLUS_NO_CACHE="${CPLUS_NO_CACHE:-1}"
cd "$(dirname "$0")/.." || exit 1
case "$CPLUS" in /*) ;; *) CPLUS="$PWD/${CPLUS#./}" ;; esac

pass=0
fail=0

ok()   { pass=$((pass + 1)); printf '  ok    %s\n' "$1"; }
bad()  { fail=$((fail + 1)); printf '  FAIL  %s\n' "$1"; [ -n "$2" ] && printf '        %s\n' "$2"; }

# expect_eq NAMA DIHARAPKAN DAPAT
expect_eq() {
    if [ "$2" = "$3" ]; then ok "$1"; else bad "$1" "diharapkan [$2] dapat [$3]"; fi
}

# expect_err NAMA POTONGAN_PESAN KODE_KELUAR PERINTAH...   (cek stderr + exit code)
expect_err() {
    name=$1; want=$2; code=$3; shift 3
    err=$("$@" 2>&1 >/dev/null); got=$?
    case "$err" in
        *"$want"*) [ "$got" -eq "$code" ] && ok "$name" || bad "$name" "exit $got, diharapkan $code" ;;
        *) bad "$name" "stderr tidak memuat [$want]: [$err]" ;;
    esac
}

# Deteksi fitur opsional untuk matriks build dengan/tanpa libcurl/OpenSSL/zlib.
if "$CPLUS" -e 'import "compression_native"; compression_native.gzip_compress("x")' >/dev/null 2>&1; then
    has_zlib=yes
else
    has_zlib=no
fi
if "$CPLUS" -e 'import "http"; http.get("http://127.0.0.1:1/")' 2>&1 | grep -q "without libcurl"; then
    has_curl=no
else
    has_curl=yes
fi
if "$CPLUS" -e 'import "crypto"; crypto.sha256("")' >/dev/null 2>&1; then
    has_crypto=yes
else
    has_crypto=no
fi

echo "== contoh di examples/"
for exp in tests/expected/*.out; do
    name=$(basename "$exp" .out)
    in=tests/expected/$name.in
    if [ "$name" = compression ] && [ "$has_zlib" != yes ]; then
        echo "  skip  compression.cp (build tanpa zlib)"
        continue
    fi
    if [ "$name" = data ]; then
        tmp=$(mktemp)
        out=$("$CPLUS" "examples/$name.cp" "$tmp" 2>&1 < /dev/null)
        rm -f "$tmp"
    elif [ -f "$in" ]; then out=$("$CPLUS" "examples/$name.cp" < "$in" 2>&1)
    else                  out=$("$CPLUS" "examples/$name.cp" 2>&1 < /dev/null); fi
    expect_eq "$name.cp" "$(cat "$exp")" "$out"
done

echo "== flag interpreter"
if sh -n install.sh; then ok "install.sh syntax"; else bad "install.sh syntax" "syntax error"; fi
expected_version="C+ v$(cat VERSION)"
expect_eq "install.sh help" "Usage: sh install.sh [--prefix PATH] [--branch REF | --tag TAG]" "$(sh install.sh --help | head -1)"
expect_eq "--version"  "$expected_version" "$("$CPLUS" --version)"
expect_eq "-v"         "$expected_version" "$("$CPLUS" -v)"
expect_eq "-e"         "3"       "$("$CPLUS" -e 'print(1 + 2)')"
expect_eq "--help"     "$expected_version" "$("$CPLUS" --help | head -1)"
expect_eq "__FILE__ skrip absolut" "$PWD/tests/fixtures/file_path.cp" \
    "$("$CPLUS" tests/fixtures/file_path.cp)"
expect_eq "__FILE__ per modul" "$PWD/tests/fixtures/file_path_mod.cp
$PWD/tests/fixtures/file_path_mod.cp
$PWD/tests/fixtures/file_path_main.cp" \
    "$("$CPLUS" tests/fixtures/file_path_main.cp)"
expect_eq "__FILE__ di -e" "<command line>" "$("$CPLUS" -e 'print(__FILE__)')"
expect_eq "__FILE__ di REPL" "yes" \
    "$(printf 'print(__FILE__)\nexit\n' | "$CPLUS" | grep -q '<repl>' && echo yes)"
expect_err "text.split pemisah kosong" "requires a non-empty separator" 1 \
    "$CPLUS" -e 'import "text"; print(text.split("a", ""))'
expect_err "text.replace pencarian kosong" "requires a non-empty search string" 1 \
    "$CPLUS" -e 'import "text"; print(text.replace("a", "", "b"))'
expect_err "regex pola tidak valid" "invalid pattern" 1 \
    "$CPLUS" -e 'import "regex"; regex.search("(", "x")'
expect_err "regex flag tidak dikenal" "unknown flag" 1 \
    "$CPLUS" -e 'import "regex"; regex.search("a", "a", "z")'
expect_err "regex teks ber-NUL" "without NUL bytes" 1 \
    "$CPLUS" -e 'import "regex"; import "crypto"; regex.search("a", crypto.hex_decode("00"))'
expect_eq "uuid.v4 bentuk" "36 4 rfc4122" \
    "$("$CPLUS" -e 'import "uuid"; let u = uuid.v4(); print(len(u), uuid.version(u), uuid.variant(u))')"
expect_eq "uuid.v7 versi" "7" \
    "$("$CPLUS" -e 'import "uuid"; print(uuid.version(uuid.v7()))')"
expect_eq "uuid.zero" "00000000-0000-0000-0000-000000000000" \
    "$("$CPLUS" -e 'import "uuid"; print(uuid.zero())')"
expect_err "uuid tipe argumen" "requires a string" 1 \
    "$CPLUS" -e 'import "uuid"; uuid.is_valid(1)'
expect_err "uuid jumlah argumen" "requires 0 argument(s)" 1 \
    "$CPLUS" -e 'import "uuid"; uuid.v4("x")'
expect_eq "binary endian dan repeat" "0000303900003039" \
    "$("$CPLUS" -e 'import "binary"; import "crypto"; print(crypto.hex_encode(binary.pack(">2I", 12345, 12345)))')"
expect_err "binary nilai di luar rentang" "out of range for format code 'B'" 1 \
    "$CPLUS" -e 'import "binary"; binary.pack("B", 256)'
expect_err "binary format tidak dikenal" "unknown format code" 1 \
    "$CPLUS" -e 'import "binary"; binary.pack(">Z", 1)'
expect_err "binary data terlalu pendek" "needs 4 byte(s)" 1 \
    "$CPLUS" -e 'import "binary"; binary.unpack(">I", "ab")'
expect_err "binary offset di luar data" "outside data" 1 \
    "$CPLUS" -e 'import "binary"; binary.unpack(">B", "a", 2)'
expect_eq "csv kutip dan escape" "a\"b c" \
    "$("$CPLUS" -e 'import "csv"; let r = csv.parse("\"a\"\"b\",c\n"); print(r[0][0], r[0][1])')"
expect_err "csv kutip tidak ditutup" "unterminated quoted field" 1 \
    "$CPLUS" -e 'import "csv"; csv.parse("\"abc\n")'
expect_err "csv delimiter sama dengan quote" "different from the delimiter" 1 \
    "$CPLUS" -e 'import "csv"; csv.parse("a", {"delimiter": "\""})'
csv_tmp=$(mktemp)
expect_eq "csv tulis dan baca file" "2 b 2" \
    "$("$CPLUS" -e "import \"csv\"; csv.write(\"$csv_tmp\", [[\"a\", \"b\"], [1, 2]]); let r = csv.read(\"$csv_tmp\"); print(len(r), r[0][1], r[1][1])")"
rm -f "$csv_tmp"

echo "== modul argparse"
expect_eq "argparse: tipe, inline, default, positional" "budi 20 2.5 true [a, b, c, x]" \
    "$("$CPLUS" -e 'import "argparse"
let p = argparse.create("demo")
argparse.add(p, "--nama", {"short": "-n", "required": true})
argparse.add(p, "--umur", {"type": "int"})
argparse.add(p, "--skor", {"type": "float", "default": 1.5})
argparse.add(p, "--verbose", {"type": "bool", "default": false})
let r = argparse.parse(p)
let v = r["values"]
print(v["--nama"], v["--umur"], v["--skor"], v["--verbose"], r["args"])' \
        --nama=budi --umur 20 --skor 2.5 --verbose a b -- c x)"
expect_eq "argparse: short flag dan default" "ani 1.5 false []" \
    "$("$CPLUS" -e 'import "argparse"
let p = argparse.create()
argparse.add(p, "--nama", {"short": "-n", "default": "anon"})
argparse.add(p, "--skor", {"type": "float", "default": 1.5})
argparse.add(p, "--verbose", {"type": "bool"})
let r = argparse.parse(p)
let v = r["values"]
print(v["--nama"], v["--skor"], v["--verbose"], r["args"])' -n ani)"
expect_eq "argparse: find_spec dan default" "--nama nil --nama" \
    "$("$CPLUS" -e 'import "argparse"
let p = argparse.create()
argparse.add(p, "--nama", {"short": "-n"})
print(argparse.find_spec(p, "-n")["name"], argparse.find_spec(p, "--tidak_ada"), p["specs"][0]["name"])')"
expect_eq "argparse: convert_value" "42 2.5 ab" \
    "$("$CPLUS" -e 'import "argparse"
print(argparse.convert_value("--i", {"type": "int"}, " 42 "), argparse.convert_value("--f", {"type": "float"}, "2.5e0"), argparse.convert_value("--s", {"type": "string"}, "ab"))')"
expect_eq "argparse: --help usage" \
    "$(printf 'Demo\nOptions:\n  -n, --nama <string>\tnama [required]\n  --verbose\tmode verbose\n  -h, --help\tShow this help message')" \
    "$("$CPLUS" -e 'import "argparse"
let p = argparse.create("Demo")
argparse.add(p, "--nama", {"short": "-n", "required": true, "help": "nama"})
argparse.add(p, "--verbose", {"type": "bool", "help": "mode verbose"})
argparse.parse(p)' --help 2>&1)"
expect_eq "argparse: --help keluar 0 sebelum required" "Options:
  --wajib <string>	[required]
  -h, --help	Show this help message" \
    "$("$CPLUS" -e 'import "argparse"
let p = argparse.create()
argparse.add(p, "--wajib", {"required": true})
argparse.parse(p)' -h 2>&1)"
expect_eq "argparse: custom help" "Pemakaian: app [opsi]
  --nama	nama pengguna
  --verbose	mode detail" \
    "$("$CPLUS" -e 'import "argparse"
let p = argparse.create()
argparse.add(p, "--nama", {"short": "-n", "help": "nama pengguna"})
argparse.add(p, "--verbose", {"type": "bool", "help": "mode detail"})
argparse.set_help(p, fn(parser) {
  let t = "Pemakaian: app [opsi]\n"
  for s in parser["specs"] {
    t = t + "  " + s["name"] + "\t" + s["help"] + "\n"
  }
  return t
})
argparse.parse(p)' --help 2>&1)"
expect_eq "argparse: usage memakai formatter" "CUSTOM" \
    "$("$CPLUS" -e 'import "argparse"
let p = argparse.create()
argparse.set_help(p, fn(parser) { return "CUSTOM" })
argparse.usage(p)')"
expect_eq "argparse: set_help nil mengembalikan template" "Options:
  -h, --help	Show this help message" \
    "$("$CPLUS" -e 'import "argparse"
let p = argparse.create()
argparse.set_help(p, fn(parser) { return "CUSTOM" })
argparse.set_help(p, nil)
argparse.usage(p)')"
expect_eq "argparse: formatter boleh memanggil usage" \
    "$(printf 'Options:\n  --x <string>\t\n  -h, --help\tShow this help message')" \
    "$("$CPLUS" -e 'import "argparse"
let p = argparse.create()
argparse.add(p, "--x")
argparse.set_help(p, fn(parser) { argparse.usage(parser); return "" })
argparse.parse(p)' -h 2>&1)"
expect_err "argparse: formatter return bukan string" "requires help formatter to return a string or nil" 1 \
    "$CPLUS" -e 'import "argparse"; let p = argparse.create(); argparse.set_help(p, fn(parser) { return 1 }); argparse.parse(p)' -h
expect_err "argparse: set_help butuh fungsi" "requires fn to be a function or nil" 1 \
    "$CPLUS" -e 'import "argparse"; let p = argparse.create(); argparse.set_help(p, 1)'
expect_err "argparse: jumlah argumen set_help" "argparse.set_help() requires 2 argument(s)" 1 \
    "$CPLUS" -e 'import "argparse"; let p = argparse.create(); argparse.set_help(p)'
expect_eq "argparse: error dapat ditangkap" "ditangkap" \
    "$("$CPLUS" -e 'import "argparse"
let p = argparse.create()
argparse.add(p, "--n", {"type": "int"})
try {
  argparse.parse(p)
} catch e {
  print("ditangkap")
}' --n x 2>&1)"
expect_err "argparse: flag tidak dikenal" "unknown flag: --nope" 1 \
    "$CPLUS" -e 'import "argparse"; let p = argparse.create(); argparse.parse(p)' --nope
expect_err "argparse: bool tidak menerima nilai inline" "bool flag --verbose does not accept a value" 1 \
    "$CPLUS" -e 'import "argparse"; let p = argparse.create(); argparse.add(p, "--verbose", {"type": "bool"}); argparse.parse(p)' --verbose=1
expect_err "argparse: flag butuh nilai" "--nama requires a value" 1 \
    "$CPLUS" -e 'import "argparse"; let p = argparse.create(); argparse.add(p, "--nama"); argparse.parse(p)' --nama
expect_err "argparse: int tidak valid" "requires an integer, not 'abc'" 1 \
    "$CPLUS" -e 'import "argparse"; let p = argparse.create(); argparse.add(p, "--n", {"type": "int"}); argparse.parse(p)' --n abc
expect_err "argparse: float tidak valid" "requires a float, not 'x'" 1 \
    "$CPLUS" -e 'import "argparse"; let p = argparse.create(); argparse.add(p, "--n", {"type": "float"}); argparse.parse(p)' --n x
expect_err "argparse: required belum diisi" "required flag not provided: --nama" 1 \
    "$CPLUS" -e 'import "argparse"; let p = argparse.create(); argparse.add(p, "--nama", {"required": true}); argparse.parse(p)'
expect_err "argparse: tipe tidak dikenal" "option 'type' must be" 1 \
    "$CPLUS" -e 'import "argparse"; let p = argparse.create(); argparse.add(p, "--x", {"type": "angka"})'
expect_err "argparse: p bukan parser" "parser created by argparse.create()" 1 \
    "$CPLUS" -e 'import "argparse"; argparse.parse({})'
expect_err "argparse: jumlah argumen parse" "argparse.parse() requires 1 argument(s)" 1 \
    "$CPLUS" -e 'import "argparse"; argparse.parse()'
expect_err "argparse: fungsi tidak ada" "has no function 'nope'" 1 \
    "$CPLUS" -e 'import "argparse"; argparse.nope()'
if [ "$has_zlib" = yes ]; then
    expect_eq "compression roundtrip gzip" "true" \
        "$("$CPLUS" -e 'import "compression_native"; let s = "abcabcabcabcabc"; print(compression_native.gzip_decompress(compression_native.gzip_compress(s)) == bytes(s))')"
    expect_err "compression level di luar batas" "level must be -1..9" 1 \
        "$CPLUS" -e 'import "compression_native"; compression_native.gzip_compress("x", 10)'
    expect_eq "compression data tidak valid" "nil" \
        "$("$CPLUS" -e 'import "compression_native"; print(compression_native.gzip_decompress("x"))')"
else
    echo "  skip  compression (build tanpa zlib)"
fi
expect_eq "logging filter level" "1 b" \
    "$("$CPLUS" -e 'import "logging"; let seen = []; let l = logging.get_logger("t", {"console": false}); l.add_handler(fn(e) { push(seen, e["message"]) }); l.set_level("error"); l.info("a"); l.error("b"); print(len(seen), seen[0])')"
expect_err "logging level tidak dikenal" "unknown level" 1 \
    "$CPLUS" -e 'import "logging"; logging.get_logger().set_level("fatal")'
expect_err "logging fields bukan dictionary" "fields must be a dictionary" 1 \
    "$CPLUS" -e 'import "logging"; let l = logging.get_logger("t", {"console": false}); l.info("x", 1)'
expect_eq "process.write tanpa newline" "ab" \
    "$("$CPLUS" -e 'import "process"; process.write("a"); process.write("b")')"
expect_eq "process.write_err" "err" \
    "$("$CPLUS" -e 'import "process"; process.write_err("err")' 2>&1 >/dev/null)"
expect_err "process.write teks string" "requires text to be a string" 1 \
    "$CPLUS" -e 'import "process"; process.write(1)'
expect_err "process.flush tanpa argumen" "requires 0 argument(s)" 1 \
    "$CPLUS" -e 'import "process"; process.flush("x")'

echo "== process spawn / pipeline =="
P_TMP=$(mktemp -d)
cat > "$P_TMP/basic.cp" << 'CP'
import "process"
let p = process.spawn(["/bin/sh", "-c", "printf out; printf err >&2; exit 3"])
if p == nil { error("spawn gagal: " + process.last_error()) }
let out = process.read(p, 64, 2000)
let err = process.read_err(p, 64, 2000)
let pid = process.pid(p)
let code = process.wait(p, 2000)
let closed = process.close(p)
print(str(out), str(err), code, pid > 0, closed)
CP
cat > "$P_TMP/stdin.cp" << 'CP'
import "process"
let p = process.spawn(["/bin/sh", "-c", "read line; printf 'got:%s' \"$line\""])
if p == nil { error("spawn gagal: " + process.last_error()) }
let n = process.write(p, "halo dunia\n")
let out = process.read(p, 64, 2000)
let code = process.wait(p, 2000)
let closed = process.close(p)
print(n, str(out), code, closed)
let again = process.read(p)
print(again == nil, process.last_error())
CP
cat > "$P_TMP/timeout.cp" << 'CP'
import "process"
let p = process.spawn(["/bin/sh", "-c", "sleep 5"])
if p == nil { error("spawn gagal: " + process.last_error()) }
let a = process.read(p, 8, 0)
print(a == nil, process.last_error())
let b = process.read(p, 8, 60)
print(b == nil, process.last_error())
let killed = process.kill(p)
let code = process.wait(p, 2000)
print(killed, code != nil)
print(process.close(p))
print(process.kill(p), process.last_error())
print(process.close(p), process.last_error())
CP
cat > "$P_TMP/spawn_error.cp" << 'CP'
import "process"
let bad = process.spawn(["/no/such/cplus-process-xyz"])
let e = process.last_error()
print(bad == nil, substr(e, 0, 6), len(e) > 6)
CP
cat > "$P_TMP/close.cp" << 'CP'
import "process"
let p = process.spawn(["/bin/sh", "-c", "sleep 5"])
if p == nil { error("spawn gagal: " + process.last_error()) }
let pid = process.pid(p)
print(process.close(p))
print(pid)
CP
cat > "$P_TMP/fork.cp" << 'CP'
import "process"
import "multiprocessing"
let p = process.spawn(["/bin/sh", "-c", "sleep 0.2; printf alive"])
if p == nil { error("spawn gagal: " + process.last_error()) }
let q = multiprocessing.Queue()
fn child(q) { q.put("child-ok") }
let mp = multiprocessing.Process(child, [q])
mp.start()
let msg = q.get(2000)
let joined = mp.join(2000)
let out = process.read(p, 64, 3000)
let code = process.wait(p, 2000)
let closed = process.close(p)
print(msg, joined, str(out), code, closed)
mp.close()
q.close()
CP
expect_eq "process.spawn stdout/stderr/wait" "out err 3 true true" \
    "$("$CPLUS" "$P_TMP/basic.cp")"
expect_eq "process.spawn stdin pipeline" "11 got:halo dunia 0 true
true closed" \
    "$("$CPLUS" "$P_TMP/stdin.cp")"
expect_eq "process timeout/would_block/kill" "true would_block
true timeout
true true
true
false closed
false closed" \
    "$("$CPLUS" "$P_TMP/timeout.cp")"
expect_eq "process spawn gagal" "true spawn: true" \
    "$("$CPLUS" "$P_TMP/spawn_error.cp")"
close_out=$("$CPLUS" "$P_TMP/close.cp" 2>&1)
close_rc=$?
close_pid=$(printf '%s\n' "$close_out" | tail -1)
if [ "$close_rc" -eq 0 ] && [ "$(printf '%s\n' "$close_out" | head -1)" = "true" ] &&
    [ -n "$close_pid" ] && ! kill -0 "$close_pid" 2>/dev/null; then
    ok "process.close menghentikan dan me-reap proses"
else
    bad "process.close menghentikan dan me-reap proses" "output=[$close_out] rc=$close_rc pid=$close_pid"
fi
expect_eq "process fork aman dari child" "child-ok true alive 0 true" \
    "$("$CPLUS" "$P_TMP/fork.cp")"
rm -rf "$P_TMP"

expect_eq "text.chars urutan UTF-8 invalid" "2 3 2 4" \
    "$("$CPLUS" -e 'import "text"; import "crypto"; print(len(text.chars(crypto.hex_decode("c080"))), len(text.chars(crypto.hex_decode("eda080"))), len(text.chars(crypto.hex_decode("f09f"))), len(text.chars(crypto.hex_decode("f4908080"))))')"
expect_eq "warna prompt REPL" "$expected_version - type 'exit' or press Ctrl+D to quit
$(printf '\033[36m')c+>$(printf '\033[0m') bye!" "$(printf 'exit\n' | "$CPLUS")"
expect_err "opsi tidak dikenal" "unknown option" 2 "$CPLUS" --nope
expect_err "-e tanpa kode"      "requires code"  2 "$CPLUS" -e
expect_err "install tanpa nama" "usage: cplus install [--no-deps] MODULE [MODULE...]" 2 "$CPLUS" install
expect_eq "install help" "Usage: cplus install [--no-deps] MODULE [MODULE...]" \
    "$("$CPLUS" install --help | head -1)"
expect_err "install opsi tidak dikenal" "unknown install option '--nope'" 2 \
    "$CPLUS" install --nope
expect_err "nama install invalid" "invalid module name" 2 "$CPLUS" install "../invalid"
expect_err "install banyak nama diterima" "invalid module name 'bad-name'" 2 \
    "$CPLUS" install "bad-name" "../invalid"
expect_eq "install mencoba semua nama" "cplus: invalid module name 'bad-name' (use an identifier: letters, numbers, '_')
cplus: invalid module name '../invalid' (use an identifier: letters, numbers, '_')" \
    "$("$CPLUS" install "bad-name" "../invalid" 2>&1)"
expect_eq "update help" "Usage: cplus update [--yes] [--force] [MODULE...]" \
    "$("$CPLUS" update --help | head -1)"
expect_err "update unknown option" "unknown update option '--nope'" 2 "$CPLUS" update --nope
update_home=$(mktemp -d)
expect_eq "update without tracked modules" "No registry-installed modules are tracked.
To update the C+ interpreter, run 'cplus upgrade'." \
    "$(HOME="$update_home" "$CPLUS" update)"
mkdir -p "$update_home/.local/share/cplus/modules"
printf 'print("local")\n' > "$update_home/.local/share/cplus/modules/harbor.cp"
expect_eq "update legacy module safely skips" \
    "Skipped harbor (install metadata missing; use --force to overwrite)" \
    "$(HOME="$update_home" "$CPLUS" update harbor)"
printf 'CPLUS-MODULES\t1\nharbor\t0.1.0\t0123456789abcdef0123456789abcdef01234567\t0000000000000000\n' \
    > "$update_home/.local/share/cplus/modules/.cplus-manifest"
expect_eq "update modified module safely skips" \
    "Skipped harbor (local modifications detected; use --force to overwrite)" \
    "$(HOME="$update_home" "$CPLUS" update)"
rm -rf "$update_home"
list_home=$(mktemp -d)
expect_eq "list kosong" "No modules are installed." \
    "$(HOME="$list_home" "$CPLUS" list)"
expect_eq "list help" "Usage: cplus list [--available]" \
    "$("$CPLUS" list --help | head -1)"
expect_err "list opsi tidak dikenal" "unknown list option '--nope'" 2 "$CPLUS" list --nope
expect_err "search tanpa kata" "usage: cplus search TERM" 2 "$CPLUS" search
mkdir -p "$list_home/.local/share/cplus/modules"
printf 'print("local")\n' > "$list_home/.local/share/cplus/modules/harbor.cp"
printf 'print("local")\n' > "$list_home/.local/share/cplus/modules/sqlite.cp"
printf 'CPLUS-MODULES\t1\nharbor\t0.3.0\t0123456789abcdef0123456789abcdef01234567\t0000000000000000\nsqlite\t0.1.0\t0123456789abcdef0123456789abcdef01234567\t0000000000000000\n' \
    > "$list_home/.local/share/cplus/modules/.cplus-manifest"
expect_eq "list terpasang" "Installed modules:
  - harbor 0.3.0
  - sqlite 0.1.0" \
    "$(HOME="$list_home" "$CPLUS" list)"
expect_err "update salah ketik: saran" "Did you mean 'harbor'? ('harbor' is already installed.)" 1 \
    env "HOME=$list_home" "$CPLUS" update harbur
expect_err "update jauh: daftar dikenal" "Known modules:" 1 \
    env "HOME=$list_home" "$CPLUS" update zzzunknown
# Manifest basi (#10): modul tercatat tapi file hilang. Bukan typo — tidak
# boleh ada saran "Did you mean", dan status harus cocok dengan `cplus list`.
stale_home=$(mktemp -d)
mkdir -p "$stale_home/.local/share/cplus/modules"
printf 'CPLUS-MODULES\t1\nharbor\t0.3.0\t0123456789abcdef0123456789abcdef01234567\t0000000000000000\n' \
    > "$stale_home/.local/share/cplus/modules/.cplus-manifest"
stale_out=$(HOME="$stale_home" "$CPLUS" update harbor 2>&1); stale_code=$?
case "$stale_out" in
    *"listed as installed but its files are missing"*"Run 'cplus install harbor' to restore it"*)
        [ "$stale_code" -eq 1 ] && ok "update manifest basi: pesan + exit 1" \
            || bad "update manifest basi: pesan + exit 1" "exit $stale_code" ;;
    *) bad "update manifest basi: pesan + exit 1" "$stale_out (exit $stale_code)" ;;
esac
case "$stale_out" in
    *"Did you mean"*) bad "update manifest basi: tanpa saran typo" "$stale_out" ;;
    *) ok "update manifest basi: tanpa saran typo" ;;
esac
stale_out=$(HOME="$stale_home" "$CPLUS" update zzzunknown 2>&1)
case "$stale_out" in
    *"(installed)"*) bad "update typo: manifest basi tidak ditandai installed" "$stale_out" ;;
    *"Known modules:"*) ok "update typo: manifest basi tidak ditandai installed" ;;
    *) bad "update typo: manifest basi tidak ditandai installed" "$stale_out" ;;
esac
rm -rf "$stale_home"
# uninstall: konfirmasi wajib di non-terminal tanpa --yes; dengan --yes file
# modul dan entri manifest dihapus; entri manifest basi dibersihkan (#10).
uninstall_home=$(mktemp -d)
mkdir -p "$uninstall_home/.local/share/cplus/modules"
printf 'print("local")\n' > "$uninstall_home/.local/share/cplus/modules/harbor.cp"
printf 'print("local")\n' > "$uninstall_home/.local/share/cplus/modules/sqlite.cp"
printf 'CPLUS-MODULES\t1\nharbor\t0.3.0\t0123456789abcdef0123456789abcdef01234567\t0000000000000000\nsqlite\t0.1.0\t0123456789abcdef0123456789abcdef01234567\t0000000000000000\n' \
    > "$uninstall_home/.local/share/cplus/modules/.cplus-manifest"
expect_eq "uninstall help" "Usage: cplus uninstall [--yes] MODULE [MODULE...]" \
    "$("$CPLUS" uninstall --help | head -1)"
expect_err "uninstall tanpa nama" "usage: cplus uninstall" 2 "$CPLUS" uninstall
expect_err "uninstall opsi tidak dikenal" "unknown uninstall option '--nope'" 2 \
    "$CPLUS" uninstall --nope harbor
expect_err "uninstall nama invalid" "invalid module name '../invalid'" 2 \
    env "HOME=$uninstall_home" "$CPLUS" uninstall --yes "../invalid"
expect_err "uninstall tanpa --yes di non-terminal" "requires confirmation in a terminal" 2 \
    env "HOME=$uninstall_home" "$CPLUS" uninstall harbor
if [ -f "$uninstall_home/.local/share/cplus/modules/harbor.cp" ]; then
    ok "uninstall tertolak: file tetap ada"
else
    bad "uninstall tertolak: file tetap ada" "harbor.cp terhapus"
fi
expect_eq "uninstall satu modul (-y)" \
    "Removed module 'harbor' ($uninstall_home/.local/share/cplus/modules/harbor.cp)" \
    "$(HOME="$uninstall_home" "$CPLUS" uninstall -y harbor)"
if [ ! -e "$uninstall_home/.local/share/cplus/modules/harbor.cp" ]; then
    ok "uninstall menghapus file modul"
else
    bad "uninstall menghapus file modul" "harbor.cp masih ada"
fi
expect_eq "uninstall membersihkan entri manifest" \
    "$(printf 'CPLUS-MODULES\t2\nsqlite\t0.1.0\t0123456789abcdef0123456789abcdef01234567\t0000000000000000\t\t\t0\t\t\t\t')" \
    "$(cat "$uninstall_home/.local/share/cplus/modules/.cplus-manifest")"
expect_eq "list setelah uninstall" "Installed modules:
  - sqlite 0.1.0" \
    "$(HOME="$uninstall_home" "$CPLUS" list)"
expect_err "uninstall salah ketik: saran" "Did you mean 'sqlite'?" 1 \
    env "HOME=$uninstall_home" "$CPLUS" uninstall --yes sqlit
expect_err "uninstall modul tidak ada" "module 'zzzunknown' is not installed" 1 \
    env "HOME=$uninstall_home" "$CPLUS" uninstall --yes zzzunknown
rm "$uninstall_home/.local/share/cplus/modules/sqlite.cp"
expect_eq "uninstall manifest basi" \
    "Removed stale manifest entry for 'sqlite' (module files were already missing)" \
    "$(HOME="$uninstall_home" "$CPLUS" uninstall --yes sqlite)"
expect_eq "uninstall manifest basi dibersihkan" "CPLUS-MODULES	2" \
    "$(cat "$uninstall_home/.local/share/cplus/modules/.cplus-manifest")"
printf 'print("local")\n' > "$uninstall_home/.local/share/cplus/modules/localmod.cp"
expect_eq "uninstall modul lokal tanpa manifest" \
    "Removed module 'localmod' ($uninstall_home/.local/share/cplus/modules/localmod.cp)" \
    "$(HOME="$uninstall_home" "$CPLUS" uninstall --yes localmod)"
rm -rf "$uninstall_home"
# Paket "app": install membuat launcher di CPLUS_BIN_DIR, update me-refresh,
# uninstall hanya menghapus launcher yang dibuat cplus. Registry/git palsu
# dipakai supaya tes tidak butuh jaringan.
echo "== paket app (launcher)"
app_home=$(mktemp -d)
app_fake=$(mktemp -d)
app_reg=$(mktemp -d)
mkdir -p "$app_home/.local/bin" "$app_fake" "$app_reg"
cat > "$app_fake/git" <<'FAKEGIT'
#!/bin/sh
if [ "$1" = "clone" ]; then
    for last do :; done
    mkdir -p "$last" || exit 1
    case "$*" in
        *registry*) cp "$FAKE_REG_INDEX" "$last/index.json" ;;
    esac
    exit 0
fi
if [ "$1" = "-C" ]; then
    dir=$2
    if [ "$3" = "checkout" ]; then
        mkdir -p "$dir/$(dirname "$FAKE_ENTRY_REL")"
        cp "$FAKE_ENTRY" "$dir/$FAKE_ENTRY_REL" || exit 1
    fi
    exit 0
fi
exit 0
FAKEGIT
chmod +x "$app_fake/git"
# Launcher memakai shebang `#!/usr/bin/env cplus`, jadi sediakan shim `cplus`
# yang menunjuk binary yang sedang diuji (mis. cplus-asan saat `make asan`).
cat > "$app_fake/cplus" <<SHIM
#!/bin/sh
exec "$CPLUS" "\$@"
SHIM
chmod +x "$app_fake/cplus"
cat > "$app_reg/index.json" <<'APPINDEX'
{"schema_version":1,"modules":{"bytemark":{"git":"https://github.com/RydzzKen/bytemark.git","version":"1.1.0","commit":"0123456789abcdef0123456789abcdef01234567","entry":"bytemark.cp","app":true}}}
APPINDEX
cat > "$app_reg/bytemark.cp" <<'APPENTRY'
print("BYTEMARK", argc(), arg(0))
APPENTRY
app_env() {
    env HOME="$app_home" CPLUS_BIN_DIR="$app_home/.local/bin" \
        FAKE_REG_INDEX="$app_reg/index.json" \
        FAKE_ENTRY="$app_reg/bytemark.cp" FAKE_ENTRY_REL=bytemark.cp \
        PATH="$app_fake:$(dirname "$CPLUS"):$app_home/.local/bin:$PATH" "$@"
}
app_out=$(app_env "$CPLUS" install bytemark 2>/dev/null)
case "$app_out" in
    *"Installed bytemark@1.1.0"*"Launcher: $app_home/.local/bin/bytemark"*)
        ok "install paket app membuat launcher" ;;
    *) bad "install paket app membuat launcher" "$app_out" ;;
esac
expect_eq "isi launcher app" "#!/usr/bin/env cplus
# cplus-app-launcher: bytemark
import \"bytemark\"" "$(cat "$app_home/.local/bin/bytemark")"
expect_eq "command app meneruskan argumen" "BYTEMARK 1 halo" \
    "$(app_env "$app_home/.local/bin/bytemark" halo)"
expect_eq "list menandai app" "Installed modules:
  - bytemark 1.1.0 (app)" "$(app_env "$CPLUS" list)"
printf 'print("BYTEMARK2", argc())\n' > "$app_reg/bytemark.cp"
cat > "$app_reg/index.json" <<'APPINDEX2'
{"schema_version":1,"modules":{"bytemark":{"git":"https://github.com/RydzzKen/bytemark.git","version":"1.2.0","commit":"89abcdef0123456789abcdef0123456789abcdef","entry":"bytemark.cp","app":true}}}
APPINDEX2
expect_eq "update app" "Updated bytemark 1.1.0 -> 1.2.0" \
    "$(app_env "$CPLUS" update --yes bytemark 2>/dev/null)"
expect_eq "launcher tetap setelah update" "BYTEMARK2 0" \
    "$(app_env "$app_home/.local/bin/bytemark")"
expect_eq "uninstall app menghapus launcher" \
    "Removed module 'bytemark' ($app_home/.local/share/cplus/modules/bytemark.cp)" \
    "$(app_env "$CPLUS" uninstall --yes bytemark)"
if [ ! -e "$app_home/.local/bin/bytemark" ]; then
    ok "launcher hilang setelah uninstall"
else
    bad "launcher hilang setelah uninstall" "launcher masih ada"
fi
printf '#!/bin/sh\necho asing\n' > "$app_home/.local/bin/bytemark"
chmod +x "$app_home/.local/bin/bytemark"
expect_err "install app menolak launcher asing" "not created by cplus" 1 \
    app_env "$CPLUS" install bytemark
if [ ! -e "$app_home/.local/share/cplus/modules/bytemark.cp" ]; then
    ok "install bentrok tidak memasang modul"
else
    bad "install bentrok tidak memasang modul" "modul terpasang"
fi
expect_eq "file asing tetap utuh" "#!/bin/sh
echo asing" "$(cat "$app_home/.local/bin/bytemark")"
# Di Termux launcher dipasang di $PREFIX/bin karena ~/.local/bin tidak ada
# di PATH bawaan Termux.
app_home_t=$(mktemp -d)
app_prefix=$(mktemp -d)
mkdir -p "$app_prefix/bin"
termux_env() {
    env HOME="$app_home_t" PREFIX="$app_prefix" TERMUX_VERSION=0.118.0 \
        FAKE_REG_INDEX="$app_reg/index.json" \
        FAKE_ENTRY="$app_reg/bytemark.cp" FAKE_ENTRY_REL=bytemark.cp \
        PATH="$app_fake:$(dirname "$CPLUS"):$app_prefix/bin:$PATH" "$@"
}
termux_out=$(termux_env "$CPLUS" install bytemark 2>/dev/null)
case "$termux_out" in
    *"Launcher: $app_prefix/bin/bytemark"*)
        ok "Termux: launcher dipasang di \$PREFIX/bin" ;;
    *) bad "Termux: launcher dipasang di \$PREFIX/bin" "$termux_out" ;;
esac
expect_eq "Termux: launcher bisa dipanggil" "BYTEMARK2 0" \
    "$(termux_env "$app_prefix/bin/bytemark")"
expect_eq "Termux: uninstall menghapus launcher" \
    "Removed module 'bytemark' ($app_home_t/.local/share/cplus/modules/bytemark.cp)" \
    "$(termux_env "$CPLUS" uninstall --yes bytemark)"
if [ ! -e "$app_prefix/bin/bytemark" ]; then
    ok "Termux: launcher hilang setelah uninstall"
else
    bad "Termux: launcher hilang setelah uninstall" "launcher masih ada"
fi
# Metadata registry disimpan ke manifest v2 saat install; show membacanya offline.
cat > "$app_reg/metademo.cp" <<'METACP'
print("META")
METACP
cat > "$app_reg/index.json" <<'METAINDEX'
{"schema_version":1,"modules":{"metademo":{"git":"https://github.com/RydzzKen/metademo.git","version":"1.0.0","commit":"0123456789abcdef0123456789abcdef01234567","entry":"metademo.cp","app":true,"description":"Modul demo metadata","author":"RydzzKen","author_email":"dev@example.com","license":"MIT"}}}
METAINDEX
meta_env() {
    env HOME="$app_home" CPLUS_BIN_DIR="$app_home/.local/bin" \
        FAKE_REG_INDEX="$app_reg/index.json" \
        FAKE_ENTRY="$app_reg/metademo.cp" FAKE_ENTRY_REL=metademo.cp \
        PATH="$app_fake:$(dirname "$CPLUS"):$app_home/.local/bin:$PATH" "$@"
}
meta_out=$(meta_env "$CPLUS" install metademo 2>/dev/null)
case "$meta_out" in
    *"Installed metademo@1.0.0"*"Launcher: $app_home/.local/bin/metademo"*)
        ok "install menyimpan metadata registry" ;;
    *) bad "install menyimpan metadata registry" "$meta_out" ;;
esac
expect_eq "manifest v2 setelah install metadata" "CPLUS-MODULES	2" \
    "$(head -1 "$app_home/.local/share/cplus/modules/.cplus-manifest")"
meta_show=$(meta_env env PATH=/nonexistent "$CPLUS" show metademo)
case "$meta_show" in
    *"Name: metademo"*"Version: 1.0.0"*"Status: installed"*"Type: app"*"Launcher: $app_home/.local/bin/metademo"*"Entry: metademo.cp"*"Source: https://github.com/RydzzKen/metademo.git"*"Local changes: no"*"Author: RydzzKen"*"Author-email: dev@example.com"*"License: MIT"*"Description: Modul demo metadata"*)
        ok "show menampilkan metadata lengkap secara offline" ;;
    *) bad "show menampilkan metadata lengkap secara offline" "$meta_show" ;;
esac
printf 'print("META2")\n' >> "$app_home/.local/share/cplus/modules/metademo.cp"
case "$(meta_env "$CPLUS" show metademo)" in
    *"Local changes: yes (cplus update will skip without --force)"*)
        ok "show mendeteksi local changes" ;;
    *) bad "show mendeteksi local changes" "$(meta_env "$CPLUS" show metademo)" ;;
esac
printf 'print("META")\n' > "$app_home/.local/share/cplus/modules/metademo.cp"
cat > "$app_reg/index.json" <<'METAINDEX2'
{"schema_version":1,"modules":{"metademo":{"git":"https://github.com/RydzzKen/metademo.git","version":"1.0.0","commit":"0123456789abcdef0123456789abcdef01234567","entry":"metademo.cp","app":true,"description":"Deskripsi baru","author":"RydzzKen","author_email":"dev@example.com","license":"MIT"}}}
METAINDEX2
expect_eq "update metadata tanpa naik versi" "Updated metadata for metademo 1.0.0" \
    "$(meta_env "$CPLUS" update --yes metademo 2>/dev/null)"
case "$(meta_env "$CPLUS" show metademo)" in
    *"Description: Deskripsi baru"*)
        ok "show memakai metadata terbaru setelah update" ;;
    *) bad "show memakai metadata terbaru setelah update" "$(meta_env "$CPLUS" show metademo)" ;;
esac
rm -rf "$app_home" "$app_home_t" "$app_prefix" "$app_fake" "$app_reg"

# cplus show: manifest v1 lama, modul untracked, entri stale, argumen ganda.
show_home=$(mktemp -d)
mkdir -p "$show_home/.local/share/cplus/modules"
printf 'print("legacy")\n' > "$show_home/.local/share/cplus/modules/legacy.cp"
printf 'print("untracked")\n' > "$show_home/.local/share/cplus/modules/untracked.cp"
printf 'CPLUS-MODULES\t1\nlegacy\t0.1.0\t0123456789abcdef0123456789abcdef01234567\t0000000000000000\nstale\t0.2.0\t0123456789abcdef0123456789abcdef01234567\t0000000000000000\n' \
    > "$show_home/.local/share/cplus/modules/.cplus-manifest"
expect_eq "show help" "Usage: cplus show MODULE [MODULE...]" \
    "$("$CPLUS" show --help | head -1)"
expect_err "show tanpa nama" "usage: cplus show MODULE [MODULE...]" 2 "$CPLUS" show
expect_err "show opsi tidak dikenal" "unknown show option '--nope'" 2 "$CPLUS" show --nope
expect_err "show nama invalid" "invalid module name '../invalid'" 2 "$CPLUS" show "../invalid"
expect_err "show modul tidak terpasang" "module 'nope' is not installed" 1 \
    env "HOME=$show_home" "$CPLUS" show nope
show_v1=$(env -i HOME="$show_home" PATH=/nonexistent "$CPLUS" show legacy)
case "$show_v1" in
    *"Name: legacy"*"Version: 0.1.0"*"Status: installed"*"Commit: 0123456789abcdef0123456789abcdef01234567"*"Local changes: yes (cplus update will skip without --force)"*"Metadata: unavailable (run 'cplus update legacy' to refresh)"*)
        ok "show manifest v1 lama tetap jalan (offline)" ;;
    *) bad "show manifest v1 lama tetap jalan (offline)" "$show_v1" ;;
esac
case "$(env "HOME=$show_home" "$CPLUS" show stale)" in
    *"Name: stale"*"Version: 0.2.0"*"Status: missing (manifest entry is stale)"*)
        ok "show entri manifest stale" ;;
    *) bad "show entri manifest stale" "$(env "HOME=$show_home" "$CPLUS" show stale)" ;;
esac
case "$(env "HOME=$show_home" "$CPLUS" show untracked)" in
    *"Name: untracked"*"Status: installed (untracked; not in manifest)"*)
        ok "show modul lokal untracked" ;;
    *) bad "show modul lokal untracked" "$(env "HOME=$show_home" "$CPLUS" show untracked)" ;;
esac
show_multi=$(env "HOME=$show_home" "$CPLUS" show untracked stale 2>/dev/null)
case "$show_multi" in
    *"Name: untracked"*"Location: $show_home/.local/share/cplus/modules/untracked.cp"*"
Name: stale"*)
        ok "show banyak modul dipisah baris kosong" ;;
    *) bad "show banyak modul dipisah baris kosong" "$show_multi" ;;
esac
show_mix=$(env "HOME=$show_home" "$CPLUS" show untracked nope 2>&1); show_mix_code=$?
case "$show_mix" in
    *"cplus: module 'nope' is not installed"*"Name: untracked"*)
        if [ "$show_mix_code" -eq 1 ]; then
            ok "show sebagian gagal: tetap tampil + exit 1"
        else
            bad "show sebagian gagal: tetap tampil + exit 1" "exit $show_mix_code"
        fi ;;
    *) bad "show sebagian gagal: tetap tampil + exit 1" "$show_mix" ;;
esac
rm -rf "$show_home"

if git ls-remote https://github.com/RydzzKen/cplus-registry.git HEAD >/dev/null 2>&1; then
    expect_err "install salah ketik: saran" "Did you mean 'harbor'? ('harbor' is already installed.)" 1 \
        env "HOME=$list_home" "$CPLUS" install harbur
    expect_err "install jauh: daftar dikenal" "Known modules:" 1 \
        env "HOME=$list_home" "$CPLUS" install zzzunknown
    expect_eq "search nama" "yes" \
        "$(HOME="$list_home" "$CPLUS" search harb | grep -q harbor && echo yes)"
    expect_eq "search tidak peka huruf" "yes" \
        "$(HOME="$list_home" "$CPLUS" search HARBOR | grep -q harbor && echo yes)"
    expect_eq "search tidak ketemu" "No modules match 'zzznope'." \
        "$(HOME="$list_home" "$CPLUS" search zzznope)"
    expect_eq "list available" "yes" \
        "$(HOME="$list_home" "$CPLUS" list --available | grep -q float_utils && echo yes)"
    expect_eq "list available tanda terpasang" "yes" \
        "$(HOME="$list_home" "$CPLUS" list --available | grep -q 'harbor .* (installed)' && echo yes)"
else
    echo "  skip  list/search/install jaringan (registry tidak terjangkau)"
fi
rm -rf "$list_home"
expect_err "file tidak ada"     "cannot open"    1 "$CPLUS" tidak_ada.cp

echo "== upgrade interpreter"
expect_eq "upgrade help" "Usage: cplus upgrade [OPTIONS]" \
    "$("$CPLUS" upgrade --help | head -1)"
expect_err "upgrade opsi tidak dikenal" "unknown upgrade option '--nope'" 2 \
    "$CPLUS" upgrade --nope
expect_err "upgrade prefix relatif" "must be an absolute path" 2 \
    "$CPLUS" upgrade --prefix relative
expect_err "upgrade menolak checkout dev" "refusing to overwrite a development build" 1 \
    "$CPLUS" upgrade

upgrade_tmp=$(mktemp -d)
case "$(uname -s):$(uname -m)" in
    Linux:x86_64|Linux:amd64) upgrade_platform=linux-x86_64 ;;
    Linux:aarch64|Linux:arm64) upgrade_platform=linux-aarch64 ;;
    *) upgrade_platform= ;;
esac
if [ -n "$upgrade_platform" ] && command -v sha256sum >/dev/null 2>&1 && command -v tar >/dev/null 2>&1; then
    fixture=$upgrade_tmp/fixture
    stage=$upgrade_tmp/stage
    mkdir -p "$fixture" "$stage"
    cp "$CPLUS" "$stage/cplus"
    cp -R lib "$stage/lib"
    cp VERSION LICENSE "$stage/"
    upgrade_asset="cplus-$upgrade_platform.tar.gz"
    tar -czf "$fixture/$upgrade_asset" -C "$stage" cplus lib VERSION LICENSE
    cp VERSION "$fixture/VERSION"
    (cd "$fixture" && sha256sum "$upgrade_asset" > SHA256SUMS)
    upgrade_base="file://$fixture"

    expect_eq "upgrade --check terbaru" "OK C+ is up to date ($(cat VERSION))" \
        "$(CPLUS_UPGRADE_BASE_URL="$upgrade_base" "$CPLUS" upgrade --check)"
    printf '9.9.9\n' > "$fixture/VERSION"
    expect_eq "upgrade --check ada update" "! Update available: $(cat VERSION) -> 9.9.9
    Run 'cplus upgrade' to install." \
        "$(CPLUS_UPGRADE_BASE_URL="$upgrade_base" "$CPLUS" upgrade --check)"
    CPLUS_UPGRADE_BASE_URL="$upgrade_base" "$CPLUS" upgrade --check >/dev/null 2>&1
    if [ $? -eq 1 ]; then ok "upgrade --check exit 1 saat ada update"
    else bad "upgrade --check exit 1 saat ada update" "exit bukan 1"; fi

    upgrade_prefix=$upgrade_tmp/prefix
    if CPLUS_UPGRADE_BASE_URL="$upgrade_base" "$CPLUS" upgrade --yes --prefix "$upgrade_prefix" >/dev/null 2>&1; then
        ok "upgrade memasang binary"
    else
        bad "upgrade memasang binary" "exit bukan 0"
    fi
    expect_eq "binary hasil upgrade berjalan" "$expected_version" \
        "$("$upgrade_prefix/bin/cplus" --version)"
    expect_eq "library hasil upgrade ditemukan" "7" \
        "$("$upgrade_prefix/bin/cplus" -e 'import "math"; print(math.max(2, 7))')"
    if [ ! -e "$upgrade_prefix/bin/cplus.bak" ]; then
        ok "upgrade membersihkan backup binary"
    else
        bad "upgrade membersihkan backup binary" "cplus.bak masih ada"
    fi

    # Binary palsu lolos self-test di folder ekstraksi, tetapi gagal setelah
    # dipasang. Upgrade harus mengembalikan binary dan library lama.
    rb=$upgrade_tmp/rollback
    rb_stage=$upgrade_tmp/rollback-stage
    rb_prefix=$upgrade_tmp/rollback-prefix
    mkdir -p "$rb" "$rb_stage/lib" "$rb_prefix/bin" "$rb_prefix/share/cplus/lib"
    cat > "$rb_stage/cplus" <<'EOF'
#!/bin/sh
case "$0" in
    */extract/*) echo "C+ v9.9.9"; exit 0 ;;
    *) exit 1 ;;
esac
EOF
    chmod +x "$rb_stage/cplus"
    printf 'new\n' > "$rb_stage/lib/new.cp"
    printf '9.9.9\n' > "$rb_stage/VERSION"
    printf 'old binary\n' > "$rb_prefix/bin/cplus"
    chmod +x "$rb_prefix/bin/cplus"
    printf 'old lib\n' > "$rb_prefix/share/cplus/lib/old.cp"
    tar -czf "$rb/$upgrade_asset" -C "$rb_stage" cplus lib VERSION
    cp "$rb_stage/VERSION" "$rb/VERSION"
    (cd "$rb" && sha256sum "$upgrade_asset" > SHA256SUMS)
    expect_err "upgrade rollback saat self-test gagal" "rolled back" 1 \
        env CPLUS_UPGRADE_BASE_URL="file://$rb" \
        "$CPLUS" upgrade --yes --prefix "$rb_prefix"
    expect_eq "rollback mengembalikan binary lama" "old binary" \
        "$(cat "$rb_prefix/bin/cplus")"
    expect_eq "rollback mengembalikan library lama" "old lib" \
        "$(cat "$rb_prefix/share/cplus/lib/old.cp")"
    if [ ! -e "$rb_prefix/share/cplus/lib/new.cp" ]; then
        ok "rollback menghapus library baru"
    else
        bad "rollback menghapus library baru" "new.cp masih ada"
    fi

    badfix=$upgrade_tmp/bad
    cp -R "$fixture" "$badfix"
    printf 'rusak' >> "$badfix/$upgrade_asset"
    expect_err "upgrade menolak checksum salah" "checksum mismatch" 1 \
        env CPLUS_UPGRADE_BASE_URL="file://$badfix" \
        "$CPLUS" upgrade --yes --prefix "$upgrade_tmp/badprefix"

    trav=$upgrade_tmp/trav
    trav_stage=$upgrade_tmp/trav-stage
    mkdir -p "$trav" "$trav_stage"
    cp "$CPLUS" "$trav_stage/cplus"
    cp -R lib "$trav_stage/lib"
    cp VERSION LICENSE "$trav_stage/"
    if tar -czf "$trav/$upgrade_asset" -C "$trav_stage" \
        --transform='s|^VERSION$|../evil|' cplus lib VERSION LICENSE 2>/dev/null; then
        printf '9.9.9\n' > "$trav/VERSION"
        (cd "$trav" && sha256sum "$upgrade_asset" > SHA256SUMS)
        expect_err "upgrade menolak tar traversal" "unsafe path" 1 \
            env CPLUS_UPGRADE_BASE_URL="file://$trav" \
            "$CPLUS" upgrade --yes --prefix "$upgrade_tmp/trav-prefix"
    else
        echo "  skip  upgrade menolak tar traversal (tar tanpa --transform)"
    fi

    # Prefix tak bisa ditulis (mis. /usr/local milik root di desktop x86)
    # harus ditolak di awal, sebelum unduhan, dengan saran sudo berpath absolut.
    if [ "$(id -u)" != "0" ]; then
        ro_prefix=$upgrade_tmp/readonly
        mkdir -p "$ro_prefix"
        chmod 0555 "$ro_prefix"
        expect_err "upgrade prefix tidak bisa ditulis" "is not writable" 1 \
            env CPLUS_UPGRADE_ELEVATED=1 CPLUS_UPGRADE_BASE_URL="$upgrade_base" \
            "$CPLUS" upgrade --yes --prefix "$ro_prefix/sub"
        upgrade_exe=$(readlink -f "$CPLUS" 2>/dev/null || printf '%s' "$CPLUS")
        expect_err "upgrade prefix tidak bisa ditulis: saran sudo absolut" \
            "sudo $upgrade_exe upgrade" 1 \
            env CPLUS_UPGRADE_ELEVATED=1 CPLUS_UPGRADE_BASE_URL="$upgrade_base" \
            "$CPLUS" upgrade --yes --prefix "$ro_prefix/sub"
        if [ ! -e "$ro_prefix/sub" ]; then
            ok "upgrade prefix read-only tidak membuat apa-apa"
        else
            bad "upgrade prefix read-only tidak membuat apa-apa" "sub terbuat"
        fi
        chmod 0755 "$ro_prefix"
    else
        echo "  skip  upgrade prefix tidak bisa ditulis (berjalan sebagai root)"
    fi

    srcfix=$upgrade_tmp/srcfix
    mkdir -p "$srcfix/pkg/lib"
    printf 'let answer = 42\n' > "$srcfix/pkg/lib/test.cp"
    cat > "$srcfix/pkg/Makefile" <<'EOF'
PREFIX ?= /usr/local
all: cplus
cplus:
	printf '#!/bin/sh\necho "C+ v9.9.9"\n' > cplus
	chmod +x cplus
EOF
    tar -czf "$srcfix/source.tar.gz" -C "$srcfix" pkg
    if CPLUS_ARCHIVE_URL="file://$srcfix/source.tar.gz" \
        "$CPLUS" upgrade --yes --source --prefix "$upgrade_tmp/source-prefix" \
        > "$upgrade_tmp/source.out" 2>&1; then
        ok "upgrade --source membangun dari source"
    else
        bad "upgrade --source membangun dari source" "exit bukan 0"
    fi
    expect_eq "upgrade --source memasang binary" "C+ v9.9.9" \
        "$("$upgrade_tmp/source-prefix/bin/cplus" --version)"
    if [ -f "$upgrade_tmp/source-prefix/share/cplus/lib/test.cp" ]; then
        ok "upgrade --source memasang library"
    else
        bad "upgrade --source memasang library" "test.cp tidak ada"
    fi
    expect_eq "upgrade --source menampilkan langkah" "1" \
        "$(grep -c '^\[1/4\] Checking for prebuilt binary... skipped' "$upgrade_tmp/source.out")"

    termux_prefix=$upgrade_tmp/termux/com.termux/files/usr
    mkdir -p "$termux_prefix/tmp"
    if TMPDIR=/proc PREFIX="$termux_prefix" \
        CPLUS_ARCHIVE_URL="file://$srcfix/source.tar.gz" \
        "$CPLUS" upgrade --yes --source --prefix "$upgrade_tmp/termux-prefix" \
        > "$upgrade_tmp/termux.out" 2>&1; then
        ok "upgrade --source memakai \$PREFIX/tmp di Termux"
    else
        bad "upgrade --source memakai \$PREFIX/tmp di Termux" "exit bukan 0"
    fi
    case "$(cat "$upgrade_tmp/termux.out")" in
        *"log: $termux_prefix/tmp/cplus-build.log"*)
            ok "upgrade menaruh log build di \$PREFIX/tmp" ;;
        *) bad "upgrade menaruh log build di \$PREFIX/tmp" \
               "$(grep 'Build' "$upgrade_tmp/termux.out")" ;;
    esac

    CPLUS_UPGRADE_BASE_URL="$upgrade_base" "$CPLUS" upgrade --yes --quiet \
        --prefix "$upgrade_tmp/quiet-prefix" > "$upgrade_tmp/quiet.out" 2>&1
    expect_eq "upgrade --quiet hanya hasil akhir" "1" \
        "$(wc -l < "$upgrade_tmp/quiet.out" | tr -d ' ')"
    case "$(cat "$upgrade_tmp/quiet.out")" in
        "OK C+ upgraded: "*) ok "upgrade --quiet menampilkan hasil" ;;
        *) bad "upgrade --quiet menampilkan hasil" "$(cat "$upgrade_tmp/quiet.out")" ;;
    esac

    if CPLUS_UPGRADE_BASE_URL="$upgrade_base" "$CPLUS" upgrade --check \
        --color=always 2>/dev/null | grep -qF "$(printf '\033[33m')"; then
        ok "upgrade --color=always memakai ANSI"
    else
        bad "upgrade --color=always memakai ANSI" "tidak ada kode warna"
    fi
    if CPLUS_UPGRADE_BASE_URL="$upgrade_base" "$CPLUS" upgrade --check \
        --color=always --no-color 2>/dev/null | grep -qF "$(printf '\033[')"; then
        bad "upgrade --no-color mematikan ANSI" "masih ada kode warna"
    else
        ok "upgrade --no-color mematikan ANSI"
    fi

    # Downgrade (#11): versi lama tanpa --force/--downgrade harus ditolak
    # dengan hint, dan tidak memasang apa pun.
    printf '0.0.1\n' > "$fixture/VERSION"
    dg_out=$(CPLUS_UPGRADE_BASE_URL="$upgrade_base" "$CPLUS" upgrade \
        --yes --prefix "$upgrade_tmp/dg-blocked-prefix" 2>&1)
    case "$dg_out" in
        *"newer than the available release 0.0.1"*"--downgrade"*)
            ok "downgrade tanpa flag ditolak dengan hint" ;;
        *) bad "downgrade tanpa flag ditolak dengan hint" "$dg_out" ;;
    esac
    if [ ! -e "$upgrade_tmp/dg-blocked-prefix/bin/cplus" ]; then
        ok "downgrade terblokir tidak memasang"
    else
        bad "downgrade terblokir tidak memasang" "binary terpasang"
    fi
    dg_src_out=$(CPLUS_ARCHIVE_URL="file://$srcfix/source.tar.gz" "$CPLUS" upgrade \
        --yes --source --version 0.0.1 --prefix "$upgrade_tmp/dg-src-prefix" 2>&1)
    case "$dg_src_out" in
        *"newer than the available release 0.0.1"*"--downgrade"*)
            ok "downgrade --source tanpa flag ditolak dengan hint" ;;
        *) bad "downgrade --source tanpa flag ditolak dengan hint" "$dg_src_out" ;;
    esac
    if [ ! -e "$upgrade_tmp/dg-src-prefix/bin/cplus" ]; then
        ok "downgrade --source terblokir tidak memasang"
    else
        bad "downgrade --source terblokir tidak memasang" "binary terpasang"
    fi

    # --downgrade eksplisit boleh memasang, dengan peringatan DOWNGRADE.
    if CPLUS_UPGRADE_BASE_URL="$upgrade_base" "$CPLUS" upgrade --yes --downgrade \
        --prefix "$upgrade_tmp/dg-ok-prefix" > "$upgrade_tmp/dg-ok.out" 2>&1; then
        ok "upgrade --downgrade memasang"
    else
        bad "upgrade --downgrade memasang" "$(cat "$upgrade_tmp/dg-ok.out")"
    fi
    case "$(cat "$upgrade_tmp/dg-ok.out")" in
        *"DOWNGRADE"*) ok "downgrade menyebut DOWNGRADE di prompt" ;;
        *) bad "downgrade menyebut DOWNGRADE di prompt" "$(cat "$upgrade_tmp/dg-ok.out")" ;;
    esac

    # Pesan akhir harus "downgraded" (bukan "upgraded") untuk downgrade.
    dgfix=$upgrade_tmp/dgfix
    dg_stage=$upgrade_tmp/dg-stage
    mkdir -p "$dgfix" "$dg_stage/lib"
    printf '#!/bin/sh\necho "C+ v0.0.1"\n' > "$dg_stage/cplus"
    chmod +x "$dg_stage/cplus"
    printf 'old\n' > "$dg_stage/lib/test.cp"
    printf '0.0.1\n' > "$dg_stage/VERSION"
    tar -czf "$dgfix/$upgrade_asset" -C "$dg_stage" cplus lib VERSION
    cp "$dg_stage/VERSION" "$dgfix/VERSION"
    (cd "$dgfix" && sha256sum "$upgrade_asset" > SHA256SUMS)
    if CPLUS_UPGRADE_BASE_URL="file://$dgfix" "$CPLUS" upgrade --yes --force \
        --prefix "$upgrade_tmp/dg-force-prefix" > "$upgrade_tmp/dg-force.out" 2>&1; then
        ok "upgrade --force downgrade memasang"
    else
        bad "upgrade --force downgrade memasang" "$(cat "$upgrade_tmp/dg-force.out")"
    fi
    case "$(cat "$upgrade_tmp/dg-force.out")" in
        *"C+ downgraded: $(cat VERSION) -> 0.0.1"*)
            ok "pesan akhir downgrade: downgraded" ;;
        *) bad "pesan akhir downgrade: downgraded" "$(cat "$upgrade_tmp/dg-force.out")" ;;
    esac

    # Reinstall versi yang sama harus berkata "reinstalled".
    printf '%s\n' "$(cat VERSION)" > "$fixture/VERSION"
    if CPLUS_UPGRADE_BASE_URL="$upgrade_base" "$CPLUS" upgrade --yes --force \
        --prefix "$upgrade_tmp/reinstall-prefix" > "$upgrade_tmp/reinstall.out" 2>&1; then
        ok "upgrade --force reinstall memasang"
    else
        bad "upgrade --force reinstall memasang" "$(cat "$upgrade_tmp/reinstall.out")"
    fi
    case "$(cat "$upgrade_tmp/reinstall.out")" in
        *"C+ reinstalled: $(cat VERSION)"*)
            ok "pesan akhir reinstall: reinstalled" ;;
        *) bad "pesan akhir reinstall: reinstalled" "$(cat "$upgrade_tmp/reinstall.out")" ;;
    esac

    # Tag tidak ada: pesan jelas menyebut tag, bukan 404 mentah (#11).
    mkdir -p "$upgrade_tmp/empty-tags" "$upgrade_tmp/tags"
    expect_err "upgrade tag tidak ada: pesan jelas" "tag 'v0.0.0-nope' not found" 1 \
        env CPLUS_UPGRADE_BASE_URL="file://$upgrade_tmp/empty-tags" \
        "$CPLUS" upgrade --yes --version v0.0.0-nope --prefix "$upgrade_tmp/tag-prefix"

    # Tag tidak ada: saran prefix/typo + penanda latest (#13).
    cat > "$upgrade_tmp/tags/tags.json" <<'EOF'
[
  {"name": "v1.7.2"},
  {"name": "v1.7.1"},
  {"name": "v1.7.0"},
  {"name": "v1.0"}
]
EOF
    expect_err "upgrade tag prefix: saran tag terbaru" "Did you mean v1.7.2?" 1 \
        env CPLUS_UPGRADE_BASE_URL="file://$upgrade_tmp/empty-tags" \
            CPLUS_UPGRADE_TAGS_URL="file://$upgrade_tmp/tags/tags.json" \
        "$CPLUS" upgrade --yes --version v1 --prefix "$upgrade_tmp/tag-prefix"
    expect_err "upgrade tag typo: saran Levenshtein" "Did you mean v1.7.2?" 1 \
        env CPLUS_UPGRADE_BASE_URL="file://$upgrade_tmp/empty-tags" \
            CPLUS_UPGRADE_TAGS_URL="file://$upgrade_tmp/tags/tags.json" \
        "$CPLUS" upgrade --yes --version v1.7.3 --prefix "$upgrade_tmp/tag-prefix"
    expect_err "upgrade daftar tag: tanda latest" "v1.7.2 (latest)" 1 \
        env CPLUS_UPGRADE_BASE_URL="file://$upgrade_tmp/empty-tags" \
            CPLUS_UPGRADE_TAGS_URL="file://$upgrade_tmp/tags/tags.json" \
        "$CPLUS" upgrade --yes --version v0.0.0-nope --prefix "$upgrade_tmp/tag-prefix"
    no_match_out=$(env CPLUS_UPGRADE_BASE_URL="file://$upgrade_tmp/empty-tags" \
        CPLUS_UPGRADE_TAGS_URL="file://$upgrade_tmp/tags/tags.json" \
        "$CPLUS" upgrade --yes --version v9.9.9 --prefix "$upgrade_tmp/tag-prefix" 2>&1)
    case "$no_match_out" in
        *"Did you mean"*) bad "tag tanpa kandidat dekat: tanpa saran" "$no_match_out" ;;
        *) ok "tag tanpa kandidat dekat: tanpa saran" ;;
    esac
else
    echo "  skip  upgrade binary (platform atau sha256sum tidak tersedia)"
fi
rm -rf "$upgrade_tmp"

echo "== syntax check"
expect_eq "check file tanpa eval" "" "$("$CPLUS" --check examples/hello.cp 2>&1)"
expect_eq "check stdin tanpa eval" "" "$(printf 'print(1 / 0)\n' | "$CPLUS" --check-stdin '<stdin>' 2>&1)"
expect_eq "check contoh crypto KDF" "" "$("$CPLUS" --check examples/crypto-kdf.cp 2>&1)"
expect_eq "check contoh secret" "" "$("$CPLUS" --check examples/secret.cp 2>&1)"
check_file=$(mktemp)
printf 'let good = 1\nlet broken = \n' > "$check_file"
expect_err "check file parse error" "Parse error line 2" 1 "$CPLUS" --check "$check_file"
printf 'if true {\n  print(1)\n' > "$check_file"
expect_err "check file missing brace" "close block" 1 "$CPLUS" --check "$check_file"
rm -f "$check_file"
expect_err "check stdin parse error" "Parse error line 2" 1 \
    sh -c 'printf "let good = 1\nlet broken = \n" | "$1" --check-stdin stdin.cp' sh "$CPLUS"

echo "== argumen skrip"
expect_eq "argc()"        "3"          "$("$CPLUS" -e 'print(argc())' a b c)"
expect_eq "arg(1)"        "b"          "$("$CPLUS" -e 'print(arg(1))' a b c)"
expect_eq "arg di luar"   "nil"        "$("$CPLUS" -e 'print(arg(5))' a)"
expect_eq "flag milik skrip" "-v"      "$("$CPLUS" -e 'print(arg(0))' -v)"
expect_eq "spasi dalam kutip" "a b"    "$("$CPLUS" -e 'print(arg(0))' 'a b')"

echo "== kalkulator (mode CLI)"
K="examples/kalkulator.cp"
expect_eq "12 + 30"   "12 + 30 = 42"            "$("$CPLUS" $K 12 + 30)"
expect_eq "6 x 7"     "6 * 7 = 42"              "$("$CPLUS" $K 6 x 7)"
expect_eq "100 / 7"   "100 / 7 = 14"            "$("$CPLUS" $K 100 / 7)"
expect_eq "17 % 5"    "17 % 5 = 2"              "$("$CPLUS" $K 17 % 5)"
expect_eq "2 ^ 10"    "2 ^ 10 = 1024"           "$("$CPLUS" $K 2 ^ 10)"
expect_eq "2 ^ 31"    "2 ^ 31 = 2147483648"     "$("$CPLUS" $K 2 ^ 31)"
expect_eq "2 ^ 63"    "Error: hasil terlalu besar (maks 64-bit)." "$("$CPLUS" $K 2 ^ 63)"
expect_eq "5 / 0"     "Error: tidak bisa dibagi nol." "$("$CPLUS" $K 5 / 0)"
expect_eq "gcd"       "FPB(48, 18) = 6"         "$("$CPLUS" $K 48 gcd 18)"
expect_eq "lcm"       "KPK(4, 6) = 12"          "$("$CPLUS" $K 4 lcm 6)"
expect_eq "sqrt 50"   "akar(50) = 7"            "$("$CPLUS" $K sqrt 50)"
expect_eq "fact 5"    "5! = 120"                "$("$CPLUS" $K fact 5)"
expect_eq "fact 20"   "20! = 2432902008176640000" "$("$CPLUS" $K fact 20)"
expect_eq "fact 21"   "Error: faktorial hanya untuk 0 sampai 20." "$("$CPLUS" $K fact 21)"
expect_eq "menu interaktif" "Total perhitungan: 1" \
    "$(printf '1\n2\n3\n0\n' | "$CPLUS" $K | grep -o 'Total perhitungan: [0-9]*')"

echo "== bahasa"
expect_eq "array/dictionary/float" "9.5 3.14 Budi" "$("$CPLUS" -e 'let a = [1, 9.5]
let d = {"nama": "Budi", "pi": 3.14}
print(a[1], d.pi, d.nama)')"
expect_eq "mutasi array dan dictionary" "[7, 2] 3" "$("$CPLUS" -e 'let a = [1, 2]
let b = a
a[0] = 7
let d = {}
d["x"] = 3
print(b, d.x)')"
expect_eq "operasi float" "0.3 true" "$("$CPLUS" -e 'print(0.1 + 0.2, 2.5 > 2)')"
expect_eq "type()" "string number float boolean nil array dictionary" "$("$CPLUS" -e 'let config = {"PORT": "8080"}
print(type(config["PORT"]), type(42), type(3.14), type(true), type(nil), type([1]), type({}))')"
expect_eq "async fn / task / spawn / await" "task task 42 42 42 42" "$("$CPLUS" -e 'async fn double(n = 21) { return n * 2 }
let first = double()
let second = spawn(fn(n) { return n }, await first)
let third = async fn(n) { return n + 1 }
print(type(first), type(second), await second, await third(41), await first, await 42)')"
expect_eq "async task can be awaited repeatedly" "[1] [1]" "$("$CPLUS" -e 'async fn payload() { return [1] }
let task = payload()
let first = await task
let second = await task
print(first, second)')"
expect_eq "async error caught by try/catch" "true
true" "$("$CPLUS" -e 'import "text"
async fn broken() { return missing_async_value }
let task = broken()
try { await task } catch e { print(text.contains(e, "unknown variable")) }
try { await task } catch e { print(text.contains(e, "unknown variable")) }')"
expect_err "async error propagates from await" "awaited task failed" 1 \
    "$CPLUS" -e 'async fn broken() { return missing_async_value }
await broken()'
expect_eq "async fn in REPL" "42" "$(printf 'async fn answer() { return 42 }\nlet task = answer()\nawait task\nexit\n' |
    "$CPLUS" | sed -E 's/\x1B\[[0-9;]*m//g; s/c\+> //g' | grep '^42$')"
expect_eq "threading cpu_count" "true" "$("$CPLUS" -e 'import "threading"
print(threading.cpu_count() > 0)')"
expect_eq "threading thread_id per coroutine" "true" "$("$CPLUS" -e 'import "threading"
let main_id = threading.thread_id()
async fn who() { return threading.thread_id() }
let t = who()
print(main_id != await t)')"
expect_eq "threading yield runs other coroutine" "true nil" "$("$CPLUS" -e 'import "threading"
let done = false
async fn worker() { done = true }
let t = worker()
threading.yield()
print(done, await t)')"
expect_eq "threading sleep releases run token" "true nil" "$("$CPLUS" -e 'import "threading"
let done = false
async fn worker() { done = true }
let t = worker()
threading.sleep(50)
print(done, await t)')"
expect_err "threading unknown function" "has no function" 1 "$CPLUS" -e 'import "threading"
threading.nope()'
expect_err "threading sleep negative" "non-negative" 1 "$CPLUS" -e 'import "threading"
threading.sleep(-1)'
expect_eq "event dasar dan timeout" "false false
true true
false" "$("$CPLUS" -e 'import "threading"
let e = threading.event_new()
print(threading.event_is_set(e), threading.event_wait(e, 0))
threading.event_set(e)
print(threading.event_wait(e, 0), threading.event_is_set(e))
threading.event_clear(e)
print(threading.event_wait(e, 30))')"
expect_eq "event wait dibangunkan coroutine lain" "true" "$("$CPLUS" -e 'import "threading"
let e = threading.event_new()
let gate = {"started": false}
async fn waiter() {
  gate["started"] = true
  return threading.event_wait(e)
}
let t = waiter()
while not gate["started"] { threading.yield() }
threading.yield()
threading.event_set(e)
print(await t)')"
expect_eq "lock antrian FIFO dan handoff" "true
false
satu dua false" "$("$CPLUS" -e 'import "threading"
let l = threading.lock_new()
let gate = {"started": 0}
let trace = []
async fn contender(tag) {
  gate["started"] = gate["started"] + 1
  let ok = threading.lock_acquire(l)
  push(trace, tag)
  if ok { threading.lock_release(l) }
  return ok
}
print(threading.lock_acquire(l))
let first = contender("satu")
let second = contender("dua")
print(threading.lock_acquire(l, 0))
while gate["started"] < 2 { threading.yield() }
threading.yield()
threading.lock_release(l)
await first
await second
print(trace[0], trace[1], threading.lock_locked(l))')"
expect_eq "lock acquire timeout" "false" "$("$CPLUS" -e 'import "threading"
let l = threading.lock_new()
async fn contender() { return threading.lock_acquire(l, 40) }
threading.lock_acquire(l)
let t = contender()
let ok = await t
threading.lock_release(l)
print(ok)')"
expect_eq "rlock reacquire berhitung" "true true
true
false" "$("$CPLUS" -e 'import "threading"
let r = threading.rlock_new()
print(threading.rlock_acquire(r), threading.rlock_acquire(r, 0))
threading.rlock_release(r)
print(threading.rlock_locked(r))
threading.rlock_release(r)
print(threading.rlock_locked(r))')"
expect_eq "rlock release bukan pemilik ditangkap" "true" "$("$CPLUS" -e 'import "threading"
import "text"
let r = threading.rlock_new()
async fn intruder() {
  try {
    threading.rlock_release(r)
    return "no error"
  } catch e {
    return text.contains(e, "non-owner")
  }
}
threading.rlock_acquire(r)
let t = intruder()
print(await t)
threading.rlock_release(r)')"
expect_err "lock release unlocked" "unlocked lock" 1 "$CPLUS" -e 'import "threading"
let l = threading.lock_new()
threading.lock_release(l)'
expect_err "lock handle jenis salah" "valid lock handle" 1 "$CPLUS" -e 'import "threading"
let e = threading.event_new()
threading.lock_acquire(e)'
expect_err "lock timeout negatif" "timeout_ms >= -1" 1 "$CPLUS" -e 'import "threading"
let l = threading.lock_new()
threading.lock_acquire(l, -2)'
expect_eq "semaphore dasar" "true
true
false
true" "$("$CPLUS" -e 'import "threading"
let s = threading.semaphore_new(2)
print(threading.semaphore_acquire(s, 0))
print(threading.semaphore_acquire(s, 0))
print(threading.semaphore_acquire(s, 0))
threading.semaphore_release(s)
print(threading.semaphore_acquire(s, 0))')"
expect_eq "semaphore acquire dibangunkan release" "true" "$("$CPLUS" -e 'import "threading"
let s = threading.semaphore_new(0)
let gate = {"started": false}
async fn waiter() {
  gate["started"] = true
  return threading.semaphore_acquire(s)
}
let t = waiter()
while not gate["started"] { threading.yield() }
threading.yield()
threading.semaphore_release(s)
print(await t)')"
expect_eq "semaphore acquire timeout" "false" "$("$CPLUS" -e 'import "threading"
let s = threading.semaphore_new(0)
print(threading.semaphore_acquire(s, 40))')"
expect_eq "semaphore biasa boleh release berlebih" "true" "$("$CPLUS" -e 'import "threading"
let s = threading.semaphore_new(0)
threading.semaphore_release(s)
threading.semaphore_release(s)
print(threading.semaphore_acquire(s, 0))')"
expect_err "bounded semaphore release berlebih" "beyond its initial value" 1 "$CPLUS" -e 'import "threading"
let s = threading.bounded_semaphore_new(1)
threading.semaphore_release(s)'
expect_err "semaphore initial negatif" "non-negative" 1 "$CPLUS" -e 'import "threading"
let s = threading.semaphore_new(-1)'
expect_eq "condition notify dan reacquire" "42" "$("$CPLUS" -e 'import "threading"
let l = threading.lock_new()
let c = threading.condition_new(l)
let gate = {"inside": false}
let data = {"v": 0}
async fn consumer() {
  threading.lock_acquire(l)
  gate["inside"] = true
  while data["v"] == 0 { threading.condition_wait(c) }
  let v = data["v"]
  threading.lock_release(l)
  return v
}
let t = consumer()
while not gate["inside"] { threading.yield() }
threading.yield()
threading.lock_acquire(l)
data["v"] = 42
threading.condition_notify(c)
threading.lock_release(l)
print(await t)')"
expect_eq "condition wait timeout tetap pegang lock" "false true
false 0" "$("$CPLUS" -e 'import "threading"
let l = threading.lock_new()
let c = threading.condition_new(l)
threading.lock_acquire(l)
let woken = threading.condition_wait(c, 40)
print(woken, threading.lock_locked(l))
print(threading.condition_notify(c), threading.condition_notify_all(c))
threading.lock_release(l)')"
expect_eq "condition notify_all dua waiter" "2" "$("$CPLUS" -e 'import "threading"
let l = threading.lock_new()
let c = threading.condition_new(l)
let gate = {"inside": 0}
async fn waiter() {
  threading.lock_acquire(l)
  gate["inside"] = gate["inside"] + 1
  threading.condition_wait(c)
  threading.lock_release(l)
  return true
}
let first = waiter()
let second = waiter()
while gate["inside"] < 2 { threading.yield() }
threading.yield()
threading.lock_acquire(l)
let all = threading.condition_notify_all(c)
threading.lock_release(l)
await first
await second
print(all)')"
expect_err "condition wait tanpa lock" "bound lock" 1 "$CPLUS" -e 'import "threading"
let c = threading.condition_new(threading.lock_new())
threading.condition_wait(c, 0)'
expect_err "condition notify tanpa lock" "bound lock" 1 "$CPLUS" -e 'import "threading"
let l = threading.lock_new()
let c = threading.condition_new(l)
threading.condition_notify(c)'
expect_err "condition lock jenis salah" "valid lock handle" 1 "$CPLUS" -e 'import "threading"
let c = threading.condition_new(threading.event_new())'
expect_eq "barrier trip semua pihak" "3 2
0 1 2" "$("$CPLUS" -e 'import "threading"
let b = threading.barrier_new(3)
let gate = {"started": 0}
let trace = []
async fn party() {
  gate["started"] = gate["started"] + 1
  let idx = threading.barrier_wait(b)
  push(trace, idx)
  return idx
}
let first = party()
let second = party()
while gate["started"] < 2 { threading.yield() }
threading.yield()
print(threading.barrier_parties(b), threading.barrier_n_waiting(b))
let mine = threading.barrier_wait(b)
await first
await second
print(trace[0], trace[1], mine)')"
expect_eq "barrier dipakai ulang dua siklus" "1 1 true" "$("$CPLUS" -e 'import "threading"
let b = threading.barrier_new(2)
let trace = []
async fn party() {
  for i in range(2) { push(trace, threading.barrier_wait(b)) }
}
let t = party()
let first = threading.barrier_wait(b)
let second = threading.barrier_wait(b)
await t
print(first + second, trace[0] + trace[1], first != second)')"
expect_eq "barrier satu pihak langsung lolos" "0" "$("$CPLUS" -e 'import "threading"
print(threading.barrier_wait(threading.barrier_new(1)))')"
expect_eq "barrier abort dan reset" "true
true
false" "$("$CPLUS" -e 'import "threading"
import "text"
let b = threading.barrier_new(2)
let gate = {"started": false}
async fn party() {
  gate["started"] = true
  try {
    threading.barrier_wait(b)
    return false
  } catch e {
    return text.contains(e, "broken barrier")
  }
}
let t = party()
while not gate["started"] { threading.yield() }
threading.yield()
threading.barrier_abort(b)
print(threading.barrier_broken(b))
print(await t)
threading.barrier_reset(b)
print(threading.barrier_broken(b))')"
expect_err "barrier wait timeout" "broken barrier" 1 "$CPLUS" -e 'import "threading"
let b = threading.barrier_new(2)
threading.barrier_wait(b, 40)'
expect_err "barrier parties tidak positif" "positive number" 1 "$CPLUS" -e 'import "threading"
let b = threading.barrier_new(0)'
expect_eq "thread dasar start join" "w1 false nil
true false true nil" "$("$CPLUS" -e 'import "threading"
fn worker(x) { return x + 1 }
let t = threading.thread_new(worker, [41], "w1", false)
print(threading.thread_name(t), threading.thread_is_alive(t), threading.thread_ident(t))
threading.thread_start(t)
print(threading.thread_join(t, 1000), threading.thread_is_alive(t), threading.thread_ident(t) > 0, threading.thread_error(t))')"
expect_eq "thread join timeout lalu selesai" "false
true" "$("$CPLUS" -e 'import "threading"
async fn worker() { threading.sleep(60); return 1 }
let t = threading.thread_new(worker)
threading.thread_start(t)
print(threading.thread_join(t, 5))
print(threading.thread_join(t))')"
expect_eq "thread error tersimpan" "true false
true true
true" "$("$CPLUS" -e 'import "threading"
import "text"
async fn bad() { let l = threading.lock_new(); threading.lock_release(l) }
let t = threading.thread_new(bad)
threading.thread_start(t)
print(threading.thread_join(t), threading.thread_is_alive(t))
let e = threading.thread_error(t)
print(e != nil, text.contains(e, "unlocked lock"))
print(threading.thread_join(t))')"
expect_eq "thread cancel menghentikan tidur" "true
true false nil" "$("$CPLUS" -e 'import "threading"
fn worker() { while true { threading.sleep(5) } }
let t = threading.thread_new(worker)
threading.thread_start(t)
threading.sleep(30)
print(threading.thread_cancel(t, 2000))
print(threading.thread_join(t), threading.thread_is_alive(t), threading.thread_error(t))')"
expect_eq "thread cancel thread selesai" "true" "$("$CPLUS" -e 'import "threading"
fn worker() { return 1 }
let t = threading.thread_new(worker)
threading.thread_start(t)
threading.thread_join(t)
print(threading.thread_cancel(t))')"
expect_err "thread cancel main ditolak" "main thread" 1 "$CPLUS" -e 'import "threading"
threading.thread_cancel(threading.main_thread())'
expect_eq "thread cancel diri sendiri ditolak" "true" "$("$CPLUS" -e 'import "threading"
let seen = {"err": false}
async fn worker() {
  try {
    threading.thread_cancel(threading.current_thread())
  } catch e {
    seen["err"] = true
  }
}
let t = threading.thread_new(worker)
threading.thread_start(t)
threading.thread_join(t)
print(seen["err"])')"
# SIGINT (Ctrl+C): KeyboardInterrupt yang dapat ditangkap; tak tertangkap -> exit 130
ki_tmp=$(mktemp)
cat > "$ki_tmp" <<'CP_EOF'
try {
  while true {
  }
} catch err {
  print("caught", err)
}
CP_EOF
"$CPLUS" "$ki_tmp" > "$ki_tmp.out" 2>&1 &
ki_pid=$!
sleep 1
kill -INT "$ki_pid"
wait "$ki_pid"; ki_code=$?
expect_eq "SIGINT tertangkap catch" "caught KeyboardInterrupt 0" "$(cat "$ki_tmp.out") $ki_code"
cat > "$ki_tmp" <<'CP_EOF'
import "threading"
try {
  threading.sleep(30000)
} catch err {
  print("caught", err)
}
CP_EOF
"$CPLUS" "$ki_tmp" > "$ki_tmp.out" 2>&1 &
ki_pid=$!
sleep 1
kill -INT "$ki_pid"
wait "$ki_pid"; ki_code=$?
expect_eq "SIGINT saat sleep tertangkap" "caught KeyboardInterrupt 0" "$(cat "$ki_tmp.out") $ki_code"
cat > "$ki_tmp" <<'CP_EOF'
while true {
}
CP_EOF
"$CPLUS" "$ki_tmp" > "$ki_tmp.out" 2>&1 &
ki_pid=$!
sleep 1
kill -INT "$ki_pid"
wait "$ki_pid"; ki_code=$?
expect_eq "SIGINT tak tertangkap" "KeyboardInterrupt 130" "$(cat "$ki_tmp.out") $ki_code"
rm -f "$ki_tmp" "$ki_tmp.out"
expect_eq "thread current main enumerate" "true true 2 true true true" "$("$CPLUS" -e 'import "threading"
let seen = {}
async fn worker() {
  seen["cur"] = threading.current_thread()
  seen["n"] = threading.active_count()
  seen["has_main"] = false
  for h in threading.thread_enumerate() { if h == threading.main_thread() { seen["has_main"] = true } }
  seen["self_native"] = threading.thread_native_id(threading.current_thread()) == threading.thread_id()
  seen["has_self"] = false
  for h in threading.thread_enumerate() { if h == threading.current_thread() { seen["has_self"] = true } }
}
let t = threading.thread_new(worker)
threading.thread_start(t)
threading.thread_join(t)
print(seen["cur"] != threading.main_thread(), seen["cur"] == t, seen["n"], seen["has_main"], seen["self_native"], seen["has_self"])')"
expect_eq "thread start dua kali ditangkap" "true" "$("$CPLUS" -e 'import "threading"
import "text"
async fn worker() { return 1 }
let t = threading.thread_new(worker)
threading.thread_start(t)
threading.thread_join(t)
try {
  threading.thread_start(t)
  print(false)
} catch e {
  print(text.contains(e, "already started"))
}')"
expect_eq "thread join diri sendiri ditangkap" "true" "$("$CPLUS" -e 'import "threading"
import "text"
let seen = {}
async fn worker() {
  try {
    threading.thread_join(threading.current_thread(), 0)
    seen["err"] = false
  } catch e {
    seen["err"] = text.contains(e, "current thread")
  }
}
let t = threading.thread_new(worker)
threading.thread_start(t)
threading.thread_join(t)
print(seen["err"])')"
expect_eq "thread belum start join langsung true" "true false nil" "$("$CPLUS" -e 'import "threading"
async fn worker() { return 1 }
let t = threading.thread_new(worker)
print(threading.thread_join(t, 0), threading.thread_is_alive(t), threading.thread_error(t))')"
expect_err "thread target bukan fungsi" "requires a function" 1 "$CPLUS" -e 'import "threading"
let t = threading.thread_new(42)'
expect_err "thread args bukan array" "args to be an array" 1 "$CPLUS" -e 'import "threading"
async fn worker(x) { return x }
let t = threading.thread_new(worker, 42)'
expect_err "thread handle jenis salah" "valid thread handle" 1 "$CPLUS" -e 'import "threading"
let e = threading.event_new()
threading.thread_start(e)'
expect_eq "timer jalan setelah interval" "ok false" "$("$CPLUS" -e 'import "threading"
let trace = []
fn fire(v) { push(trace, v) }
let tm = threading.timer_new(30, fire, ["ok"])
threading.timer_start(tm)
threading.sleep(90)
threading.yield()
print(trace[0], threading.timer_cancel(tm))')"
expect_eq "timer cancel setelah start" "true
0" "$("$CPLUS" -e 'import "threading"
let trace = []
fn fire(v) { push(trace, v) }
let tm = threading.timer_new(30, fire, ["no"])
threading.timer_start(tm)
print(threading.timer_cancel(tm))
threading.sleep(90)
threading.yield()
print(len(trace))')"
expect_eq "timer cancel sebelum start" "true
0" "$("$CPLUS" -e 'import "threading"
let trace = []
fn fire(v) { push(trace, v) }
let tm = threading.timer_new(30, fire, ["no"])
print(threading.timer_cancel(tm))
threading.timer_start(tm)
threading.sleep(90)
threading.yield()
print(len(trace))')"
expect_err "timer start dua kali" "already started" 1 "$CPLUS" -e 'import "threading"
fn fire() { return 1 }
let tm = threading.timer_new(5000, fire)
threading.timer_start(tm)
threading.timer_start(tm)'
expect_err "timer interval negatif" "non-negative" 1 "$CPLUS" -e 'import "threading"
fn fire() { return 1 }
let tm = threading.timer_new(-1, fire)'
expect_eq "local per coroutine terisolasi" "true 7 3 nil" "$("$CPLUS" -e 'import "threading"
let loc = threading.local_new()
let trace = []
async fn worker() {
  threading.local_set(loc, "x", 7)
  push(trace, threading.local_get(loc, "x"))
  threading.sleep(40)
}
let t = threading.thread_new(worker)
threading.thread_start(t)
threading.local_set(loc, "x", 3)
threading.thread_join(t)
print(trace[0] == 7, trace[0], threading.local_get(loc, "x"), threading.local_get(loc, "missing"))')"
expect_eq "local anak mulai kosong" "nil" "$("$CPLUS" -e 'import "threading"
let loc = threading.local_new()
threading.local_set(loc, "x", 3)
async fn worker() { return threading.local_get(loc, "x") }
let t = threading.thread_new(worker)
threading.thread_start(t)
threading.thread_join(t)
let seen = {}
async fn probe() { seen["v"] = threading.local_get(loc, "x") }
let p = probe()
await p
print(seen["v"])')"
expect_err "local handle jenis salah" "valid local handle" 1 "$CPLUS" -e 'import "threading"
let e = threading.event_new()
threading.local_get(e, "x")'
expect_err "local key bukan string" "key to be a string" 1 "$CPLUS" -e 'import "threading"
let loc = threading.local_new()
threading.local_set(loc, 42, 1)'
expect_eq "exit men-drain thread non-daemon" "main done
worker done" "$("$CPLUS" -e 'import "threading"
async fn slow() { threading.sleep(60); print("worker done") }
let t = threading.thread_new(slow)
threading.thread_start(t)
print("main done")')"
expect_eq "exit daemon park tidak ditunggu" "main done
exited:0" "$(timeout 15 "$CPLUS" -e 'import "threading"
let e = threading.event_new()
async fn daemon_worker() { threading.event_wait(e); print("daemon ran") }
let d = threading.thread_new(daemon_worker, [], "d", true)
threading.thread_start(d)
threading.yield()
print("main done")' ; echo "exited:$?")"
expect_eq "exit daemon komputasi dibatalkan" "main done
exited:0" "$(timeout 15 "$CPLUS" -e 'import "threading"
async fn busy() { let x = 0; while true { x = x + 1 } }
let d = threading.thread_new(busy, [], "d", true)
threading.thread_start(d)
threading.yield()
print("main done")' ; echo "exited:$?")"
expect_eq "exit campuran daemon dan non-daemon" "main done
worker done
exited:0" "$(timeout 15 "$CPLUS" -e 'import "threading"
let e = threading.event_new()
async fn daemon_worker() { threading.event_wait(e); print("daemon ran") }
async fn slow() { threading.sleep(50); print("worker done") }
let d = threading.thread_new(daemon_worker, [], "d", true)
let t = threading.thread_new(slow)
threading.thread_start(d)
threading.thread_start(t)
threading.yield()
print("main done")' ; echo "exited:$?")"
expect_eq "exit non-daemon park selamanya tidak menggantung" "main done
exited:0" "$(timeout 15 "$CPLUS" -e 'import "threading"
let e = threading.event_new()
async fn stuck() { threading.event_wait(e); print("stuck ran") }
let t = threading.thread_new(stuck)
threading.thread_start(t)
threading.yield()
print("main done")' ; echo "exited:$?")"
expect_eq "daemon getter setter sebelum start" "false
true
false
true" "$("$CPLUS" -e 'import "threading"
import "text"
async fn worker() { return 1 }
let t = threading.thread_new(worker)
print(threading.thread_daemon(t))
threading.thread_set_daemon(t, true)
print(threading.thread_daemon(t))
threading.thread_set_daemon(t, false)
print(threading.thread_daemon(t))
threading.thread_start(t)
try { threading.thread_set_daemon(t, true); print(false) } catch e { print(text.contains(e, "already started")) }
threading.thread_join(t)')"
expect_eq "switch_interval default dan set" "5
5 0
0 123" "$("$CPLUS" -e 'import "threading"
print(threading.switch_interval())
print(threading.switch_interval(0), threading.switch_interval())
print(threading.switch_interval(123), threading.switch_interval(5))')"
expect_err "switch_interval negatif" "non-negative" 1 "$CPLUS" -e 'import "threading"
threading.switch_interval(-1)'
expect_eq "interval besar menahan saklar checkpoint" "false 5000
200000" "$("$CPLUS" -e 'import "threading"
let gate = {"started": false, "n": 0}
async fn worker() {
  gate["started"] = true
  let i = 0
  while i < 200000 { i = i + 1 }
  gate["n"] = i
}
threading.switch_interval(60000)
let t = worker()
let x = 0
while x < 5000 { x = x + 1 }
print(gate["started"], x)
await t
threading.switch_interval(5)
print(gate["n"])')"
expect_eq "dua loop cpu bergantian tanpa kelaparan" "1 2 1 2 12" "$("$CPLUS" -e 'import "threading"
threading.switch_interval(0)
let trace = []
async fn spinner(id) {
  for i in range(6) {
    let k = 0
    while k < 30000 { k = k + 1 }
    push(trace, id)
  }
}
let a = spinner(1)
let b = spinner(2)
await a
await b
print(trace[0], trace[1], trace[2], trace[3], len(trace))')"
expect_eq "loop native json menyerahkan token" "200000 true 1" "$("$CPLUS" -e 'import "threading"
import "json"
threading.switch_interval(0)
let gate = {"built": false}
let trace = []
async fn worker() {
  let arr = []
  for i in range(200000) { push(arr, 12345) }
  gate["built"] = true
  let text = json.stringify(arr)
  let doc = json.parse(text)
  push(trace, len(doc))
}
let t = worker()
while not gate["built"] { threading.yield() }
threading.yield()
let count = 0
while len(trace) == 0 { count = count + 1 }
await t
print(trace[0], count > 0, len(trace))')"
expect_eq "else if"     "B"     "$("$CPLUS" -e 'let n = 85
if n >= 90 { print("A") } else if n >= 80 { print("B") } else { print("C") }')"
expect_eq "modulo"      "2"     "$("$CPLUS" -e 'print(17 % 5)')"
expect_eq "and/or/not"  "1"     "$("$CPLUS" -e 'print(not nil and (1 or 2))')"
expect_eq "or sebagai default" "anon" "$("$CPLUS" -e 'let n = nil
print(n or "anon")')"
expect_eq "short-circuit" "false" "$("$CPLUS" -e 'fn boom() { print("BOOM") }
print(false and boom())')"
expect_eq "for range"   "0 1 2" "$("$CPLUS" -e 'for i in range(3) { print(i) }' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "for step"    "10 7 4 1" "$("$CPLUS" -e 'for i in range(10, 0, -3) { print(i) }' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "for array"   "lagu 2 true" "$("$CPLUS" -e 'let song = ["lagu", 2, true]
for item in song { print(item) }' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "for array closure" "10 20" "$("$CPLUS" -e 'let fns = []
for item in [10, 20] { push(fns, fn() { return item }) }
print(fns[0](), fns[1]())')"
expect_eq "for array break/continue" "1 3" "$("$CPLUS" -e 'for item in [1, 2, 3, 4] {
  if item == 2 { continue }
  if item == 4 { break }
  print(item)
}' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "for dictionary (key)" "b=2 a=1" "$("$CPLUS" -e 'let d = {"b": 2, "a": 1}
for k in d { print("${k}=${d[k]}") }' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "for dictionary snapshot" "a 2" "$("$CPLUS" -e 'let d = {"a": 1}
for k in d { d["baru"] = 2; print(k) }
print(len(d))' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "for dictionary closure" "a b" "$("$CPLUS" -e 'let fns = []
for k in {"a": 1, "b": 2} { push(fns, fn() { return k }) }
print(fns[0](), fns[1]())')"
expect_eq "for dictionary return" "b" "$("$CPLUS" -e 'fn cari() {
  for k in {"a": 1, "b": 2} { if k == "b" { return k } }
  return "tidak"
}
print(cari())')"
expect_eq "for string"     "h a l o" "$("$CPLUS" -e 'for c in "halo" { print(c) }' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "for string closure" "a b" "$("$CPLUS" -e 'let fns = []
for c in "ab" { push(fns, fn() { return c }) }
print(fns[0](), fns[1]())')"
expect_eq "for kosong"     "done" "$("$CPLUS" -e 'for k in {} { print(k) }
for c in "" { print(c) }
print("done")')"
expect_eq "builtin sebagai nilai: len" "3" "$("$CPLUS" -e 'let f = len
print(f("abc"))')"
expect_eq "builtin sebagai nilai: print" "halo" "$("$CPLUS" -e 'let p = print
p("halo")')"
expect_eq "builtin higher-order" "5 42 7" "$("$CPLUS" -e 'fn apply(f, x) { return f(x) }
print(apply(len, "hello"), apply(int, "42"), apply(str, 7))')"
expect_eq "builtin di array/dict" "5 99 5" "$("$CPLUS" -e 'let a = [len, str]
let d = {}
d["f"] = len
print(a[0]("hello"), a[1](99), d["f"]("hello"))')"
expect_eq "builtin type/eq/interp" "function true false <fn>" "$("$CPLUS" -e 'print(type(len), len == len, len == print, "${len}")')"
expect_eq "builtin ditimpa user" "99" "$("$CPLUS" -e 'let len = fn(x) { return 99 }
print(len("abc"))')"
expect_eq "spawn sebagai nilai" "42" "$("$CPLUS" -e 'fn hitung(x) { return x + 1 }
let s = spawn
print(await s(hitung, 41))')"
expect_err "spawn builtin ditolak" "cannot spawn a builtin" 1 "$CPLUS" -e 'spawn(len, "abc")'
expect_eq "let ganda menimpa" "2" "$("$CPLUS" -e 'let x = 1
let x = 2
print(x)')"
expect_eq "parameter default" "Halo, Ayu Halo, Budi" "$("$CPLUS" -e 'fn greet(name, prefix = "Halo") {
  return prefix + ", " + name
}
print(greet("Ayu"), greet("Budi", "Halo"))')"
expect_eq "default memakai argumen sebelumnya" "5 9" "$("$CPLUS" -e 'fn next(n, result = n + 1) { return result }
print(next(4), next(4, 9))')"
expect_err "argumen default terlalu sedikit" "expects 1 to 2 argument(s)" 1 "$CPLUS" -e 'fn f(a, b = 2) { return a + b }
f()'
expect_err "argumen default terlalu banyak" "expects 1 to 2 argument(s)" 1 "$CPLUS" -e 'fn f(a, b = 2) { return a + b }
f(1, 2, 3)'
expect_eq "substr"      "dunia" "$("$CPLUS" -e 'print(substr("halo dunia", 5, 5))')"
expect_eq "import math" "9"     "$("$CPLUS" -e 'import "math"
print(math.max(3, 9))')"
expect_eq "import text" "cba"   "$("$CPLUS" -e 'import "text"
print(text.reverse("abc"))')"

echo "== pesan error"
error_file=$(mktemp)
printf 'let aman = 1\nprint(1 / 0)\n' > "$error_file"
expect_err "lokasi file + nomor baris" "$error_file:2" 1 "$CPLUS" "$error_file"
expect_err "cuplikan baris error" "print(1 / 0)" 1 "$CPLUS" "$error_file"
# caret '^' harus jatuh di token penyebab: padding = col-1 spasi
caret_exp=$(printf '       | %26s^' '')
expect_eq "caret di operator overflow" "Error line 1: integer overflow
  --> <command line>:1
     1 | print(9223372036854775807 + 1)
$caret_exp" "$("$CPLUS" -e 'print(9223372036854775807 + 1)' 2>&1)"
caret_exp=$(printf '       | %12s^' '')
expect_eq "caret di operator / (indentasi)" "Error line 1: division by zero
  --> <command line>:1
     1 |     print(1 / 0)
$caret_exp" "$("$CPLUS" -e '    print(1 / 0)' 2>&1)"
caret_exp=$(printf '       | %8s^' '')
expect_eq "caret di literal kebesaran" "Parse error line 1: integer literal too large (max 9223372036854775807)
  --> <command line>:1
     1 | let x = 9223372036854775808
$caret_exp" "$("$CPLUS" -e 'let x = 9223372036854775808' 2>&1)"
rm -f "$error_file"
expect_err "lokasi error di modul" "error_module.cp:2" 1 "$CPLUS" tests/fixtures/error_main.cp
expect_err "cuplikan error di modul" "return 1 / 0" 1 "$CPLUS" tests/fixtures/error_main.cp
expect_err "pembagian nol"   "division by zero"        1 "$CPLUS" -e 'print(1 / 0)'
expect_err "modulo nol"      "modulo by zero"          1 "$CPLUS" -e 'print(1 % 0)'
expect_err "variabel hilang" "unknown variable 'zzz'"  1 "$CPLUS" -e 'print(zzz)'
expect_err "assign tanpa let" "is not defined"         1 "$CPLUS" -e 'x = 3'
expect_eq "compound assign variabel" "8001 1 ha!" "$("$CPLUS" -e 'let PORT = 8000
PORT += 1
let x = 10
x -= 3
x *= 4
x /= 5
x %= 4
let s = "ha"
s += "!"
print(PORT, x, s)')"
expect_eq "compound assign index/member" "[1, 12, 3] {n: 10}" "$("$CPLUS" -e 'let a = [1, 2, 3]
a[1] += 10
let d = {"n": 5}
d["n"] *= 3
d.n -= 5
print(a, d)')"
expect_err "compound assign tanpa let" "is not defined" 1 "$CPLUS" -e 'x += 1'
expect_err "compound assign bagi nol" "division by zero" 1 "$CPLUS" -e 'let x = 1
x /= 0'
expect_err "compound assign target salah" "compound assignment target must be" 1 "$CPLUS" -e 'let x = 1
x + 1 += 2'
expect_err "jumlah argumen"  "expects 1 argument"      1 "$CPLUS" -e 'fn f(a) { return a }
f(1, 2)'
expect_err "modul tidak ada" "not found"               1 "$CPLUS" -e 'import "tidak_ada"'
expect_err "step nol"        "step cannot be 0"        1 "$CPLUS" -e 'for i in range(0, 5, 0) { }'
expect_err "for bukan iterable" "requires an array, dictionary, or string" 1 "$CPLUS" -e 'for i in 3 { }'
expect_err "escape oktal NUL" "source string literal" 1 "$CPLUS" -e 'print("\000")'
expect_err "escape oktal terlalu besar" "at most \\377" 1 "$CPLUS" -e 'print("\400")'
expect_err "string tak tertutup" "unclosed"            1 "$CPLUS" -e 'print("${1")'
# batas int 64-bit: 9223372036854775808 hanya sah sebagai magnitudo
# -9223372036854775808; overflow aritmetika adalah error runtime yang
# bisa ditangkap try/catch (bukan wrap, bukan crash).
expect_eq "literal INT64_MIN" "-9223372036854775808" "$("$CPLUS" -e 'print(-9223372036854775808)')"
expect_eq "literal INT64_MAX" "9223372036854775807" "$("$CPLUS" -e 'print(9223372036854775807)')"
expect_eq "INT32_MAX + 1 kini valid" "2147483648" "$("$CPLUS" -e 'print(2147483647 + 1)')"
expect_err "literal angka terlalu besar" "integer literal too large" 1 "$CPLUS" -e 'print(9223372036854775809)'
expect_err "literal 9223372036854775808 polos ditolak" "integer literal too large" 1 "$CPLUS" -e 'print(9223372036854775808)'
expect_err "overflow penjumlahan" "integer overflow" 1 "$CPLUS" -e 'print(9223372036854775807 + 1)'
expect_err "overflow pengurangan" "integer overflow" 1 "$CPLUS" -e 'print(-9223372036854775808 - 1)'
expect_err "overflow perkalian" "integer overflow" 1 "$CPLUS" -e 'print(9223372036854775807 * 2)'
expect_err "overflow negasi INT_MIN" "integer overflow" 1 "$CPLUS" -e 'print(-(-9223372036854775808))'
expect_err "overflow INT_MIN / -1" "integer overflow" 1 "$CPLUS" -e 'print(-9223372036854775808 / -1)'
expect_err "overflow INT_MIN % -1" "integer overflow" 1 "$CPLUS" -e 'print(-9223372036854775808 % -1)'
expect_eq "overflow bisa ditangkap try" "ditangkap: Error line 1: integer overflow" \
    "$("$CPLUS" -e 'try { print(9223372036854775807 + 1) } catch e { print("ditangkap:", e) }')"
expect_eq "INT64_MIN + 1 tetap valid" "-9223372036854775807" "$("$CPLUS" -e 'print(-9223372036854775808 + 1)')"
expect_eq "banding int64 eksak di atas 2^53" "false true" \
    "$("$CPLUS" -e 'print(9007199254740993 == 9007199254740992, 9007199254740993 > 9007199254740992)')"
expect_eq "indeks array raksasa jadi nil" "nil" \
    "$("$CPLUS" -e 'let a = [10, 20]; print(a[4294967296])')"
expect_eq "int() string batas 64-bit" "9223372036854775807 nil" \
    "$("$CPLUS" -e 'print(int("9223372036854775807"), int("9223372036854775808"))')"
expect_eq "json.parse integer 64-bit" "9223372036854775807 number string" \
    "$("$CPLUS" -e 'import "json"
let v = json.parse("{\"big\":9223372036854775807,\"huge\":9223372036854775808}")
print(v["big"], type(v["big"]), type(v["huge"]))')"

echo "== try / catch"
expect_eq "catch bagi nol"   "ditangkap: Error line 1: division by zero" \
    "$("$CPLUS" -e 'try { print(1 / 0) } catch e { print("ditangkap:", e) }')"
expect_eq "tanpa error"      "ok" "$("$CPLUS" -e 'try { print("ok") } catch e { print("tidak jalan") }')"
expect_eq "variabel hilang"  "Error line 2: unknown variable 'zzz'" "$("$CPLUS" -e 'try {
  print(zzz)
} catch e {
  print(e)
}')"
expect_eq "return di try"    "5 gagal" "$("$CPLUS" -e 'fn aman(a, b) {
  try { return a / b } catch e { return "gagal" }
}
print(aman(10, 2), aman(1, 0))')"
expect_eq "break/continue"   "0 2" "$("$CPLUS" -e 'for i in range(5) {
  try {
    if i == 1 { continue }
    if i == 3 { break }
    print(i)
  } catch e { print("x") }
}' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "try bersarang"    "dalam luar" "$("$CPLUS" -e 'try {
  try { print(1 % 0) } catch a { print("dalam"); print(nope) }
} catch b { print("luar") }' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "variabel e lokal" "1" "$("$CPLUS" -e 'let e = 1
try { print(1 / 0) } catch e { }
print(e)')"
expect_eq "rekursi tertangkap" "dalam lanjut" "$("$CPLUS" -e 'fn r(n) { return r(n + 1) }
try { r(0) } catch e { print("dalam") }
print("lanjut")' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "import gagal"     "tangkap" "$("$CPLUS" -e 'try { import "tidak_ada" } catch e { print("tangkap") }')"
expect_err "error di catch lolos" "unknown variable 'nope'" 1 "$CPLUS" -e 'try { print(1 / 0) } catch e { print(nope) }'
expect_err "try tanpa catch/finally"  "must be followed by 'catch' or 'finally'" 1 "$CPLUS" -e 'try { print(1) }'
expect_err "catch tanpa nama" "catch requires a variable name" 1 "$CPLUS" -e 'try { print(1) } catch { }'
expect_err "finally tanpa blok" "finally requires a '{ ... }' block" 1 "$CPLUS" -e 'try { print(1) } finally print(2)'

echo "== try / finally"
expect_eq "finally jalan saat sukses" "coba selesai" \
    "$("$CPLUS" -e 'try { print("coba") } finally { print("selesai") }' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "finally jalan saat error tertangkap" "tangkap selesai" \
    "$("$CPLUS" -e 'try { print(1 / 0) } catch e { print("tangkap") } finally { print("selesai") }' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "finally jalan saat error tak tertangkap" "selesai" \
    "$("$CPLUS" -e 'try { print(1 / 0) } finally { print("selesai") }' 2>/dev/null)"
expect_eq "finally sebelum return" "f 1" \
    "$("$CPLUS" -e 'fn f() { try { return 1 } finally { print("f") } } print(f())' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "finally pada break/continue" "0 f0 f1 2 f2 f3" \
    "$("$CPLUS" -e 'for i in range(5) {
  try {
    if i == 1 { continue }
    if i == 3 { break }
    print(i)
  } finally { print("f" + str(i)) }
}' | tr '\n' ' ' | sed 's/ $//')"
expect_eq "finally jalan saat error di catch" "bersih" \
    "$("$CPLUS" -e 'try { print(1 / 0) } catch e { print(nope) } finally { print("bersih") }' 2>/dev/null)"
expect_eq "error di finally menimpa alur" "c" \
    "$("$CPLUS" -e 'try { print(1 / 0) } catch e { print("c") } finally { print(nope) }' 2>/dev/null)"
expect_err "error di catch tetap diteruskan" "unknown variable 'nope'" 1 \
    "$CPLUS" -e 'try { print(1 / 0) } catch e { print(nope) } finally { print("bersih") }'
expect_err "return di finally ditolak" "return inside finally" 1 \
    "$CPLUS" -e 'fn f() { try { return 1 } finally { return 2 } } print(f())'
expect_err "break di finally ditolak" "break/continue inside finally" 1 \
    "$CPLUS" -e 'for i in range(2) { try { print(i) } finally { break } }'
expect_eq "try-finally bersarang" "dalam luar luar-fin" \
    "$("$CPLUS" -e 'try {
  try { print(1 / 0) } finally { print("dalam") }
} catch e { print("luar") } finally { print("luar-fin") }' | tr '\n' ' ' | sed 's/ $//')"

echo "== exit"
expect_eq "exit() default 0" "0" "$("$CPLUS" -e 'exit()'; echo $?)"
expect_eq "exit(3) exit code" "3" "$("$CPLUS" -e 'exit(3)'; echo $?)"
expect_eq "exit menghentikan skrip" "a 3" \
    "$({ "$CPLUS" -e 'print("a"); exit(3); print("b")'; echo $?; } | tr '\n' ' ' | sed 's/ $//')"
expect_eq "exit tidak ditangkap catch" "5" \
    "$("$CPLUS" -e 'try { exit(5) } catch e { print("tertangkap") }'; echo $?)"
expect_eq "exit tetap menjalankan finally" "bersih 2" \
    "$({ "$CPLUS" -e 'try { exit(2) } finally { print("bersih") }'; echo $?; } | tr '\n' ' ' | sed 's/ $//')"
expect_eq "exit di REPL mengakhiri sesi" "4" \
    "$(printf 'exit(4)\nprint("tidak")\n' | "$CPLUS" >/dev/null 2>&1; echo $?)"
expect_err "exit kode di luar rentang" "between 0 and 255" 1 "$CPLUS" -e 'exit(256)'
expect_err "exit kode bukan angka" "requires a number" 1 "$CPLUS" -e 'exit("2")'
expect_err "exit argumen berlebih" "at most 1 argument" 1 "$CPLUS" -e 'exit(1, 2)'
expect_err "error di finally menggantikan exit" "unknown variable 'nope'" 1 \
    "$CPLUS" -e 'try { exit(3) } finally { print(nope) }'

echo "== modul http"
expect_err "http: url bukan string"  "requires url to be a string" 1 "$CPLUS" -e 'import "http"
http.get(1)'
expect_err "http: fungsi tidak ada"  "has no function 'nope'"       1 "$CPLUS" -e 'import "http"
http.nope("x")'
expect_err "http.post_json: argumen" "requires 2 argument(s)" 1 "$CPLUS" -e 'import "http"
http.post_json("u")'
expect_err "http.post_json: body bukan string" "requires body to be a string" 1 "$CPLUS" -e 'import "http"
http.post_json("u", 1)'
expect_eq "http.status() awal" "0" "$("$CPLUS" -e 'import "http"
print(http.status())')"
expect_err "http: options bukan dictionary" "options must be a dictionary" 1 "$CPLUS" -e 'import "http"
http.get("http://127.0.0.1:1/", 1)'
if [ "$has_curl" = yes ]; then
    expect_err "http: headers bukan dictionary" "option 'headers' must be a dictionary" 1 "$CPLUS" -e 'import "http"
http.get("http://127.0.0.1:1/", {"headers": 1})'
    expect_err "http: header berisi CRLF" "contains CR or LF" 1 "$CPLUS" -e 'import "http"
http.get("http://127.0.0.1:1/", {"headers": {"X-Test": "a\r\nInjected: 1"}})'
else
    echo "  skip  http validasi header (build tanpa libcurl)"
fi
expect_err "http.request: method kosong" "requires a non-empty method" 1 "$CPLUS" -e 'import "http"
http.request("", "http://127.0.0.1:1/")'
expect_err "http.request: method invalid" "method may only contain" 1 "$CPLUS" -e 'import "http"
http.request("GE T", "http://127.0.0.1:1/")'
expect_err "http.request: body bukan string" "option 'body' must be a string" 1 "$CPLUS" -e 'import "http"
http.request("POST", "http://127.0.0.1:1/", {"body": 1})'
if ! command -v python3 >/dev/null 2>&1; then
    echo "  skip  request nyata (python3 tidak ada)"
elif "$CPLUS" -e 'import "http"
http.get("http://127.0.0.1:1/")' 2>&1 | grep -q "without libcurl"; then
    echo "  skip  request nyata (C+ dibangun tanpa libcurl)"
else
    portfile=$(mktemp)
    python3 tests/http_server.py > "$portfile" &
    srv=$!
    i=0; while [ ! -s "$portfile" ] && [ "$i" -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
    port=$(cat "$portfile"); rm -f "$portfile"
    U="http://127.0.0.1:$port"
    expect_eq "res.text"         "halo dari server" "$("$CPLUS" -e "import \"http\"
let res = http.get(\"$U/api\")
print(res.text)")"
    expect_eq "res.status_code"  "200" "$("$CPLUS" -e "import \"http\"
let res = http.get(\"$U/api\")
print(res.status_code)")"
    expect_eq "res.ok"           "true false" "$("$CPLUS" -e "import \"http\"
let a = http.get(\"$U/api\")
let b = http.get(\"$U/404\")
print(a.ok, b.ok)")"
    expect_eq "res.headers"      "dictionary cplus-test text/plain" "$("$CPLUS" -e "import \"http\"
let res = http.get(\"$U/api\")
print(type(res.headers), res.headers[\"x-test\"], res.headers[\"content-type\"])")"
    expect_eq "headers redirect final" "cplus-test none" "$("$CPLUS" -e "import \"http\"
let res = http.get(\"$U/pindah\")
print(res.headers[\"x-test\"], res.headers[\"x-redirect\"] or \"none\")")"
    expect_eq "404 bukan error"  "404 tidak ada" "$("$CPLUS" -e "import \"http\"
let res = http.get(\"$U/404\")
print(res.status_code, res.text)")"
    expect_eq "print(res)"       "halo dari server" "$("$CPLUS" -e "import \"http\"
let res = http.get(\"$U/api\")
print(res)")"
    expect_eq "interpolasi res"  "body: halo dari server" "$("$CPLUS" -e "import \"http\"
let res = http.get(\"$U/api\")
print(\"body: \${res}\")")"
    expect_eq "http.status()"    "200" "$("$CPLUS" -e "import \"http\"
let res = http.get(\"$U/api\")
print(http.status())")"
    expect_eq "http.post"        "terima: nama=budi&umur=20 (application/x-www-form-urlencoded)" \
        "$("$CPLUS" -e "import \"http\"
let res = http.post(\"$U/api\", \"nama=budi&umur=20\")
print(res.text)")"
    expect_eq "ikut redirect"    "halo dari server" "$("$CPLUS" -e "import \"http\"
print(http.get(\"$U/pindah\").text)")"
    expect_eq "gagal -> catch"   "tertangkap" "$("$CPLUS" -e 'import "http"
try {
  let res = http.get("http://127.0.0.1:1/")
  print("tidak boleh sampai sini")
} catch e {
  print("tertangkap")
}')"
    expect_err "gagal tanpa catch" "http.get() failed" 1 "$CPLUS" -e 'import "http"
let res = http.get("http://127.0.0.1:1/")'
    expect_err "file:// ditolak"   "http.get() failed" 1 "$CPLUS" -e 'import "http"
http.get("file:///etc/passwd")'
    expect_eq "http.post_json"   "terima: {} (application/json)" "$("$CPLUS" -e "import \"http\"
let res = http.post_json(\"$U/api\", \"{}\")
print(res.text)")"
    expect_eq "http.post_json kutip" "terima: {\"a\": \"b\"} (application/json)" "$("$CPLUS" -e "import \"http\"
let res = http.post_json(\"$U/api\", \"{\\\"a\\\": \\\"b\\\"}\")
print(res.text)")"
expect_eq "http binary body" "00010200ff" "$("$CPLUS" -e "import \"crypto\"
import \"http\"
let res = http.request(\"POST\", \"$U/binary\", {\"body\": crypto.hex_decode(\"00010200ff\")})
print(res.text)")"
    expect_eq "http + json"      "Hello, World! 200 Budi dua" "$("$CPLUS" -e "import \"http\"
import \"json\"
let res = http.get(\"$U/json\")
print(json.get(res.text, \"message\"), json.get(res.text, \"status\"), json.get(res.text, \"user.name\"), json.get(res.text, \"items.1.title\"))")"
    expect_eq "custom header"    "halo" "$("$CPLUS" -e "import \"http\"
let res = http.get(\"$U/echo\", {\"headers\": {\"X-Custom\": \"halo\"}})
print(res.text)")"
    expect_err "http: header berisi NUL" "must not contain NUL bytes" 1 "$CPLUS" -e "import \"crypto\"
import \"http\"
http.get(\"$U/echo\", {\"headers\": {\"X-Test\": crypto.hex_decode(\"610062\")}})"
    expect_eq "custom header post" "z" "$("$CPLUS" -e "import \"http\"
let res = http.post(\"$U/echo\", \"a=1\", {\"headers\": {\"X-Custom\": \"z\"}})
print(res.text)")"
    expect_eq "headers_all + cookies" "3 3 a=3; Secure" "$("$CPLUS" -e "import \"http\"
let res = http.get(\"$U/cookies\")
print(len(res.headers_all[\"set-cookie\"]), len(res.cookies), res.headers[\"set-cookie\"])")"
    expect_eq "http.request PUT" "PUT" "$("$CPLUS" -e "import \"http\"
let res = http.request(\"PUT\", \"$U/method\", {\"body\": \"x=1\"})
print(res.text)")"
    expect_eq "follow_redirects false" "302 /api" "$("$CPLUS" -e "import \"http\"
let res = http.get(\"$U/pindah\", {\"follow_redirects\": false})
print(res.status_code, res.headers[\"location\"])")"
    expect_eq "max_redirects 0"  "302" "$("$CPLUS" -e "import \"http\"
let res = http.get(\"$U/pindah\", {\"max_redirects\": 0})
print(res.status_code)")"
    kill "$srv" 2>/dev/null
    wait "$srv" 2>/dev/null
fi

echo "== escape string"
expect_eq "escape: \\n \\t"      "a	b" "$("$CPLUS" -e 'print("a\tb")')"
expect_eq "escape: baris baru"   "a
b"  "$("$CPLUS" -e 'print("a\nb")')"
expect_eq "escape: kutip"        'dia bilang "halo"' "$("$CPLUS" -e 'print("dia bilang \"halo\"")')"
expect_eq "escape: backslash"    'a\b' "$("$CPLUS" -e 'print("a\\b")')"
expect_eq "escape: backslash di akhir" '\' "$("$CPLUS" -e 'print("\\")')"
expect_eq "escape: tak dikenal tetap" 'C:\dir' "$("$CPLUS" -e 'print("C:\dir")')"
expect_eq "escape: \\$ bukan interpolasi" '${x} $' "$("$CPLUS" -e 'let x = 1
print("\${x} \$")')"
expect_eq "escape + interpolasi" 'Halo, "Budi"!' "$("$CPLUS" -e 'let n = "Budi"
print("Halo, \"${n}\"!")')"
expect_eq "escape: panjang string" "5" "$("$CPLUS" -e 'print(len("a\"b\\c"))')"
expect_eq "escape: baris berikut lanjut" "ok" "$("$CPLUS" -e 'print("a\"")
print("ok")' | tail -1)"
expect_eq "escape: hex byte"        "AB"    "$("$CPLUS" -e 'print("\x41\x42")')"
expect_eq "escape: hex panjang"     "1"     "$("$CPLUS" -e 'print(len("\x41"))')"
expect_eq "escape: hex ESC"         "^[[31mred^[[0m" "$("$CPLUS" -e 'print("\x1b[31mred\x1b[0m")' | cat -v)"
expect_eq "escape: oktal ESC"       "^[[92mgreen^[[0m" "$("$CPLUS" -e 'let G = "\033[92m"
print(G + "green\033[0m")' | cat -v)"
expect_eq "escape: hex tak valid"   '\xZZ'  "$("$CPLUS" -e 'print("\xZZ")')"
expect_eq "escape: hex bukan interpolasi" '${1+1}' "$("$CPLUS" -e 'print("\x24{1+1}")')"
expect_eq "escape: unicode"         'é'     "$("$CPLUS" -e 'print("\u00e9")')"
expect_eq "escape: unicode byte"    "2"     "$("$CPLUS" -e 'print(len("\u00e9"))')"
expect_eq "escape: unicode panah"   '→'     "$("$CPLUS" -e 'print("\u2192")')"
expect_eq "escape: unicode emoji"   '😀'    "$("$CPLUS" -e 'print("\uD83D\uDE00")')"

echo "== string petik satu"
expect_eq "petik satu: dasar" "halo" "$("$CPLUS" -e "print('halo')")"
expect_eq "petik satu: escape kutip" "it's" "$("$CPLUS" -e "print('it\\'s')")"
expect_eq "petik satu: interpolasi" "halo Budi" "$("$CPLUS" -e "let n = \"Budi\"
print('halo \${n}')")"
expect_eq "petik satu: berisi kutip ganda" 'dia "hebat"' "$("$CPLUS" -e "print('dia \"hebat\"')")"
expect_eq "interpolasi: string bersarang berinterpolasi" "3" "$("$CPLUS" -e "print('\${len(\"a\${1}b\")}')")"
expect_eq "petik dua: berisi petik satu" "it's" "$("$CPLUS" -e "print(\"it's\")")"
expect_eq "petik satu: multi-baris" "a
b" "$("$CPLUS" -e "print('a
b')")"
expect_eq "pemisah ';'" "1 2" "$("$CPLUS" -e 'print(1); print(2)' | tr '\n' ' ' | sed 's/ $//')"

echo "== tipe bytes, tuple, set, range"
expect_eq "bytes: literal, tipe, indeks" "bytes 3 65 0 98 98" "$("$CPLUS" -e 'let b = b"A\x00b"
print(type(b), len(b), b[0], b[1], b[2], b[-1])')"
expect_eq "bytes: escape NUL dan oktal" "4 0001ff 0041" "$("$CPLUS" -e 'import "crypto"
print(len(b"\0\000\x00\u0000"), crypto.hex_encode(b"\0\x01\377"), crypto.hex_encode(b'"'"'\0A'"'"'))')"
expect_eq "bytes: operasi" "true false true true true true 97" "$("$CPLUS" -e 'let b = b"ab"
print(b == b"ab", b == "ab", b + b"cd" == b"abcd", b * 2 == b"abab", 2 * b"a" == b"aa", substr(b, 1, 1) == b"b", ord(b))')"
expect_eq "bytes: membership" "true true false true" "$("$CPLUS" -e 'print(65 in b"ABC", b"BC" in b"ABC", 0 in b"A", 0 in b"\0")')"
expect_eq "bytes: iterasi" "[65, 66]" "$("$CPLUS" -e 'let out = []
for x in b"AB" { push(out, x) }
print(out)')"
expect_eq "bytes: konstruktor" "true true true true true 1" "$("$CPLUS" -e 'print(bytes(3) == b"\0\0\0", bytes([65, 66]) == b"AB", bytes(range(3)) == b"\0\1\2", bytes("x") == b"x", bytes(set([65])) == b"A", len(set([65])))')"
expect_err "bytes: immutable" "cannot assign to bytes (immutable)" 1 "$CPLUS" -e 'let b = b"a"
b[0] = 66'
expect_err "bytes: literal tak tertutup" "unclosed bytes literal" 1 "$CPLUS" -e 'print(b"abc)'
expect_eq "tuple: literal dan konstruktor" "tuple 3 1 x y true true
() 1 true true" "$("$CPLUS" -e 'let t = (1, "x", b"y")
let u = tuple([1, "x", b"y"])
print(type(t), len(t), t[0], t[1], t[-1], t == u, t == (1, "x", b"y"))
print(tuple(), len((1,)), (1, 2) + (3,) == (1, 2, 3), (1, 2) * 2 == (1, 2, 1, 2))')"
expect_eq "tuple: iterasi dan indeks" "[2, 3] true true nil true" "$("$CPLUS" -e 'let out = []
for v in (2, 3) { push(out, v) }
print(out, 3 in (2, 3), 4 not in (2, 3), (2, 3)[5], tuple(range(3)) == (0, 1, 2))')"
expect_err "tuple: immutable" "cannot assign to tuple (immutable)" 1 "$CPLUS" -e 'let t = (1, 2)
t[0] = 3'
expect_eq "set: dasar dan metode" "set 3 true true true
3 true
2 false
1
false" "$("$CPLUS" -e 'let s = set([1, 2, 2, 3])
print(type(s), len(s), 2 in s, 4 not in s, s == set([3, 2, 1]))
let m = set([1, 2])
m.add(2)
m.add(3)
print(len(m), m.contains(3))
m.discard(2)
m.discard(99)
print(len(m), 2 in m)
m.remove(3)
print(len(m))
add(m, 7)
remove(m, 7)
discard(m, 99)
print(contains(m, 7))')"
expect_eq "set: referensi dan hashable" "2 true true true 3
6" "$("$CPLUS" -e 'let a = set([1])
let b = a
a.add(2)
print(len(b), (1, 2) in set([(1, 2), b"a", "a"]), b"a" in set([(1, 2), b"a", "a"]), "a" in set([(1, 2), b"a", "a"]), len(set([(1, 2), b"a", "a"])))
let n = 0
for v in set([1, 2, 3]) { n += v }
print(n)')"
expect_err "set: remove hilang" "value not found in set" 1 "$CPLUS" -e 'let s = set()
s.remove(1)'
expect_err "set: elemen tidak hashable" "must be hashable" 1 "$CPLUS" -e 'set([[]])'
expect_err "set: add tidak hashable" "must be hashable" 1 "$CPLUS" -e 'let s = set()
s.add([1])'
expect_eq "set: iterasi dan kesetaraan" "6 1 true" "$("$CPLUS" -e 'let n = 0
for v in set([1, 2, 3]) { n += v }
print(n, len(set([1, 1])), set([1, 2]) == set([2, 1]))')"
expect_eq "range: nilai dan indeks" "range 5 1 3 9 9 nil true false" "$("$CPLUS" -e 'let r = range(1, 10, 2)
print(type(r), len(r), r[0], r[1], r[4], r[-1], r[9], 5 in r, 6 in r)')"
expect_eq "range: repr, sebanding, len" "range(0, 5) range(1, 5) range(5, 0, -2) true false 0 0" "$("$CPLUS" -e 'print(range(5), range(1, 5), range(5, 0, -2), range(1, 10, 2) == range(1, 10, 2), range(1, 10, 2) == range(1, 10, 3), len(range(1, 0)), len(range(0, 0)))')"
expect_eq "range: iterasi dan membership negatif" "[5, 3, 1] true false" "$("$CPLUS" -e 'let out = []
for x in range(5, 0, -2) { push(out, x) }
print(out, 1 in range(5, 0, -2), 4 in range(5, 0, -2))')"
expect_eq "truthiness tipe baru" "0 1 0 0 0 1" "$("$CPLUS" -e 'print(b"" and 1 or 0, b"x" and 1 or 0, tuple() and 1 or 0, set() and 1 or 0, range(0) and 1 or 0, range(1) and 1 or 0)')"
expect_err "range: step nol" "step cannot be 0" 1 "$CPLUS" -e 'range(0, 5, 0)'
expect_err "range: tanpa argumen" "takes 1 to 3 arguments" 1 "$CPLUS" -e 'range()'
expect_err "range: argumen bukan angka" "must be a number" 1 "$CPLUS" -e 'range("x")'
expect_err "range: immutable" "cannot assign to range (immutable)" 1 "$CPLUS" -e 'let r = range(3)
r[0] = 9'
expect_eq "bytes: dictionary key" "11 2 3 true true bytes string 11" "$("$CPLUS" -e 'let d = {b"a": 1, "a": 2}
d[b"b"] = 3
let ks = keys(d)
d[b"a"] += 10
print(d[b"a"], d["a"], len(d), b"a" in d, "a" in d, type(ks[0]), type(ks[1]), d[b"a"])')"
expect_eq "bytes: API crypto" "bytes true bytes true bytes true bytes bytes bytes true true" "$("$CPLUS" -e 'import "crypto"
let h = crypto.hex_decode("4100ff")
let b = crypto.base64_decode(crypto.base64_encode(h))
let u = crypto.url_decode("%00%41")
let z = crypto.xor(h, b"k")
let h2 = crypto.hex_decode(crypto.hex_encode(h))
let b2 = crypto.base64url_decode(crypto.base64url_encode(h))
print(type(h), h == b"A\x00\xff", type(b), b == h, type(u), u == b"\x00A", type(z), type(crypto.random_bytes(2)), type(h2), h2 == h, b2 == h)')"
expect_eq "bytes: API binary dan uuid" "bytes true bytes true 16 bytes" "$("$CPLUS" -e 'import "binary"
import "uuid"
import "crypto"
let p = binary.pack(">H", 258)
let s = binary.unpack_one("2s", p)
let raw = uuid.to_bytes("550e8400-e29b-41d4-a716-446655440000")
print(type(p), p == crypto.hex_decode("0102"), type(s), s == p, len(raw), type(uuid.parse("550e8400-e29b-41d4-a716-446655440000").bytes))')"
expect_eq "bytes: json dan process" "1 2 \"hi\"
AB" "$("$CPLUS" -e 'import "json"
import "process"
import "crypto"
let d = json.parse(b"{\"a\":1}")
print(d.a, json.get(b"{\"a\":2}", "a"), json.stringify(b"hi"))
process.write(crypto.hex_decode("4142"))')"
bytes_tmp=$(mktemp -d)
expect_eq "bytes: fs dan pathlib" "bytes true bytes true true 3 string" "$("$CPLUS" -e "import \"fs\"
import \"pathlib\"
let data = bytes([0, 65, 255])
fs.write(\"$bytes_tmp/x\", data)
let back = fs.read(\"$bytes_tmp/x\")
let part = fs.read_range(\"$bytes_tmp/x\", 1, 1)
let p = pathlib.Path(\"$bytes_tmp/x\")
print(type(back), back == data, type(part), part == b\"A\", p.read_bytes() == data, len(p.read_text()), type(p.read_text()))")"
rm -rf "$bytes_tmp"
if [ "$has_zlib" = yes ]; then
    expect_eq "bytes: compression" "bytes bytes true" "$("$CPLUS" -e 'import "compression_native"
let z = compression_native.gzip_compress(b"abc")
let d = compression_native.gzip_decompress(z)
print(type(z), type(d), d == b"abc")')"
fi
echo "== pesan parse error"
expect_err "akhir file"           "found end of file"         1 "$CPLUS" -e 'if true {'
expect_err "simbol tak terduga"   "unexpected ')'"            1 "$CPLUS" -e 'print(1))'
expect_err "string tak tertutup"  "unclosed string literal"   1 "$CPLUS" -e 'print("abc)'
expect_err "karakter tak dikenal" "unexpected character '@'"  1 "$CPLUS" -e 'print(1) @'
expect_err "nama setelah titik"   "found ')'"                 1 "$CPLUS" -e 'let d = {}
print(d.)'
expect_err "parameter fungsi"     "found number 1"            1 "$CPLUS" -e 'fn f(1) { }'
expect_err "parameter wajib sesudah default" "required parameters must come before" 1 "$CPLUS" -e 'fn f(a = 1, b) { }'
expect_err "import bukan string"  "found number 42"           1 "$CPLUS" -e 'import 42'
expect_err "interpolasi: sisa"    "invalid expression"        1 "$CPLUS" -e 'print("${1 2}")'
expect_eq "interpolasi: kutip sama" "3" "$("$CPLUS" -e 'print("${len("abc")}")')"
expect_eq "interpolasi: kutip sama petik satu" "3" "$("$CPLUS" -e "print('\${len('abc')}')")"
expect_eq "interpolasi: kutip sama isi tanda baca" "3" "$("$CPLUS" -e 'print("${len("hi!")}")')"
expect_eq "interpolasi: string langsung di dalam" "katak" "$("$CPLUS" -e 'print("${"katak"}")')"
expect_eq "interpolasi: kutip sama metode" "cba" "$("$CPLUS" -e 'import "text"
print("${text.reverse("abc")}")')"
expect_eq "interpolasi: kutip sama berinterpolasi" "3" "$("$CPLUS" -e 'print("${len("a${1}b")}")')"
expect_eq "interpolasi: '}' di string dalam" "1" "$("$CPLUS" -e 'print("${len('\''}'\'')}")')"
expect_eq "interpolasi: '}' di string dalam kutip sama" "1" "$("$CPLUS" -e 'print("${len("}")}")')"
expect_err "interpolasi: dict di dalam ekspresi" "cannot contain '}'" 1 "$CPLUS" -e 'print("${ {'\''a'\'': 42}['\''a'\''] }")'
expect_err "interpolasi: belum tertutup diikuti kode" "unclosed" 1 "$CPLUS" -e 'print("${1")
print("ok }")'
expect_err "blok belum ditutup"   "opened at line 1"          1 "$CPLUS" -e 'if true {'
expect_err "tipe operator"        "got number and boolean"    1 "$CPLUS" -e 'print(1 + true)'
expect_err "tipe len()"           "got number"                1 "$CPLUS" -e 'print(len(5))'
expect_err "bukan fungsi"         "'x' is not a function"     1 "$CPLUS" -e 'let x = 1
x()'
expect_err "hex NUL literal ditolak"     "source string literal" 1 "$CPLUS" -e 'print("\x00")'
expect_err "unicode NUL literal ditolak" "source string literal" 1 "$CPLUS" -e 'print("\u0000")'
expect_err "surrogate tanpa pasangan" "must be followed by a low surrogate" 1 "$CPLUS" -e 'print("\uD800")'

echo "== modul json"
# JSON berisi banyak tanda kutip; dibaca lewat input() agar tes lebih mudah dibaca
jget() { printf '%s\n' "$1" | "$CPLUS" -e "import \"json\"
let d = input()
print(json.get(d, \"$2\"))"; }
DOC='{"message": "Hello, World!", "status": 200, "ok": true, "off": false, "no": null, "pi": 3.14, "big": 99999999999, "neg": -7, "user": {"name": "Budi", "tags": ["a", "b"]}, "items": [{"title": "satu"}, {"title": "dua"}], "esc": "a\nb \u00e9 \ud83d\ude00 \"q\"", "k.x": 1, "empty": ""}'
expect_eq "json: string"          "Hello, World!" "$(jget "$DOC" message)"
expect_eq "json: angka"           "200"           "$(jget "$DOC" status)"
expect_eq "json: angka negatif"   "-7"            "$(jget "$DOC" neg)"
expect_eq "json: boolean"         "true false"    "$(jget "$DOC" ok) $(jget "$DOC" off)"
expect_eq "json: null -> nil"     "nil"           "$(jget "$DOC" no)"
expect_eq "json: objek bersarang" "Budi"          "$(jget "$DOC" user.name)"
expect_eq "json: elemen array"    "satu dua"      "$(jget "$DOC" items.0.title) $(jget "$DOC" items.1.title)"
expect_eq "json: array di objek"  "b"             "$(jget "$DOC" user.tags.1)"
expect_eq "json: path tidak ada"  "nil nil nil nil" "$(jget "$DOC" x) $(jget "$DOC" user.x) $(jget "$DOC" items.2.title) $(jget "$DOC" items.a)"
expect_eq "json: lewat skalar"    "nil"           "$(jget "$DOC" message.x)"
expect_eq "json: indeks 01"       "nil"           "$(jget "$DOC" items.01)"
expect_eq "json: string kosong"   ""              "$(jget "$DOC" empty)"
expect_eq "json: desimal = teks"  "3.14"          "$(jget "$DOC" pi)"
expect_eq "json: desimal = float" "3.14"          "$(printf '%s\n' '{"pi":3.14}' | "$CPLUS" -e 'import "json"
print(json.get(input(), "pi") + 0)')"
expect_eq "json: angka besar"     "99999999999"   "$(jget "$DOC" big)"
expect_eq "json: escape + utf-8"  "a
b é 😀 \"q\""   "$(jget "$DOC" esc)"
expect_eq "json: objek = teks"    '{"name": "Budi", "tags": ["a", "b"]}' "$(jget "$DOC" user)"
expect_eq "json: array = teks"    '[{"title": "satu"}, {"title": "dua"}]' "$(jget "$DOC" items)"
expect_eq "json: path kosong"     "$DOC"          "$(jget "$DOC" "")"
expect_eq "json: get lagi"        "b"             "$(printf '%s\n' "$DOC" | "$CPLUS" -e 'import "json"
let u = json.get(input(), "user")
print(json.get(u, "tags.1"))')"
expect_eq "json: akar array"      "3"             "$(jget '[1, 2, 3]' 2)"
expect_eq "json: akar skalar"     "42"            "$(jget ' 42 ' "")"
expect_eq "json: kunci bertitik"  "nil"           "$(jget "$DOC" k.x)"
expect_eq "json: bukan JSON"      "nil nil nil nil nil nil" "$(jget '{bad' a) $(jget '' a) $(jget '{"a": 1} x' a) $(jget '{"a": 1,}' a) $(jget '{"a": "x' a) $(jget '[01]' 0)"
expect_eq "json: terlalu dalam"   "nil"           "$(python3 -c "print('['*300+']'*300)" | "$CPLUS" -e 'import "json"
print(json.get(input(), "0"))')"
expect_eq "json: literal dengan escape" "Budi 200" "$("$CPLUS" -e 'import "json"
let d = "{\"user\": {\"name\": \"Budi\"}, \"status\": 200}"
print(json.get(d, "user.name"), json.get(d, "status"))')"
expect_eq "json: path dengan interpolasi" "satu dua" "$("$CPLUS" -e 'import "json"
let d = "{\"items\": [{\"t\": \"satu\"}, {\"t\": \"dua\"}]}"
let a = ""
for i in range(2) {
  let r = json.get(d, "items.${i}.t")
  a = a + r + " "
}
print(substr(a, 0, len(a) - 1))')"
expect_eq "json.quote: dasar"      '"a \"b\" \\ c"' "$("$CPLUS" -e 'import "json"
print(json.quote("a \"b\" \\ c"))')"
expect_eq "json.quote: kontrol"    '"x\ny\tz\u0001"' "$("$CPLUS" -e 'import "json"
print(json.quote("x\ny\tz"))' | sed 's/z"$/z\\u0001"/')"
expect_eq "json.quote: kosong"     '""' "$("$CPLUS" -e 'import "json"
print(json.quote(""))')"
expect_eq "json.quote: utf-8"      '"é 😀"' "$("$CPLUS" -e 'import "json"
print(json.quote("é 😀"))')"
expect_eq "json.quote: bolak-balik" 'a "b"
c' "$("$CPLUS" -e 'import "json"
print(json.get(json.quote("a \"b\"\nc"), ""))')"
expect_eq "json.quote: jadi body valid" "dia: \"hi\"" "$("$CPLUS" -e 'import "json"
let q = json.quote("dia: \"hi\"")
let body = "{\"text\": ${q}}"
print(json.get(body, "text"))')"
expect_eq "json.parse: nested collections" "dictionary Budi array 3.14 nil" "$("$CPLUS" -e 'import "json"
let d = json.parse("{\"user\":{\"name\":\"Budi\"},\"items\":[1,3.14,null]}")
print(type(d), d.user.name, type(d.items), d.items[1], d.items[2])')"
expect_eq "json.parse: roundtrip" '{"a":[1,true,null]}' "$("$CPLUS" -e 'import "json"
let d = json.parse("{\"a\":[1,true,null]}")
print(json.stringify(d))')"
expect_eq "json.parse: root scalar" "true" "$("$CPLUS" -e 'import "json"
print(json.parse("true"))')"
expect_err "json.parse: invalid JSON" "invalid JSON" 1 "$CPLUS" -e 'import "json"
json.parse("{bad}")'
expect_err "json.quote: bukan string" "requires text to be a string" 1 "$CPLUS" -e 'import "json"
json.quote(1)'
expect_err "json.quote: argumen"      "requires 1 argument(s)"       1 "$CPLUS" -e 'import "json"
json.quote()'
expect_err "json: teks bukan string" "requires text to be a string" 1 "$CPLUS" -e 'import "json"
json.get(1, "a")'
expect_err "json: path bukan string" "requires path to be a string" 1 "$CPLUS" -e 'import "json"
json.get("x", 1)'
expect_err "json: jumlah argumen"    "requires 2 argument(s)"       1 "$CPLUS" -e 'import "json"
json.get("x")'
expect_err "json: fungsi tidak ada"  "has no function 'nope'"       1 "$CPLUS" -e 'import "json"
json.nope("x", "a")'
out=$(mktemp)
expect_eq "json.write()" "true" "$("$CPLUS" -e "import \"json\"
print(json.write(\"$out\", {\"items\": [1, 2.5], \"ok\": true}))")"
expect_eq "json.write() output" '{"items":[1,2.5],"ok":true}' "$(tr -d '\n' < "$out")"
expect_eq "json.read()" "2.5 true" "$("$CPLUS" -e "import \"json\"
let d = json.read(\"$out\")
print(d.items[1], d.ok)")"
rm -f "$out"
json_file=$(mktemp)
printf '{broken\n' > "$json_file"
expect_err "json.read: invalid JSON" "contains invalid JSON" 1 "$CPLUS" -e "import \"json\"
json.read(\"$json_file\")"
rm -f "$json_file"

echo "== modul crypto"
expect_eq "crypto: base64" "aGVsbG8= hello | hello" "$("$CPLUS" -e 'import "crypto"
print(crypto.base64_encode("hello"), crypto.base64_decode("aGVsbG8="), "|", crypto.base64_decode("aGVsbG8"))')"
expect_eq "crypto: base64 vectors" "Zg== Zm8= Zm9v Zm9vYg== Zm9vYmE= Zm9vYmFy" "$("$CPLUS" -e 'import "crypto"
print(crypto.base64_encode("f"), crypto.base64_encode("fo"), crypto.base64_encode("foo"), crypto.base64_encode("foob"), crypto.base64_encode("fooba"), crypto.base64_encode("foobar"))')"
expect_eq "crypto: base64 invalid" "nil nil nil nil" "$("$CPLUS" -e 'import "crypto"
print(crypto.base64_decode("a"), crypto.base64_decode("a==="), crypto.base64_decode("a$bc"), crypto.base64_decode("ab="))')"
expect_eq "crypto: base64 non-canonical bits" "nil nil" "$("$CPLUS" -e 'import "crypto"
print(crypto.base64_decode("Zh=="), crypto.base64_decode("Zm9="))')"
expect_eq "crypto: base64url" "aGVsbG8 hello true" "$("$CPLUS" -e 'import "crypto"
print(crypto.base64url_encode("hello"), crypto.base64url_decode("aGVsbG8"), crypto.base64url_decode("aGVsbG8=") == b"hello")')"
expect_eq "crypto: base64url binary" "+/8= -_8 true true" "$("$CPLUS" -e 'import "crypto"
let x = crypto.hex_decode("fbff")
print(crypto.base64_encode(x), crypto.base64url_encode(x), crypto.base64_decode("+/8=") == x, crypto.base64url_decode("-_8") == x)')"
expect_eq "crypto: hex" "6869 hi 00010200ff 5" "$("$CPLUS" -e 'import "crypto"
print(crypto.hex_encode("hi"), crypto.hex_decode("6869"), crypto.hex_encode(crypto.hex_decode("00010200FF")), len(crypto.hex_decode("00010200ff")))')"
expect_eq "crypto: hex invalid" "nil nil" "$("$CPLUS" -e 'import "crypto"
print(crypto.hex_decode("abc"), crypto.hex_decode("zz"))')"
expect_eq "crypto: xor" "414141 6968 ffbe 0 00" "$("$CPLUS" -e 'import "crypto"
print(crypto.hex_encode(crypto.xor(crypto.hex_decode("000000"), "A")), crypto.hex_encode(crypto.xor("hi", chr(1))), crypto.hex_encode(crypto.xor(crypto.hex_decode("0041"), crypto.hex_decode("ff"))), len(crypto.xor("", "k")), crypto.hex_encode(crypto.xor(crypto.hex_decode("00"), crypto.hex_decode("00"))))')"
expect_eq "crypto: xor key berulang" "000000" "$("$CPLUS" -e 'import "crypto"
print(crypto.hex_encode(crypto.xor(crypto.hex_decode("010203"), crypto.hex_decode("010203"))))')"
expect_err "crypto: xor key kosong" "non-empty key" 1 "$CPLUS" -e 'import "crypto"
crypto.xor("abc", "")'
expect_err "crypto: xor data bukan string" "data to be a string" 1 "$CPLUS" -e 'import "crypto"
crypto.xor(1, "k")'
expect_eq "crypto: url" "a%20b%2Bc%2F%C3%A9%3F a b+c/é? | a b" "$("$CPLUS" -e 'import "crypto"
print(crypto.url_encode("a b+c/é?"), crypto.url_decode("a%20b%2Bc%2F%C3%A9%3F"), "|", crypto.url_decode("a+b"))')"
expect_eq "crypto: url invalid" "nil nil" "$("$CPLUS" -e 'import "crypto"
print(crypto.url_decode("%2"), crypto.url_decode("%zz"))')"
expect_eq "crypto: url binary" "%00a true" "$("$CPLUS" -e 'import "crypto"
let x = crypto.hex_decode("0061")
print(crypto.url_encode(x), crypto.url_decode("%00a") == x)')"
expect_eq "crypto: random" "32 true 7 true true" "$("$CPLUS" -e 'import "crypto"
let r = crypto.random_bytes(32)
print(len(r), crypto.is_md5(crypto.random_hex(16)), crypto.random_int(7, 7), crypto.random_int(1, 10) >= 1, len(crypto.random_bytes(0)) == 0)')"
expect_eq "crypto: batas random maksimum" "1048576 2097152" "$("$CPLUS" -e 'import "crypto"
print(len(crypto.random_bytes(1048576)), len(crypto.random_hex(1048576)))')"
expect_eq "crypto: binary roundtrip" "true true true true" "$("$CPLUS" -e 'import "crypto"
let r = crypto.random_bytes(257)
let h = crypto.hex_decode(crypto.hex_encode(r))
let b = crypto.base64_decode(crypto.base64_encode(r))
let u = crypto.base64url_decode(crypto.base64url_encode(r))
print(r == h, r == b, r == u, len(h) == 257)')"
expect_eq "crypto: random_int rentang penuh" "true true true" "$("$CPLUS" -e 'import "crypto"
let value = crypto.random_int(9223372036854775800, 9223372036854775807)
let full = crypto.random_int(-9223372036854775808, 9223372036854775807)
print(value >= 9223372036854775800, value <= 9223372036854775807, type(full) == "number")')"
expect_eq "crypto: binary strings and JSON" "true true 3 3 {\"a\\u0000b\":\"ok\"} \"\\u0000A\"" "$("$CPLUS" -e 'import "crypto"
import "json"
let key = crypto.hex_decode("610062")
let d = {}
d[key] = "ok"
let value = crypto.hex_decode("0001ff")
print(d[key] == "ok", keys(d)[0] == key, len(keys(d)[0]), len(value), json.stringify(d), json.stringify(crypto.hex_decode("0041")))')"
expect_eq "crypto: timing safe" "true false false" "$("$CPLUS" -e 'import "crypto"
print(crypto.timing_safe_equal("abc", "abc"), crypto.timing_safe_equal("abc", "abd"), crypto.timing_safe_equal("abc", "ab"))')"
expect_eq "crypto: timing safe unequal long lengths" "false" "$("$CPLUS" -e 'import "crypto"
let zeros_hex = ""
let i = 0
while i < 256 { zeros_hex = zeros_hex + "00"; i = i + 1 }
print(crypto.timing_safe_equal("", crypto.hex_decode(zeros_hex)))')"
expect_eq "crypto: hash shape" "true true true true false" "$("$CPLUS" -e 'import "crypto"
print(crypto.is_md5("d41d8cd98f00b204e9800998ecf8427e"), crypto.is_md5("D41D8CD98F00B204E9800998ECF8427E"), crypto.is_sha1("da39a3ee5e6b4b0d3255bfef95601890afd80709"), crypto.is_sha256("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), crypto.is_sha256("abc"))')"
expect_err "crypto: random_bytes negatif" "0 <= n" 1 "$CPLUS" -e 'import "crypto"
crypto.random_bytes(-1)'
expect_err "crypto: random_bytes melebihi batas" "0 <= n <= 1048576" 1 "$CPLUS" -e 'import "crypto"
crypto.random_bytes(1048577)'
expect_err "crypto: random_hex melebihi batas" "0 <= n <= 1048576" 1 "$CPLUS" -e 'import "crypto"
crypto.random_hex(1048577)'
expect_err "crypto: random_hex negatif" "0 <= n" 1 "$CPLUS" -e 'import "crypto"
crypto.random_hex(-1)'
expect_err "crypto: random_repr negatif" "0 <= n" 1 "$CPLUS" -e 'import "crypto"
crypto.random_repr(-1)'
expect_err "crypto: random_repr melebihi batas" "0 <= n <= 1048576" 1 "$CPLUS" -e 'import "crypto"
crypto.random_repr(1048577)'
expect_err "crypto: repr tipe argumen" "to be a string" 1 "$CPLUS" -e 'import "crypto"
crypto.repr(1)'
expect_err "crypto: random_int urutan" "min <= max" 1 "$CPLUS" -e 'import "crypto"
crypto.random_int(5, 1)'
expect_err "crypto: tipe argumen" "to be a string" 1 "$CPLUS" -e 'import "crypto"
crypto.base64_encode(1)'
expect_err "crypto: hash tipe argumen" "requires s to be a string" 1 "$CPLUS" -e 'import "crypto"
crypto.sha256(1)'
expect_err "crypto: hash jumlah argumen" "requires 1 argument(s)" 1 "$CPLUS" -e 'import "crypto"
crypto.sha256()'
expect_err "crypto: HMAC tipe key" "requires key to be a string" 1 "$CPLUS" -e 'import "crypto"
crypto.hmac_sha256(1, "data")'
expect_err "crypto: HMAC jumlah argumen" "requires 2 argument(s)" 1 "$CPLUS" -e 'import "crypto"
crypto.hmac_sha256("key")'
expect_err "crypto: PBKDF2 iterations invalid" "requires iterations > 0" 1 "$CPLUS" -e 'import "crypto"
crypto.pbkdf2("password", "salt", 0, 32)'
expect_err "crypto: PBKDF2 len invalid" "1 <= len <= 1048576" 1 "$CPLUS" -e 'import "crypto"
crypto.pbkdf2("password", "salt", 1, 0)'
expect_err "crypto: PBKDF2 len terlalu besar" "1 <= len <= 1048576" 1 "$CPLUS" -e 'import "crypto"
crypto.pbkdf2("password", "salt", 1, 1048577)'
expect_err "crypto: fungsi tak ada" "has no function" 1 "$CPLUS" -e 'import "crypto"
crypto.not_a_function("x")'
if "$CPLUS" -e 'import "crypto"
crypto.sha256("")' >/dev/null 2>&1; then
    expect_eq "crypto: HMAC-SHA256 vector" \
        "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8" \
        "$("$CPLUS" -e 'import "crypto"
print(crypto.hmac_sha256("key", "The quick brown fox jumps over the lazy dog"))')"
    expect_eq "crypto: PBKDF2-HMAC-SHA256 vector" \
        "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b" \
        "$("$CPLUS" -e 'import "crypto"
print(crypto.pbkdf2("password", "salt", 1, 32))')"
    expect_eq "crypto: AES-256-GCM zero vector" \
        "530f8afbc74536b9a963b4f1c4cb738b" \
        "$("$CPLUS" -e 'import "crypto"
let z = "0000000000000000000000000000000000000000000000000000000000000000"
let n = "000000000000000000000000"
print(crypto.aes_gcm_encrypt(z, n, "")["tag"])')"
    expect_eq "crypto: AES-GCM roundtrip dan tamper" \
        "hello gcm world nil nil nil" \
        "$("$CPLUS" -e 'import "crypto"
let key = crypto.random_hex(32)
let nonce = crypto.random_hex(12)
let enc = crypto.aes_gcm_encrypt(key, nonce, "hello gcm world", "aad")
let bad_tag = crypto.aes_gcm_encrypt(key, nonce, "hello gcm world", "aad")["tag"]
print(crypto.aes_gcm_decrypt(key, nonce, enc["ciphertext"], enc["tag"], "aad"), crypto.aes_gcm_decrypt(key, nonce, enc["ciphertext"], enc["tag"], "salah"), crypto.aes_gcm_decrypt(key, nonce, "00", enc["tag"], "aad"), crypto.aes_gcm_decrypt(crypto.random_hex(32), nonce, enc["ciphertext"], enc["tag"], "aad"))')"
    expect_eq "crypto: Ed25519 RFC 8032 vector" \
        "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b true false" \
        "$("$CPLUS" -e 'import "crypto"
let seed = "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60"
let pub = crypto.ed25519_public_key(seed)
let sig = crypto.ed25519_sign(seed, "")
print(pub, sig, crypto.ed25519_verify(pub, "", sig), crypto.ed25519_verify(pub, "x", sig))')"
    expect_eq "crypto: Ed25519 keygen konsisten" \
        "true true" \
        "$("$CPLUS" -e 'import "crypto"
let kp = crypto.ed25519_keygen()
let sig = crypto.ed25519_sign(kp["private"], "pesan")
print(crypto.ed25519_public_key(kp["private"]) == kp["public"], crypto.ed25519_verify(kp["public"], "pesan", sig))')"
    kdf_example=$("$CPLUS" examples/crypto-kdf.cp 2>&1); kdf_status=$?
    case "$kdf_example" in
        "HMAC-SHA256: f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8"*)
            [ "$kdf_status" -eq 0 ] && ok "crypto: contoh HMAC/PBKDF2" ||
                bad "crypto: contoh HMAC/PBKDF2" "exit $kdf_status" ;;
        *) bad "crypto: contoh HMAC/PBKDF2" "unexpected output: [$kdf_example]" ;;
    esac
    expect_eq "crypto: hash vector kosong" \
        "d41d8cd98f00b204e9800998ecf8427e da39a3ee5e6b4b0d3255bfef95601890afd80709 e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855 cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e" \
        "$("$CPLUS" -e 'import "crypto"
print(crypto.md5(""), crypto.sha1(""), crypto.sha256(""), crypto.sha512(""))')"
    expect_eq "crypto: hash vector abc" \
        "900150983cd24fb0d6963f7d28e17f72 a9993e364706816aba3e25717850c26c9cd0d89d ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f" \
        "$("$CPLUS" -e 'import "crypto"
print(crypto.md5("abc"), crypto.sha1("abc"), crypto.sha256("abc"), crypto.sha512("abc"))')"
    expect_eq "crypto: hash binary NUL" \
        "99ed6fe1d87b79cd93357966c4b7f9ec f19d12be0658c56caba4c15d36e102823e9f3fc6 646648206aa238e631068bd27d0741e4611d01b642de6c92a8feb3b6ffad123a 92220edb0f31e188601dac771e8dd17828f25fd85c35bc649b9b939008d23c72b9f280c5ff0204dab2e0f9376ccce3df9b61a5e65d872a01cf90b4e87bba79c3" \
        "$("$CPLUS" -e 'import "crypto"
let binary = crypto.hex_decode("0061ff")
print(crypto.md5(binary), crypto.sha1(binary), crypto.sha256(binary), crypto.sha512(binary))')"
    expect_eq "crypto: vektor standar sejuta byte" \
        "1000000 7707d6ae4e027c70eea2a935c2296f21 34aa973cd4c4daa4f61eeb2bdbad27316534016f cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0 e718483d0ce769644e2e42c7bc15b4638e1f98b13b2044285632a803afa973ebde0ff244877ea60a4cb0432ce577c31beb009c5c2c49aa2e4eadb217ad8cc09b" \
        "$("$CPLUS" -e 'import "crypto"
let a = "a"
let i = 0
while i < 10 { a = a + a; i = i + 1 }
let text = substr(a, 0, 1000)
i = 0
while i < 10 { text = text + text; i = i + 1 }
text = substr(text, 0, 1000000)
print(len(text), crypto.md5(text), crypto.sha1(text), crypto.sha256(text), crypto.sha512(text))')"
    expect_eq "crypto: contoh hashing OpenSSL" \
        "md5: 900150983cd24fb0d6963f7d28e17f72
sha1: a9993e364706816aba3e25717850c26c9cd0d89d
sha256: ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
sha512: ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f" \
        "$("$CPLUS" examples/crypto-hash.cp)"
    expect_eq "crypto: password hash PBKDF2" "true false true true" "$("$CPLUS" -e 'import "crypto"
let a = crypto.password_hash("rahasia", {"iterations": 1000, "len": 32})
let b = crypto.password_hash("rahasia", {"iterations": 1000, "len": 32})
print(crypto.password_verify("rahasia", a), crypto.password_verify("salah", a), a != b, substr(a, 0, 14) == "$pbkdf2-sha256")')"
    expect_eq "crypto: password hash menolak hash rusak" "false false false false" "$("$CPLUS" -e 'import "crypto"
let a = crypto.password_hash("rahasia", {"iterations": 1000})
print(crypto.password_verify("rahasia", ""), crypto.password_verify("rahasia", "bukan-hash"), crypto.password_verify("rahasia", a + "x"), crypto.password_verify("rahasia", "$pbkdf2-sha256$i=0$AAAAAAAAAAA$AAAAAAAAAAA"))')"
    expect_eq "crypto: password verify vektor PBKDF2 eksternal" "true false" "$("$CPLUS" -e 'import "crypto"
let h = "$pbkdf2-sha256$i=1000$MTIzNDU2Nzg$6W6zZWJXJvZBAldl3eTY4ZT64o1Q97yLy2Zl2tnmG0Q"
print(crypto.password_verify("rahasia", h), crypto.password_verify("salah", h))')"
    if "$CPLUS" -e 'import "crypto"
crypto.password_hash("x", {"algorithm": "scrypt", "n": 2, "len": 16})' >/dev/null 2>&1; then
        expect_eq "crypto: password hash scrypt" "true false true" "$("$CPLUS" -e 'import "crypto"
let a = crypto.password_hash("rahasia", {"algorithm": "scrypt", "n": 1024, "r": 8, "p": 1, "len": 16})
print(crypto.password_verify("rahasia", a), crypto.password_verify("salah", a), substr(a, 0, 7) == "$scrypt")')"
        expect_eq "crypto: password verify vektor scrypt eksternal" "true false" "$("$CPLUS" -e 'import "crypto"
let h = "$scrypt$ln=10,r=8,p=1$MTIzNDU2Nzg$5Xnd1pLpLab92XkuGktV9Q"
print(crypto.password_verify("rahasia", h), crypto.password_verify("salah", h))')"
    else
        echo "  skip  crypto: password hash scrypt (tidak tersedia)"
    fi
    if "$CPLUS" -e 'import "crypto"
crypto.password_hash("x", {"algorithm": "argon2id", "memory": 8, "iterations": 1})' >/dev/null 2>&1; then
        expect_eq "crypto: password hash argon2id" "true false true" "$("$CPLUS" -e 'import "crypto"
let a = crypto.password_hash("rahasia", {"algorithm": "argon2id", "memory": 8192, "iterations": 1, "parallelism": 2, "len": 16})
print(crypto.password_verify("rahasia", a), crypto.password_verify("salah", a), substr(a, 0, 9) == "$argon2id")')"
        expect_eq "crypto: password verify vektor argon2id eksternal" "true false" "$("$CPLUS" -e 'import "crypto"
let h = "$argon2id$v=19$m=8192,t=2,p=1$MTIzNDU2Nzg$lKGtdsJAeJzijbfAGY/R8A"
print(crypto.password_verify("rahasia", h), crypto.password_verify("salah", h))')"
    else
        echo "  skip  crypto: password hash argon2id (tidak tersedia)"
    fi
    expect_err "crypto: password_hash jumlah argumen" "requires 1 or 2 argument(s)" 1 "$CPLUS" -e 'import "crypto"
crypto.password_hash()'
    expect_err "crypto: password_hash opsi bukan dictionary" "option argument must be a dictionary" 1 "$CPLUS" -e 'import "crypto"
crypto.password_hash("x", 1)'
    expect_err "crypto: password_hash algoritma tidak dikenal" "option 'algorithm' must be" 1 "$CPLUS" -e 'import "crypto"
crypto.password_hash("x", {"algorithm": "bcrypt"})'
    expect_err "crypto: password_hash len invalid" "1 <= len <= 1024" 1 "$CPLUS" -e 'import "crypto"
crypto.password_hash("x", {"len": 0})'
    expect_err "crypto: password_hash salt_len invalid" "8 <= salt_len <= 64" 1 "$CPLUS" -e 'import "crypto"
crypto.password_hash("x", {"salt_len": 4})'
    expect_err "crypto: password_hash iterasi invalid" "1 <= iterations <= 10000000" 1 "$CPLUS" -e 'import "crypto"
crypto.password_hash("x", {"iterations": 0})'
    expect_err "crypto: password_hash scrypt n bukan pangkat dua" "must be a power of two" 1 "$CPLUS" -e 'import "crypto"
crypto.password_hash("x", {"algorithm": "scrypt", "n": 1000})'
    expect_err "crypto: password_hash argon2 memory invalid" "8 <= memory <= 1048576" 1 "$CPLUS" -e 'import "crypto"
crypto.password_hash("x", {"algorithm": "argon2id", "memory": 4})'
    expect_err "crypto: password_verify jumlah argumen" "requires 2 argument(s)" 1 "$CPLUS" -e 'import "crypto"
crypto.password_verify("x")'
else
    expect_err "crypto: hash fallback tanpa OpenSSL" "without OpenSSL support" 1 "$CPLUS" -e 'import "crypto"
crypto.sha256("")'
    expect_err "crypto: HMAC fallback tanpa OpenSSL" "without OpenSSL support" 1 "$CPLUS" -e 'import "crypto"
crypto.hmac_sha256("key", "data")'
    expect_err "crypto: PBKDF2 fallback tanpa OpenSSL" "without OpenSSL support" 1 "$CPLUS" -e 'import "crypto"
crypto.pbkdf2("password", "salt", 1, 32)'
    expect_err "crypto: password_hash fallback tanpa OpenSSL" "without OpenSSL support" 1 "$CPLUS" -e 'import "crypto"
crypto.password_hash("password")'
    expect_err "crypto: password_verify fallback tanpa OpenSSL" "without OpenSSL support" 1 "$CPLUS" -e 'import "crypto"
crypto.password_verify("password", "hash")'
fi

echo "== modul secret"
expect_err "secret: prompt bukan string" "requires prompt to be a string" 1 "$CPLUS" -e 'import "secret"
secret.read(1)'
expect_err "secret: terlalu banyak argumen" "requires 0 to 1 argument(s)" 1 "$CPLUS" -e 'import "secret"
secret.read("Password: ", "extra")'
expect_err "secret: fungsi tak ada" "has no function 'getpass'" 1 "$CPLUS" -e 'import "secret"
secret.getpass()'
expect_err "secret: mask prompt bukan string" "requires prompt to be a string" 1 "$CPLUS" -e 'import "secret"
secret.mask(1)'
expect_err "secret: mask terlalu banyak argumen" "requires 0 to 2 argument(s)" 1 "$CPLUS" -e 'import "secret"
secret.mask("Password: ", "*", "extra")'
expect_err "secret: mask bukan string" "requires mask to be a string" 1 "$CPLUS" -e 'import "secret"
secret.mask("Password: ", 1)'
expect_err "secret: mask lebih dari satu karakter" "single printable ASCII" 1 "$CPLUS" -e 'import "secret"
secret.mask("Password: ", "**")'
expect_err "secret: mask bukan printable" "single printable ASCII" 1 "$CPLUS" -e 'import "secret"
secret.mask("Password: ", "\n")'
if command -v python3 >/dev/null 2>&1; then
    if python3 tests/secret_pty.py "$CPLUS"; then
        ok "secret: input tersembunyi/mask dan pemulihan terminal"
    else
        bad "secret: input tersembunyi/mask dan pemulihan terminal" "PTY test failed"
    fi
else
    echo "  skip  secret PTY (python3 tidak ada)"
fi

echo "== modul inquirer (external)"
inquirer_src=${CPLUS_INQUIRER:-}
if [ -z "$inquirer_src" ]; then
    for candidate in ../cplus-registry/packages/inquirer/inquirer.cp \
                     "$HOME/Project/cplus-registry/packages/inquirer/inquirer.cp"; do
        if [ -f "$candidate" ]; then inquirer_src=$candidate; break; fi
    done
fi
if [ ! -f "$inquirer_src" ]; then
    echo "  skip  inquirer (registry source tidak ditemukan; set CPLUS_INQUIRER)"
else
    inquirer_home=$(mktemp -d)
    mkdir -p "$inquirer_home/.local/share/cplus/modules"
    cp "$inquirer_src" "$inquirer_home/.local/share/cplus/modules/inquirer.cp"
    expect_err "inquirer: prompt bukan string" "prompt must be a string" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.text(1)'
    expect_err "inquirer: opsi bukan dictionary" "options must be a dictionary" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.confirm("Lanjut?", 1)'
    expect_err "inquirer: choices kosong" "must not be empty" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.select("Pilih:", {"choices": []})'
    expect_err "inquirer: choices bukan string" "must contain only strings" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.checkbox("Pilih:", {"choices": ["a", 1]})'
    expect_err "inquirer: default select tidak ada" "not in 'choices'" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.select("Pilih:", {"choices": ["a"], "default": "b"})'
    expect_err "inquirer: default checkbox bukan array" "option 'default' must be an array" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.checkbox("Pilih:", {"choices": ["a"], "default": "a"})'
    expect_err "inquirer: default confirm bukan boolean" "option 'default' must be a boolean" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.confirm("Lanjut?", {"default": "ya"})'
    expect_err "inquirer: validate bukan function" "option 'validate' must be a function" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.text("Nama?", {"validate": true})'
    expect_err "inquirer: mask bukan string" "option 'mask' must be a string" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.secret("PIN?", {"mask": 1})'
    expect_err "inquirer: color bukan boolean" "option 'color' must be a boolean" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.select("Pilih:", {"choices": ["a"], "color": "ya"})'
    expect_err "inquirer: style bukan dictionary" "option 'style' must be a dictionary" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.select("Pilih:", {"choices": ["a"], "style": "red"})'
    expect_err "inquirer: style key tak dikenal" "unknown key 'pointerr'" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.select("Pilih:", {"choices": ["a"], "style": {"pointerr": "red"}})'
    expect_err "inquirer: style nilai bukan string" "style 'pointer' must be a string" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.select("Pilih:", {"choices": ["a"], "style": {"pointer": 1}})'
    expect_err "inquirer: warna style tidak valid" "invalid color 'ungu'" 1 \
        env HOME="$inquirer_home" "$CPLUS" -e 'import "inquirer"
inquirer.select("Pilih:", {"choices": ["a"], "style": {"pointer": "ungu"}})'
    expect_eq "inquirer_native: is_tty non-tty" "false" \
        "$("$CPLUS" -e 'import "inquirer_native"
print(inquirer_native.is_tty())')"
    expect_err "inquirer_native: fungsi tak ada" "has no function 'nope'" 1 \
        "$CPLUS" -e 'import "inquirer_native"
inquirer_native.nope()'
    expect_err "inquirer_native: argumen read_key" "requires 0 argument(s)" 1 \
        "$CPLUS" -e 'import "inquirer_native"
inquirer_native.read_key(1)'
    expect_err "inquirer_native: argumen is_tty" "requires 0 argument(s)" 1 \
        "$CPLUS" -e 'import "inquirer_native"
inquirer_native.is_tty(1)'
    if command -v python3 >/dev/null 2>&1; then
        if HOME="$inquirer_home" python3 tests/inquirer_pty.py "$CPLUS"; then
            ok "inquirer: prompt interaktif dan pemulihan terminal"
        else
            bad "inquirer: prompt interaktif dan pemulihan terminal" "PTY test failed"
        fi
    else
        echo "  skip  inquirer PTY (python3 tidak ada)"
    fi
    rm -rf "$inquirer_home"
fi

echo "== modul fs"
fsdir=$(mktemp -d)
expect_eq "fs write/read/append" "halo dunia true true" "$("$CPLUS" -e "import \"fs\"
fs.write(\"$fsdir/note.txt\", \"halo\")
fs.append(\"$fsdir/note.txt\", \" dunia\")
print(fs.read(\"$fsdir/note.txt\"), fs.exists(\"$fsdir/note.txt\"), fs.is_file(\"$fsdir/note.txt\"))")"
expect_eq "fs mkdir/list/is_dir" "true 1" "$("$CPLUS" -e "import \"fs\"
fs.mkdir(\"$fsdir/sub\")
fs.write(\"$fsdir/sub/item\", \"x\")
print(fs.is_dir(\"$fsdir/sub\"), len(fs.list(\"$fsdir/sub\")))")"
expect_eq "fs rename/remove" "true false" "$("$CPLUS" -e "import \"fs\"
fs.rename(\"$fsdir/note.txt\", \"$fsdir/moved.txt\")
let moved = fs.exists(\"$fsdir/moved.txt\")
fs.remove(\"$fsdir/moved.txt\")
print(moved, fs.exists(\"$fsdir/moved.txt\"))")"
expect_err "fs.read: file hilang" "fs.read('tests/fixtures/missing.txt') failed" 1 "$CPLUS" -e 'import "fs"
fs.read("tests/fixtures/missing.txt")'
expect_eq "fs size/mtime/read_range" "10 true cdefg ij" "$("$CPLUS" -e "import \"fs\"
fs.write(\"$fsdir/range.txt\", \"abcdefghij\")
print(fs.size(\"$fsdir/range.txt\"), fs.mtime(\"$fsdir/range.txt\") > 0, fs.read_range(\"$fsdir/range.txt\", 2, 5), fs.read_range(\"$fsdir/range.txt\", 8, 100))")"
expect_eq "fs truncate" "abc 3" "$("$CPLUS" -e "import \"fs\"
fs.write(\"$fsdir/trunc.txt\", \"abcdef\")
fs.truncate(\"$fsdir/trunc.txt\", 3)
print(fs.read(\"$fsdir/trunc.txt\"), fs.size(\"$fsdir/trunc.txt\"))")"
expect_eq "fs truncate memperpanjang" "6 616263000000" "$("$CPLUS" -e "import \"fs\"
import \"crypto\"
fs.write(\"$fsdir/extend.txt\", \"abc\")
fs.truncate(\"$fsdir/extend.txt\", 6)
print(fs.size(\"$fsdir/extend.txt\"), crypto.hex_encode(fs.read(\"$fsdir/extend.txt\")))")"
expect_err "fs truncate negatif" "non-negative" 1 "$CPLUS" -e "import \"fs\"
fs.truncate(\"$fsdir/trunc.txt\", -1)"
expect_eq "fs chmod" "493" "$("$CPLUS" -e "import \"fs\"
fs.write(\"$fsdir/mode.txt\", \"x\")
fs.chmod(\"$fsdir/mode.txt\", 493)
print(fs.stat(\"$fsdir/mode.txt\").mode % 4096)")"
expect_err "fs chmod di luar rentang" "between 0 and 07777" 1 "$CPLUS" -e "import \"fs\"
fs.chmod(\"$fsdir/mode.txt\", 5000)"
expect_eq "fs write_atomic" "baru 493" "$("$CPLUS" -e "import \"fs\"
fs.write(\"$fsdir/atomic.txt\", \"lama\")
fs.chmod(\"$fsdir/atomic.txt\", 493)
fs.write_atomic(\"$fsdir/atomic.txt\", \"baru\")
print(fs.read(\"$fsdir/atomic.txt\"), fs.stat(\"$fsdir/atomic.txt\").mode % 4096)")"
expect_eq "fs write_atomic biner" "5 true" "$("$CPLUS" -e "import \"crypto\"
import \"fs\"
let data = crypto.hex_decode(\"00010200ff\")
fs.write_atomic(\"$fsdir/atomic.bin\", data)
let back = fs.read(\"$fsdir/atomic.bin\")
print(len(back), back == data)")"
expect_eq "fs write_atomic file baru" "x" "$("$CPLUS" -e "import \"fs\"
fs.write_atomic(\"$fsdir/atomic-new.txt\", \"x\")
print(fs.read(\"$fsdir/atomic-new.txt\"))")"
expect_err "fs.read_range: offset negatif" "non-negative" 1 "$CPLUS" -e "import \"fs\"
fs.read_range(\"$fsdir/range.txt\", -1, 2)"
expect_err "fs: path NUL ditolak" "path must not contain NUL" 1 "$CPLUS" -e 'import "crypto"
import "fs"
fs.exists(crypto.hex_decode("610062"))'
expect_eq "fs biner (NUL)" "5 true" "$("$CPLUS" -e "import \"crypto\"
import \"fs\"
let data = crypto.hex_decode(\"00010200ff\")
fs.write(\"$fsdir/bin.dat\", data)
let back = fs.read(\"$fsdir/bin.dat\")
print(len(back), back == data)")"
expect_eq "fs realpath" "$(cd "$fsdir" && pwd -P)" "$("$CPLUS" -e "import \"fs\"
print(fs.realpath(\"$fsdir\"))")"
expect_eq "fs realpath path hilang" "nil" "$("$CPLUS" -e "import \"fs\"
print(fs.realpath(\"$fsdir/tidak-ada\"))")"
expect_eq "fs bukan symlink" "false false" "$("$CPLUS" -e "import \"fs\"
fs.write(\"$fsdir/target.txt\", \"hello\")
fs.rename(\"$fsdir/target.txt\", \"$fsdir/target2.txt\")
print(fs.is_symlink(\"$fsdir/target2.txt\"), fs.is_symlink(\"$fsdir\"))")"
if ln -s "$fsdir/target2.txt" "$fsdir/link.txt" 2>/dev/null; then
    expect_eq "fs is_symlink dan stat mengikuti target" "true true 5" "$("$CPLUS" -e "import \"fs\"
let s = fs.stat(\"$fsdir/link.txt\")
print(fs.is_symlink(\"$fsdir/link.txt\"), s.is_symlink, s.size)")"
    expect_eq "fs stat file biasa" "true false false 5 true true" "$("$CPLUS" -e "import \"fs\"
let s = fs.stat(\"$fsdir/target2.txt\")
print(s.is_file, s.is_dir, s.is_symlink, s.size, s.mtime > 0, s.mode > 0)")"
else
    echo "  skip  fs symlink (ln -s tidak tersedia)"
fi
if ln -s "$fsdir/tidak-ada" "$fsdir/broken.txt" 2>/dev/null; then
    expect_eq "fs symlink rusak" "true false" "$("$CPLUS" -e "import \"fs\"
print(fs.is_symlink(\"$fsdir/broken.txt\"), fs.exists(\"$fsdir/broken.txt\"))")"
fi
expect_err "fs.stat: file hilang" "fs.stat('$fsdir/tidak-ada') failed" 1 "$CPLUS" -e "import \"fs\"
fs.stat(\"$fsdir/tidak-ada\")"
rm -rf "$fsdir"

echo "== modul pathlib"
expect_eq "pathlib komponen" "b.txt b .txt 3 /a" "$("$CPLUS" -e 'import "pathlib"
let p = pathlib.Path("/a/b.txt")
print(p.name, p.stem, p.suffix, len(p.parts), p.parent.str())')"
expect_eq "pathlib suffix jamak" ".tar .gz true ." "$("$CPLUS" -e 'import "pathlib"
let p = pathlib.Path("arsip.tar.gz")
print(p.suffixes[0], p.suffixes[1], pathlib.Path(".env").suffix == "", pathlib.Path("foo.").suffix)')"
expect_eq "pathlib manipulasi" "/a/b/d.md /a/b/c.log /a/b/e.txt
/a/b/c.txt/../f b/c.txt true" "$("$CPLUS" -e 'import "pathlib"
let p = pathlib.Path("/a/b/c.txt")
print(p.with_name("d.md").str(), p.with_suffix(".log").str(), p.with_stem("e").str())
print(p.joinpath("..", "f").str(), p.relative_to("/a").str(), p.is_relative_to("/a/b"))')"
ptmp=$(mktemp -d)
expect_eq "pathlib mkdir/tulis/baca" "true true
true 4 halo 4" "$("$CPLUS" -e "import \"pathlib\"
let base = pathlib.Path(\"$ptmp/proyek\")
print(base.mkdir(true), base.exists())
let p = base.joinpath(\"sub\", \"a.txt\")
print(p.parent.mkdir(), p.write_text(\"halo\"), p.read_text(), p.stat().size)")"
expect_eq "pathlib iterdir dan rglob" "1 sub
1 a.txt" "$("$CPLUS" -e "import \"pathlib\"
let base = pathlib.Path(\"$ptmp/proyek\")
let items = base.iterdir()
print(len(items), items[0].name)
let found = base.rglob(\"*.txt\")
print(len(found), found[0].name)")"
if ln -s "$ptmp/proyek" "$ptmp/link" 2>/dev/null; then
    expect_eq "pathlib resolve symlink" "true true" "$("$CPLUS" -e "import \"pathlib\"
let link = pathlib.Path(\"$ptmp/link\")
print(link.is_symlink(), link.joinpath(\"sub\", \"a.txt\").resolve().str() == \"$ptmp/proyek/sub/a.txt\")")"
fi
expect_eq "pathlib touch/unlink" "true true true false true" "$("$CPLUS" -e "import \"pathlib\"
let p = pathlib.Path(\"$ptmp/touch.txt\")
print(p.touch(), p.exists(), p.unlink(), p.exists(), p.unlink(true))")"
expect_eq "pathlib rmdir" "true false" "$("$CPLUS" -e "import \"pathlib\"
let p = pathlib.Path(\"$ptmp/kosong\")
p.mkdir()
print(p.rmdir(), p.exists())")"
expect_eq "pathlib absolute/uri" "$(pwd -P)/x true file:///" "$("$CPLUS" -e 'import "pathlib"
print(pathlib.Path("x").absolute().str(), pathlib.Path("~").expanduser().is_absolute(), pathlib.Path("/").as_uri())')"
expect_err "pathlib suffix tidak valid" "invalid suffix" 1 "$CPLUS" -e 'import "pathlib"
pathlib.Path("a").with_suffix("gz")'
expect_err "pathlib nama tidak valid" "invalid name" 1 "$CPLUS" -e 'import "pathlib"
pathlib.Path("a").with_name("b/c")'
expect_err "pathlib bukan subpath" "is not relative to" 1 "$CPLUS" -e 'import "pathlib"
pathlib.Path("/a/b").relative_to("/c")'
expect_err "pathlib uri path relatif" "relative path has no URI" 1 "$CPLUS" -e 'import "pathlib"
pathlib.Path("a").as_uri()'
expect_err "pathlib unlink hilang" "file does not exist" 1 "$CPLUS" -e "import \"pathlib\"
pathlib.Path(\"$ptmp/tidak-ada\").unlink()"
expect_err "pathlib rmdir file" "not a directory" 1 "$CPLUS" -e "import \"pathlib\"
pathlib.Path(\"$ptmp/berkas.txt\").write_text(\"x\")
pathlib.Path(\"$ptmp/berkas.txt\").rmdir()"
rm -rf "$ptmp"

echo "== modul itertools"
expect_eq "itertools chain/compress" "[1, 2, 3] [1, 3]" "$("$CPLUS" -e 'import "itertools"
print(itertools.chain([1, 2], [3]), itertools.compress([1, 2, 3, 4], [1, 0, 1, 0]))')"
expect_eq "itertools take/drop/filter" "[3, 1] [1, 2] [3]" "$("$CPLUS" -e 'import "itertools"
print(itertools.dropwhile(fn(x) { return x < 3 }, [1, 2, 3, 1]), itertools.takewhile(fn(x) { return x < 3 }, [1, 2, 3, 1]), itertools.filterfalse(fn(x) { return x < 3 }, [1, 2, 3, 1]))')"
expect_eq "itertools islice/pairwise/batched" "[1, 3] [[1, 2], [2, 3]] [[1, 2], [3, 4], [5]]" "$("$CPLUS" -e 'import "itertools"
print(itertools.islice([0, 1, 2, 3, 4, 5], 1, 5, 2), itertools.pairwise([1, 2, 3]), itertools.batched([1, 2, 3, 4, 5], 2))')"
expect_eq "itertools enumerate/starmap/accumulate" "[[10, a], [11, b]] [6, 20]
[1, 3, 6, 10] [2, 2, 4, 12]" "$("$CPLUS" -e 'import "itertools"
print(itertools.enumerate(["a", "b"], 10), itertools.starmap(fn(a, b) { return a * b }, [[2, 3], [4, 5]]))
print(itertools.accumulate([1, 2, 3, 4]), itertools.accumulate([1, 2, 3], fn(a, b) { return a * b }, 2))')"
expect_eq "itertools groupby" "3 a 2 b" "$("$CPLUS" -e 'import "itertools"
let g = itertools.groupby(["a", "a", "b", "a"])
print(len(g), g[0].key, len(g[0].items), g[1].key)')"
expect_eq "itertools zip" "[[1, a], [2, b]] [[1, a], [2, -]]" "$("$CPLUS" -e 'import "itertools"
print(itertools.zip([1, 2, 3], ["a", "b"]), itertools.zip_longest([1, 2], ["a"], nil, nil, "-"))')"
expect_eq "itertools kombinatorika" "[[1, a], [1, b], [2, a], [2, b]] [[1, 2], [1, 3], [2, 1], [2, 3], [3, 1], [3, 2]]
[[1, 2], [1, 3], [1, 4], [2, 3], [2, 4], [3, 4]] [[1, 1], [1, 2], [2, 2]]" "$("$CPLUS" -e 'import "itertools"
print(itertools.product([[1, 2], ["a", "b"]]), itertools.permutations([1, 2, 3], 2))
print(itertools.combinations([1, 2, 3, 4], 2), itertools.combinations_with_replacement([1, 2], 2))')"
expect_eq "itertools count" "10 15 [20, 25] 30" "$("$CPLUS" -e 'import "itertools"
let c = itertools.count(10, 5)
print(c.next(), c.next(), c.take(2), c.next())')"
expect_eq "itertools cycle" "[a, b, a, b, a] false" "$("$CPLUS" -e 'import "itertools"
let c = itertools.cycle(["a", "b"])
print(c.take(5), c.done())')"
expect_eq "itertools repeat" "[7, 7, 7] [x, x] false" "$("$CPLUS" -e 'import "itertools"
let r = itertools.repeat(7)
print(r.take(3), itertools.repeat("x", 2), r.done())')"
expect_eq "itertools cycle kosong" "nil true" "$("$CPLUS" -e 'import "itertools"
let c = itertools.cycle([])
print(c.next(), c.done())')"
expect_err "itertools chain bukan array" "requires an array" 1 "$CPLUS" -e 'import "itertools"
itertools.chain(1)'
expect_err "itertools take negatif" "non-negative integer" 1 "$CPLUS" -e 'import "itertools"
itertools.count(0).take(-1)'
expect_err "itertools islice step nol" "positive integer" 1 "$CPLUS" -e 'import "itertools"
itertools.islice([1], 0, 1, 0)'
expect_err "itertools product bukan array" "requires an array" 1 "$CPLUS" -e 'import "itertools"
itertools.product(1)'
expect_err "itertools starmap arity" "at most 4 values" 1 "$CPLUS" -e 'import "itertools"
itertools.starmap(fn(a, b) { return a }, [[1, 2, 3, 4, 5]])'
expect_err "itertools groupby bukan fungsi" "requires a function" 1 "$CPLUS" -e 'import "itertools"
itertools.groupby([1], 1)'
expect_err "itertools kombinasi negatif" "non-negative integer" 1 "$CPLUS" -e 'import "itertools"
itertools.combinations([1], -1)'
expect_err "itertools repeat negatif" "non-negative integer" 1 "$CPLUS" -e 'import "itertools"
itertools.repeat("x", -1)'

echo "== modul sqlite_native (driver untuk paket external sqlite)"
if "$CPLUS" -e 'import "sqlite_native"
sqlite_native.version()' >/dev/null 2>&1; then
    expect_eq "sqlite query + parameter binding" "Ayu 3.5 1" "$("$CPLUS" -e 'import "sqlite_native"
let db = sqlite_native.open(":memory:")
sqlite_native.exec(db, "CREATE TABLE users (name TEXT, score REAL, active INTEGER)")
sqlite_native.exec(db, "INSERT INTO users VALUES (?, ?, ?)", ["Ayu", 3.5, true])
let rows = sqlite_native.query(db, "SELECT name, score, active FROM users WHERE name = ?", ["Ayu"])
print(rows[0].name, rows[0].score, rows[0].active)
sqlite_native.close(db)')"
    expect_eq "sqlite transaction rollback" "0" "$("$CPLUS" -e 'import "sqlite_native"
let db = sqlite_native.open(":memory:")
sqlite_native.exec(db, "CREATE TABLE t (n INTEGER)")
sqlite_native.begin(db)
sqlite_native.exec(db, "INSERT INTO t VALUES (?)", [7])
sqlite_native.rollback(db)
print(len(sqlite_native.query(db, "SELECT * FROM t")))
sqlite_native.close(db)')"
    expect_eq "sqlite parameter remains data" "1 '; DROP TABLE users; --" "$("$CPLUS" -e 'import "sqlite_native"
let db = sqlite_native.open(":memory:")
sqlite_native.exec(db, "CREATE TABLE users (name TEXT)")
let input = "'\''; DROP TABLE users; --"
sqlite_native.exec(db, "INSERT INTO users VALUES (?)", [input])
let rows = sqlite_native.query(db, "SELECT name FROM users")
print(len(sqlite_native.query(db, "SELECT * FROM users")), rows[0].name)
sqlite_native.close(db)')"

    expect_eq "sqlite blob dan teks NUL" "bytes 3 true 3 string true" "$("$CPLUS" -e 'import "sqlite_native"
let db = sqlite_native.open(":memory:")
sqlite_native.exec(db, "CREATE TABLE b (data BLOB, textval TEXT)")
let text = "a" + chr(0) + "b"
sqlite_native.exec(db, "INSERT INTO b VALUES (?, ?)", [b"\x00A\xff", text])
let rows = sqlite_native.query(db, "SELECT data, textval FROM b")
let data = rows[0].data
print(type(data), len(data), data == b"\x00A\xff", len(rows[0].textval), type(rows[0].textval), rows[0].textval == text)
sqlite_native.close(db)')"
    sqlite_src=${CPLUS_SQLITE:-}
    if [ -z "$sqlite_src" ]; then
        for candidate in ../cplus-registry/packages/sqlite/sqlite.cp \
                         "$HOME/Project/cplus-registry/packages/sqlite/sqlite.cp"; do
            if [ -f "$candidate" ]; then sqlite_src=$candidate; break; fi
        done
    fi
    if [ -f "$sqlite_src" ]; then
        sqlite_home=$(mktemp -d)
        mkdir -p "$sqlite_home/.local/share/cplus/modules"
        cp "$sqlite_src" "$sqlite_home/.local/share/cplus/modules/sqlite.cp"
        expect_eq "sqlite external wrapper" "Budi" "$(HOME="$sqlite_home" "$CPLUS" -e 'import "sqlite"
let db = sqlite.open(":memory:")
db.exec("CREATE TABLE people (name TEXT)")
db.exec("INSERT INTO people VALUES (?)", ["Budi"])
let rows = db.query("SELECT name FROM people")
db.close()
print(rows[0].name)')"
        rm -rf "$sqlite_home"
    else
        echo "  skip  sqlite external wrapper (registry source tidak ditemukan)"
    fi
else
    echo "  skip  SQLite runtime library not installed"
fi

echo "== modul env"
expect_eq "env.load()" "C+ Test 8080 true nilai" "$("$CPLUS" -e 'import "env"
let e = env.load("tests/fixtures/sample.env")
print(e.APP_NAME, e.PORT, e.DEBUG, e.INLINE)')"
expect_eq "env.try_load() file hilang" "nil 0" "$("$CPLUS" -e 'import "env"
let missing = env.try_load("tests/fixtures/missing.env")
let config = missing or {}
print(type(missing), len(config))')"
expect_err "env.load() file hilang" "cannot open" 1 "$CPLUS" -e 'import "env"
env.load("tests/fixtures/missing.env")'
expect_err "env.load(): fungsi tidak ada" "has no function 'missing'" 1 "$CPLUS" -e 'import "env"
env.missing()'

echo "== modul shell"
expect_eq "shell.run() stdout" "halo 0 true" "$("$CPLUS" -e 'import "shell"
let r = shell.run("printf halo")
print(r.out, r.status, r.ok)')"
expect_eq "shell.run() stderr" "oops" "$("$CPLUS" -e 'import "shell"
let r = shell.run("printf oops >&2")
print(r.err)')"
expect_eq "shell.run() exit code bukan error" "7 false" "$("$CPLUS" -e 'import "shell"
let r = shell.run("exit 7")
print(r.status, r.ok)')"
expect_eq "shell.run() pipe" "HALO" "$("$CPLUS" -e 'import "shell"
let r = shell.run("printf halo | tr a-z A-Z")
print(r.out)')"
expect_eq "shell.run() perintah hilang" "127 true" "$("$CPLUS" -e 'import "shell"
let r = shell.run("perintah_tidak_ada_xyz")
print(r.status, len(r.err) > 0)')"
expect_eq "shell.run() timeout membunuh perintah" "caught" "$("$CPLUS" -e 'import "shell"
try {
  shell.run("sleep 5", 100)
  print("no error")
} catch e {
  print("caught")
}')"
expect_eq "shell.run() timeout 0 tanpa batas" "selesai 0" "$("$CPLUS" -e 'import "shell"
let r = shell.run("printf selesai", 0)
print(r.out, r.status)')"
expect_err "shell.run: timeout bukan number" "requires timeout to be a number" 1 "$CPLUS" -e 'import "shell"
shell.run("true", "100")'
expect_err "shell.run: terlalu banyak argumen" "requires 1 or 2 argument(s)" 1 "$CPLUS" -e 'import "shell"
shell.run("true", 1, 2)'
expect_eq "shell.exec() output langsung + exit code" "direct7" "$("$CPLUS" -e 'import "shell"
let code = shell.exec("printf direct; exit 7")
print(code)')"
expect_eq "shell.exec() stderr langsung" "oops3" "$("$CPLUS" -e 'import "shell"
let code = shell.exec("printf oops >&2; exit 3")
print(code)' 2>&1)"
expect_eq "shell.which() ketemu" "/" "$("$CPLUS" -e 'import "shell"
print(substr(shell.which("sh"), 0, 1))')"
expect_eq "shell.which() tidak ada" "nil" "$("$CPLUS" -e 'import "shell"
print(shell.which("perintah_tidak_ada_xyz"))')"
expect_err "shell.run: cmd bukan string" "requires cmd to be a string" 1 "$CPLUS" -e 'import "shell"
shell.run(1)'
expect_err "shell.exec: cmd bukan string" "requires cmd to be a string" 1 "$CPLUS" -e 'import "shell"
shell.exec(1)'
expect_err "shell.which: name bukan string" "requires name to be a string" 1 "$CPLUS" -e 'import "shell"
shell.which(1)'
expect_err "shell.run: jumlah argumen" "requires 1 or 2 argument(s)" 1 "$CPLUS" -e 'import "shell"
shell.run()'
expect_err "shell.exec: jumlah argumen" "requires 1 argument(s)" 1 "$CPLUS" -e 'import "shell"
shell.exec()'
expect_err "shell: fungsi tidak ada" "has no function 'nope'" 1 "$CPLUS" -e 'import "shell"
shell.nope("x")'

echo "== modul time / datetime (TZ=UTC)"
TZ=UTC; export TZ
expect_eq "time.now()"       "true" "$("$CPLUS" -e 'import "time"
print(time.now() > 1700000000)')"
expect_eq "time.clock+sleep" "true" "$("$CPLUS" -e 'import "time"
let a = time.clock()
time.sleep_ms(120)
print(time.clock() - a >= 100)')"
expect_eq "time.sleep float" "true" "$("$CPLUS" -e 'import "time"
let a = time.clock()
time.sleep(0.05)
print(time.clock() - a >= 40)')"
expect_eq "time.sleep_ms float" "true" "$("$CPLUS" -e 'import "time"
let a = time.clock()
time.sleep_ms(30.5)
print(time.clock() - a >= 25)')"
expect_eq "threading.sleep float" "nil" "$("$CPLUS" -e 'import "threading"
print(threading.sleep(1.5))')"
expect_err "time.sleep float negatif" "non-negative" 1 "$CPLUS" -e 'import "time"
time.sleep(-0.5)'
expect_err "threading.sleep float negatif" "non-negative" 1 "$CPLUS" -e 'import "threading"
threading.sleep(-1.5)'
expect_eq "format epoch 0"   "1970-01-01 00:00:00" "$("$CPLUS" -e 'import "datetime"
print(datetime.format(0, "%Y-%m-%d %H:%M:%S"))')"
expect_eq "make"             "1796567405" "$("$CPLUS" -e 'import "datetime"
print(datetime.make(2026, 12, 6, 14, 30, 5))')"
expect_eq "make 3 argumen"   "1796515200" "$("$CPLUS" -e 'import "datetime"
print(datetime.make(2026, 12, 6))')"
expect_eq "parse"            "true" "$("$CPLUS" -e 'import "datetime"
print(datetime.parse("2026-12-06 14:30:05") == 1796567405)')"
expect_eq "parse tanggal"    "1796515200" "$("$CPLUS" -e 'import "datetime"
print(datetime.parse("2026-12-06"))')"
expect_eq "parse tidak valid" "nil nil nil" "$("$CPLUS" -e 'import "datetime"
print(datetime.parse("2026-02-30"), datetime.parse("halo"), datetime.make(2026, 13, 1))')"
expect_eq "bagian tanggal"   "2026 12 6 14 30 5" "$("$CPLUS" -e 'import "datetime"
let t = 1796567405
print(datetime.year(t), datetime.month(t), datetime.day(t), datetime.hour(t), datetime.minute(t), datetime.second(t))')"
expect_eq "weekday/yearday"  "7 340" "$("$CPLUS" -e 'import "datetime"
print(datetime.weekday(1796567405), datetime.yearday(1796567405))')"
expect_eq "date/time(ts)"    "2026-12-06 14:30:05" "$("$CPLUS" -e 'import "datetime"
print(datetime.date(1796567405), datetime.time(1796567405))')"
expect_eq "format_utc"       "Thu, 01 Jan 1970 00:00:00 GMT" "$("$CPLUS" -e 'import "datetime"
print(datetime.format_utc(0, "%a, %d %b %Y %H:%M:%S GMT"))')"
expect_eq "now() 19 karakter" "19" "$("$CPLUS" -e 'import "datetime"
print(len(datetime.now()))')"
expect_err "sleep negatif"   "non-negative"        1 "$CPLUS" -e 'import "time"
time.sleep(-1)'
expect_err "time: tak ada"   "has no function 'nope'" 1 "$CPLUS" -e 'import "time"
time.nope()'
expect_err "datetime: tipe"  "to be a number"      1 "$CPLUS" -e 'import "datetime"
datetime.year("x")'
unset TZ

echo "== push, keys, chr, json.stringify"
expect_eq "push" "3 1 2 3" "$("$CPLUS" -e 'let a = [1]
push(a, 2)
push(a, 3)
print(len(a), a[0], a[1], a[2])')"
expect_eq "keys" "2 x y" "$("$CPLUS" -e 'let d = {"x": 1, "y": 2}
let k = keys(d)
print(len(k), k[0], k[1])')"
expect_eq "chr" "A 1" "$("$CPLUS" -e 'print(chr(65), len(chr(233)))')"
expect_eq "chr byte nol" "1 0 00" "$("$CPLUS" -e 'import "crypto"
let z = chr(0)
print(len(z), ord(z), crypto.hex_encode(z))')"
expect_eq "json.stringify" '{"a":1,"b":[true,null,"x\n"]}' "$("$CPLUS" -e 'import "json"
print(json.stringify({"a": 1, "b": [true, nil, "x\n"]}))')"
expect_err "push bukan array"   "requires an array"     1 "$CPLUS" -e 'push(1, 2)'
expect_err "keys bukan dictionary" "requires a dictionary" 1 "$CPLUS" -e 'keys([])'
expect_err "chr di luar byte"   "between 0 and 255"     1 "$CPLUS" -e 'chr(300)'

echo "== modul net"
expect_eq "net: listen port 0" "true" "$("$CPLUS" -e 'import "net"
let s = net.listen(0)
print(net.port(s) > 0)
net.close(s)')"
tmp_net=$(mktemp -d)
cat > "$tmp_net/server.cp" <<'CP'
import "net"
import "json"
let s = net.listen(0)
json.write(arg(0), net.port(s))
let c = net.accept(s)
let data = net.read(c, 4096)
net.write(c, "echo:" + data)
net.close(c)
net.close(s)
CP
"$CPLUS" "$tmp_net/server.cp" "$tmp_net/port" &
net_srv=$!
i=0
while [ ! -s "$tmp_net/port" ] && [ "$i" -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
net_port=$(cat "$tmp_net/port" 2>/dev/null)
if [ -n "$net_port" ]; then
    expect_eq "net: binary echo" "6563686f3a000102" "$("$CPLUS" -e "import \"net\"
import \"crypto\"
let c = net.connect(\"127.0.0.1\", $net_port)
net.write(c, crypto.hex_decode(\"000102\"))
print(crypto.hex_encode(net.read(c, 64)))
net.close(c)")"
else
    bad "net: echo" "server tidak menulis port"
fi
wait "$net_srv" 2>/dev/null
rm -rf "$tmp_net"
expect_eq "net: select" "1 true 1 hi 0 0 0" "$("$CPLUS" -e 'import "net"
let s = net.listen(0)
let port = net.port(s)
let c = net.connect("127.0.0.1", port)
net.write(c, "hi")
let r = net.select([s], [], 1000)
let a = net.accept(s)
let r2 = net.select([a], [], 1000)
let t = net.select([], [], 50)
print(len(r["read"]), r["read"][0] == s, len(r2["read"]), net.read(a, 10), len(t["read"]), len(t["write"]), len(t["error"]))
net.close(c)
net.close(a)
net.close(s)')"
expect_eq "net: nonblocking accept/read + poll" "false
true
0 timeout
true would_block
1
true would_block
1 true none
hi" "$("$CPLUS" -e 'import "net"
let s = net.listen(0)
let port = net.port(s)
print(net.is_nonblock(s))
print(net.set_nonblock(s))
let p0 = net.poll([s], [], 10)
print(len(p0["read"]), net.last_error())
let a0 = net.accept(s)
print(a0 == nil, net.last_error())
let c = net.connect("127.0.0.1", port)
let p1 = net.poll([s], [], 2000)
print(len(p1["read"]))
let a = net.accept(s)
net.set_nonblock(c)
let d0 = net.read(c, 16)
print(d0 == nil, net.last_error())
net.set_nonblock(c, 0)
net.write(a, "hi")
let p2 = net.poll([c], [], 2000)
print(len(p2["read"]), p2["read"][0] == c, net.last_error())
print(net.read(c, 16))
net.close(c)
net.close(a)
net.close(s)')"
expect_eq "net: select tidak menahan run token" "done" "$("$CPLUS" -e 'import "net"
import "threading"
let out = {"v": "belum"}
async fn kerja() {
  threading.sleep(10)
  out["v"] = "done"
}
let t = kerja()
net.select([], [], 60)
print(out["v"])')"
expect_eq "net primitif fd: TCP" "true
true
127.0.0.1
true
true
true
none
true
true
true
halo
balas
true
true closed" "$("$CPLUS" -e 'import "net"
let srv = net.socket(2, 1)
print(srv >= 0)
print(net.bind(srv, "127.0.0.1", 0))
let name = net.getsockname(srv)
print(name[0])
print(name[1] > 0)
let port = name[1]
print(net.listen_fd(srv))
let cli = net.socket(2, 1)
print(net.connect_fd(cli, "127.0.0.1", port, 2000))
print(net.last_error())
print(net.getpeername(cli)[1] == port)
let acc = net.accept_addr(srv)
print(acc[1][0] == "127.0.0.1")
print(net.getsockname(acc[0])[1] == port)
net.write(cli, "halo")
print(net.read(acc[0], 64))
net.write(acc[0], "balas")
print(net.read(cli, 64))
print(net.shutdown(cli, 1))
let eof = net.read(acc[0], 64)
print(eof == nil, net.last_error())
net.close(cli)
net.close(acc[0])
net.close(srv)')"
expect_eq "net primitif fd: UDP" "true
true
true would_block
8
dari-udp 127.0.0.1 true" "$("$CPLUS" -e 'import "net"
let rx = net.socket(2, 2)
print(net.bind(rx, "127.0.0.1", 0))
let rport = net.getsockname(rx)[1]
print(rport > 0)
net.set_nonblock(rx)
let none = net.recvfrom(rx, 64)
print(none == nil, net.last_error())
net.set_nonblock(rx, 0)
let tx = net.socket(2, 2)
print(net.sendto(tx, "dari-udp", "127.0.0.1", rport))
let got = net.recvfrom(rx, 64)
print(got[0], got[1][0], got[1][1] > 0)
net.close(tx)
net.close(rx)')"
expect_eq "net primitif fd: refused + resolve" "true connection_refused
true resolve_error" "$("$CPLUS" -e 'import "net"
let probe = net.socket(2, 1)
net.bind(probe, "127.0.0.1", 0)
let cport = net.getsockname(probe)[1]
net.close(probe)
let c1 = net.socket(2, 1)
let r1 = net.connect_fd(c1, "127.0.0.1", cport, 3000)
print(r1 == nil, net.last_error())
net.close(c1)
let c2 = net.socket(2, 1)
let r2 = net.connect_fd(c2, "tidak-ada-host-xyz.invalid", 80, 2000)
print(r2 == nil, net.last_error())
net.close(c2)')"
expect_eq "net primitif fd: connect timeout" "true true" "$(timeout 15 "$CPLUS" -e 'import "net"
let c = net.socket(2, 1)
let r = net.connect_fd(c, "10.255.255.1", 65000, 300)
let e = net.last_error()
print(r == nil, e == "timeout" or e == "error" or e == "connection_refused")
net.close(c)')"
expect_eq "net primitif fd: getpeername UDP belum connect" "true error" "$("$CPLUS" -e 'import "net"
let u = net.socket(2, 2)
print(net.getpeername(u) == nil, net.last_error())
net.close(u)')"
expect_err "net.socket family salah" "only supports AF_INET" 1 "$CPLUS" -e 'import "net"
net.socket(99, 1)'
expect_err "net.socket tipe salah" "type must be SOCK_STREAM" 1 "$CPLUS" -e 'import "net"
net.socket(2, 99)'
expect_err "net.socket protocol salah" "protocol must be between 0 and 255" 1 "$CPLUS" -e 'import "net"
net.socket(2, 3, 999)'
expect_eq "net: raw socket" "true" "$("$CPLUS" -e 'import "net"
let fd = net.socket(2, 3, 1)
if fd == nil {
  print(net.last_error() == "error")
} else {
  print(fd >= 0)
  net.close(fd)
}')"
# TLS membutuhkan build dengan libssl dan CLI openssl untuk membuat sertifikat uji.
tls_ready=$("$CPLUS" -e 'import "net"
print(net.tls_available())' 2>/dev/null)
if [ "$tls_ready" = "true" ]; then
    expect_err "net.tls_wrap opsi bukan dictionary" "options must be a dictionary" 1 "$CPLUS" -e 'import "net"
net.tls_wrap(0, 1)'
    expect_err "net.tls_wrap opsi tidak dikenal" "unknown option 'foo'" 1 "$CPLUS" -e 'import "net"
net.tls_wrap(0, {"foo": 1})'
    expect_err "net.connect_tls client-only" "client-only" 1 "$CPLUS" -e 'import "net"
net.connect_tls("127.0.0.1", 1, {"server": true})'
else
    echo "  skip  net TLS opsi (build tanpa libssl)"
fi
if [ "$tls_ready" != "true" ]; then
    echo "  skip  net TLS (build tanpa libssl)"
elif ! command -v openssl >/dev/null 2>&1; then
    echo "  skip  net TLS (openssl CLI tidak ditemukan)"
else
    tmp_tls=$(mktemp -d)
    if openssl req -x509 -newkey rsa:2048 -sha256 -nodes \
            -keyout "$tmp_tls/key.pem" -out "$tmp_tls/cert.pem" -days 2 \
            -subj "/CN=localhost" \
            -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" >/dev/null 2>&1; then
        cat > "$tmp_tls/server.cp" <<'CP'
import "net"
import "json"

let s = net.listen(0)
json.write(arg(0), net.port(s))
let i = 0
while i < 2 {
  let pair = net.tls_accept(s, {"cert_file": arg(1), "key_file": arg(2), "alpn": ["echo/1"]})
  if pair != nil {
    let c = pair[0]
    let data = net.read(c, 4096)
    if data != nil {
      net.write(c, "tls:" + data)
    }
    net.close(c)
  }
  i = i + 1
}
json.write(arg(3), {"ok": true})
net.close(s)
CP
        "$CPLUS" "$tmp_tls/server.cp" "$tmp_tls/port" "$tmp_tls/cert.pem" \
            "$tmp_tls/key.pem" "$tmp_tls/result.json" >"$tmp_tls/server.log" 2>&1 &
        tls_srv=$!
        i=0
        while [ ! -s "$tmp_tls/port" ] && [ "$i" -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
        tls_port=$(cat "$tmp_tls/port" 2>/dev/null)
        if [ -n "$tls_port" ]; then
            expect_eq "net: TLS client (tls_wrap) + ALPN + peer cert" "true none
true true echo/1 localhost
tls:halo
true 95 true localhost 127.0.0.1 true" "$("$CPLUS" -e "import \"net\"
let raw = net.connect(\"127.0.0.1\", $tls_port)
let fd = net.tls_wrap(raw, {\"server_name\": \"localhost\", \"verify\": true, \"ca_file\": \"$tmp_tls/cert.pem\", \"alpn\": [\"echo/1\"]})
print(fd == raw, net.last_error())
let info = net.tls_info(fd)
print(info[\"protocol\"] == \"TLSv1.3\" or info[\"protocol\"] == \"TLSv1.2\", info[\"verified\"], info[\"alpn\"], info[\"server_name\"])
net.write(fd, \"halo\")
print(net.read(fd, 64))
let cert = net.tls_peer_cert(fd)
print(cert[\"subject\"] == \"/CN=localhost\", len(cert[\"fingerprint_sha256\"]), cert[\"not_after_unix\"] > cert[\"not_before_unix\"], cert[\"dns_names\"][0], cert[\"ip_addresses\"][0], cert[\"verified\"])
net.close(fd)")"
            expect_eq "net: TLS verifikasi hostname gagal" "true tls_verify
true" "$("$CPLUS" -e "import \"net\"
let bad = net.connect_tls(\"127.0.0.1\", $tls_port, {\"server_name\": \"wrong.example\", \"verify\": true, \"ca_file\": \"$tmp_tls/cert.pem\"})
print(bad == nil, net.last_error())
print(net.tls_last_error() != \"\")")"
            wait "$tls_srv" 2>/dev/null
            expect_eq "net: TLS server selesai" '{"ok":true}' "$(cat "$tmp_tls/result.json" 2>/dev/null)"
        else
            bad "net: TLS client" "server tidak menulis port"
        fi

        cat > "$tmp_tls/silent.cp" <<'CP'
import "net"
import "json"
import "threading"
let s = net.listen(0)
json.write(arg(0), net.port(s))
let c = net.accept(s)
threading.sleep(1500)
net.close(c)
net.close(s)
CP
        "$CPLUS" "$tmp_tls/silent.cp" "$tmp_tls/sport" >/dev/null 2>&1 &
        silent_srv=$!
        i=0
        while [ ! -s "$tmp_tls/sport" ] && [ "$i" -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
        sport=$(cat "$tmp_tls/sport" 2>/dev/null)
        if [ -n "$sport" ]; then
            expect_eq "net: TLS handshake timeout" "true timeout" "$("$CPLUS" -e "import \"net\"
let fd = net.connect_tls(\"127.0.0.1\", $sport, {\"verify\": false, \"timeout\": 200})
print(fd == nil, net.last_error())")"
        else
            bad "net: TLS handshake timeout" "server tidak menulis port"
        fi
        wait "$silent_srv" 2>/dev/null
    else
        echo "  skip  net TLS (gagal membuat sertifikat uji)"
    fi
    rm -rf "$tmp_tls"
fi

echo "== modul harbor (external)"
harbor_src=${CPLUS_HARBOR:-}
if [ -z "$harbor_src" ]; then
    for candidate in ../cplus-registry/packages/harbor/harbor.cp \
                     "$HOME/Project/cplus-registry/packages/harbor/harbor.cp"; do
        if [ -f "$candidate" ]; then harbor_src=$candidate; break; fi
    done
fi
if "$CPLUS" -e 'import "http"
http.get("http://127.0.0.1:1/")' 2>&1 | grep -q "without libcurl"; then
    echo "  skip  harbor (tanpa libcurl)"
elif [ ! -f "$harbor_src" ]; then
    echo "  skip  harbor (registry tidak ditemukan; set CPLUS_HARBOR)"
else
    tmp_h=$(mktemp -d)
    mkdir -p "$tmp_h/modules"
    cp "$harbor_src" "$tmp_h/modules/harbor.cp"
    cat > "$tmp_h/app.cp" <<'CP'
import "harbor"
import "net"
import "json"
import "threading"

let gate = {"started": false, "open": false}
let app = harbor.new()
app.get("/", fn(req) { return "home" })
app.get("/hello/:name", fn(req) { return "hello " + req.params.name })
app.get("/query", fn(req) { return harbor.json(req.query) })
app.get("/custom", fn(req) { return {"status": 201, "headers": {"X-Test": "yes", "Content-Type": "text/custom"}, "body": "ok" } })
app.get("/html-inline", fn(req) { return harbor.html("<h1>inline</h1>") })
app.get("/html-file", fn(req) { return harbor.html_file(arg(1)) })
app.get("/asset", fn(req) { return harbor.file(arg(2)) })
app.static("/assets/", arg(3))
app.static("/cached/", arg(3), 60)
app.get("/boom", fn(req) { return 1 / 0 })
app.get("/teapot", fn(req) { return harbor.status(418, "teapot") })
app.get("/go", fn(req) { return harbor.redirect("/hello/dunia") })
app.post("/echo", fn(req) { return req.body })
app.get("/async", async fn(req) { return "async ok" })
app.get("/slow", async fn(req) {
    threading.sleep(120)
    return "slow done"
})
app.get("/wait", async fn(req) {
    gate["started"] = true
    while not gate["open"] { threading.sleep(5) }
    return "opened"
})
app.get("/open", fn(req) {
    if not gate["started"] { return "too early" }
    gate["open"] = true
    return "opened-by-peer"
})
app.fallback(fn(req) { return harbor.status(404, "custom " + req.path) })

let server = app.bind(0)
    json.write(arg(0), net.port(server))
    app.serve(server)
CP
    printf '<h1>from file</h1>\n' > "$tmp_h/page.html"
    printf 'body { color: red; }\n' > "$tmp_h/site.css"
    mkdir -p "$tmp_h/public/css"
    printf '<h1>static index</h1>\n' > "$tmp_h/public/index.html"
    printf 'body { color: blue; }' > "$tmp_h/public/css/site.css"
    printf '\000\001\002\000\377' > "$tmp_h/public/binary.dat"
    printf 'secret outside' > "$tmp_h/secret.txt"
    ln -s ../secret.txt "$tmp_h/public/escape.txt"
    "$CPLUS" "$tmp_h/app.cp" "$tmp_h/port" "$tmp_h/page.html" "$tmp_h/site.css" "$tmp_h/public" &
    h_srv=$!
    i=0
    while [ ! -s "$tmp_h/port" ] && [ "$i" -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
    h_port=$(cat "$tmp_h/port" 2>/dev/null)
    if [ -z "$h_port" ]; then
        bad "harbor: start" "server tidak menulis port"
    else
        H="http://127.0.0.1:$h_port"
        expect_eq "harbor: GET" "home" "$("$CPLUS" -e "import \"http\"
print(http.get(\"$H/\").text)")"
        expect_eq "harbor: param" "hello budi" "$("$CPLUS" -e "import \"http\"
print(http.get(\"$H/hello/budi\").text)")"
        expect_eq "harbor: url decode" "hello budi santoso" "$("$CPLUS" -e "import \"http\"
print(http.get(\"$H/hello/budi%20santoso\").text)")"
        expect_eq "harbor: query" '{"a":"halo dunia","b":"é"}' "$("$CPLUS" -e "import \"http\"
print(http.get(\"$H/query?a=halo+dunia&b=%C3%A9\").text)")"
        expect_eq "harbor: inline HTML" "200 <h1>inline</h1> text/html; charset=utf-8" "$("$CPLUS" -e "import \"http\"
let r = http.get(\"$H/html-inline\")
print(r.status_code, r.text, r.headers[\"content-type\"])")"
        expect_eq "harbor: HTML file" "200 <h1>from file</h1>
 text/html; charset=utf-8" "$("$CPLUS" -e "import \"http\"
let r = http.get(\"$H/html-file\")
print(r.status_code, r.text, r.headers[\"content-type\"])")"
        expect_eq "harbor: external asset" "200 text/css; charset=utf-8" "$("$CPLUS" -e "import \"http\"
let r = http.get(\"$H/asset\")
print(r.status_code, r.headers[\"content-type\"])")"
        expect_eq "harbor: static index" "200 <h1>static index</h1>
 text/html; charset=utf-8" "$("$CPLUS" -e "import \"http\"
let r = http.get(\"$H/assets/\")
print(r.status_code, r.text, r.headers[\"content-type\"])")"
        expect_eq "harbor: static index at mount" "200 <h1>static index</h1>
 text/html; charset=utf-8" "$("$CPLUS" -e "import \"http\"
let r = http.get(\"$H/assets\")
print(r.status_code, r.text, r.headers[\"content-type\"])")"
        expect_eq "harbor: static nested file" "200 body { color: blue; } text/css; charset=utf-8" "$("$CPLUS" -e "import \"http\"
let r = http.get(\"$H/assets/css/site.css\")
print(r.status_code, r.text, r.headers[\"content-type\"])")"
        expect_eq "harbor: binary static file" "200 00010200ff" "$("$CPLUS" -e "import \"crypto\"
import \"http\"
let r = http.get(\"$H/assets/binary.dat\")
print(r.status_code, crypto.hex_encode(r.text))")"
        expect_eq "harbor: static missing file" "404 Not Found" "$("$CPLUS" -e "import \"http\"
let r = http.get(\"$H/assets/missing.txt\")
print(r.status_code, r.text)")"
        expect_eq "harbor: static traversal/symlink blocked" "false false" "$("$CPLUS" -e "import \"net\"
fn leaks(path) {
  let c = net.connect(\"127.0.0.1\", $h_port)
  net.write(c, \"GET \" + path + \" HTTP/1.1\\r\\nHost: localhost\\r\\nConnection: close\\r\\n\\r\\n\")
  let response = \"\"
  while true {
    let chunk = net.read(c, 4096)
    if chunk == nil { break }
    response = response + chunk
  }
  net.close(c)
  let found = false
  let i = 0
  while i + len(\"secret outside\") <= len(response) {
    if substr(response, i, len(\"secret outside\")) == \"secret outside\" { found = true }
    i = i + 1
  }
  return found
}
print(leaks(\"/assets/%2e%2e/secret.txt\"), leaks(\"/assets/escape.txt\"))")"
        expect_eq "harbor: keep-alive" "true true" "$("$CPLUS" -e "import \"net\"
import \"text\"
fn read_until(c, marker) {
  let out = \"\"
  while not text.contains(out, marker) {
    let chunk = net.read(c, 4096)
    if chunk == nil { return out }
    out = out + chunk
  }
  return out
}
let c = net.connect(\"127.0.0.1\", $h_port)
net.timeout(c, 2000)
net.write(c, \"GET / HTTP/1.1\\r\\nHost: localhost\\r\\n\\r\\n\")
let a = read_until(c, \"home\")
net.write(c, \"GET /hello/dunia HTTP/1.1\\r\\nHost: localhost\\r\\n\\r\\n\")
let b = read_until(c, \"hello dunia\")
net.close(c)
print(text.contains(a, \"Connection: keep-alive\"), text.contains(b, \"hello dunia\"))")"
        expect_eq "harbor: POST" "x=1" "$("$CPLUS" -e "import \"http\"
print(http.post(\"$H/echo\", \"x=1\").text)")"
        expect_eq "harbor: 404" "custom /nope" "$("$CPLUS" -e "import \"http\"
print(http.get(\"$H/nope\").text)")"
        expect_eq "harbor: 500" "500" "$("$CPLUS" -e "import \"http\"
print(http.get(\"$H/boom\").status_code)")"
        expect_eq "harbor: status" "418 teapot" "$("$CPLUS" -e "import \"http\"
let r = http.get(\"$H/teapot\")
print(r.status_code, r.text)")"
        expect_eq "harbor: redirect" "hello dunia" "$("$CPLUS" -e "import \"http\"
print(http.get(\"$H/go\").text)")"
        expect_eq "harbor: custom header" "201 ok yes text/custom" "$("$CPLUS" -e "import \"http\"
let r = http.get(\"$H/custom\")
print(r.status_code, r.text, r.headers[\"x-test\"], r.headers[\"content-type\"])")"
        expect_eq "harbor: cache headers" "200 public, max-age=3600 bytes true true" "$("$CPLUS" -e "import \"http\"
let r = http.get(\"$H/assets/css/site.css\")
print(r.status_code, r.headers[\"cache-control\"], r.headers[\"accept-ranges\"], len(r.headers[\"etag\"]) > 0, len(r.headers[\"last-modified\"]) > 0)")"
        expect_eq "harbor: cache max-age custom" "public, max-age=60" "$("$CPLUS" -e "import \"http\"
print(http.get(\"$H/cached/css/site.css\").headers[\"cache-control\"])")"
        expect_eq "harbor: 304 not modified" "304 0" "$("$CPLUS" -e "import \"http\"
let r = http.get(\"$H/assets/css/site.css\")
let r2 = http.request(\"GET\", \"$H/assets/css/site.css\", {\"headers\": {\"If-None-Match\": r.headers[\"etag\"]}})
print(r2.status_code, len(r2.text))")"
        expect_eq "harbor: range 206" "206 { colo bytes 5-10/21" "$("$CPLUS" -e "import \"http\"
let r = http.get(\"$H/assets/css/site.css\", {\"headers\": {\"Range\": \"bytes=5-10\"}})
print(r.status_code, r.text, r.headers[\"content-range\"])")"
        expect_eq "harbor: range 416" "416 bytes */21" "$("$CPLUS" -e "import \"http\"
let r = http.get(\"$H/assets/css/site.css\", {\"headers\": {\"Range\": \"bytes=99-100\"}})
print(r.status_code, r.headers[\"content-range\"])")"
        expect_eq "harbor: multi-connection" "true" "$("$CPLUS" -e "import \"net\"
import \"text\"
fn read_all(c) {
  let out = \"\"
  while true {
    let chunk = net.read(c, 4096)
    if chunk == nil { return out }
    out = out + chunk
  }
  return out
}
let a = net.connect(\"127.0.0.1\", $h_port)
net.write(a, \"GET / HTTP/1.1\\r\\nHost: localhost\\r\\n\")   # header belum lengkap
let b = net.connect(\"127.0.0.1\", $h_port)
net.timeout(b, 1500)
net.write(b, \"GET /hello/dua HTTP/1.1\\r\\nHost: localhost\\r\\nConnection: close\\r\\n\\r\\n\")
let got = read_all(b)
net.close(a)
net.close(b)
print(text.contains(got, \"hello dua\"))")"
        expect_eq "harbor: async handler" "async ok" "$("$CPLUS" -e "import \"http\"
print(http.get(\"$H/async\").text)")"
        expect_eq "harbor: slow async handler" "slow done" "$("$CPLUS" -e "import \"http\"
print(http.get(\"$H/slow\").text)")"
        expect_eq "harbor: async handler does not block event loop" "opened-by-peer opened" "$("$CPLUS" -e "import \"http\"
import \"threading\"
async fn wait_req() { return http.get(\"$H/wait\", {\"timeout\": 3}).text }
let t = wait_req()
let open = \"\"
let i = 0
while i < 400 {
  let r = http.get(\"$H/open\", {\"timeout\": 3})
  open = r.text
  if open != \"too early\" { break }
  threading.sleep(5)
  i = i + 1
}
print(open, await t)")"
        expect_eq "harbor: slow handler overlaps with fast request" "async ok slow done" "$("$CPLUS" -e "import \"http\"
async fn slow_req() { return http.get(\"$H/slow\", {\"timeout\": 3}).text }
let slow = slow_req()
let fast = http.get(\"$H/async\", {\"timeout\": 3}).text
print(fast, await slow)")"

        listen_port=$(python3 -c 'import socket
s = socket.socket()
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()')
        cat > "$tmp_h/listen.cp" <<'CP'
import "harbor"
let app = harbor.new()
app.get("/", fn(req) { return "lan" })
app.listen(int(arg(0)), "0.0.0.0")
CP
        "$CPLUS" "$tmp_h/listen.cp" "$listen_port" > "$tmp_h/listen.log" 2>&1 &
        listen_srv=$!
        listen_body=""
        i=0
        while [ "$i" -lt 50 ]; do
            listen_body=$(python3 -c 'import socket,sys
s = socket.create_connection(("127.0.0.1", int(sys.argv[1])), timeout=1)
s.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
parts = []
while True:
    chunk = s.recv(4096)
    if not chunk: break
    parts.append(chunk)
s.close()
print(b"".join(parts).split(b"\r\n\r\n", 1)[1].decode())' "$listen_port" 2>/dev/null) && break
            sleep 0.1
            i=$((i + 1))
        done
        expect_eq "harbor listen host LAN" "lan" "$listen_body"
        kill "$listen_srv" 2>/dev/null
        wait "$listen_srv" 2>/dev/null
    fi
    kill "$h_srv" 2>/dev/null
    wait "$h_srv" 2>/dev/null
    rm -rf "$tmp_h"
fi

echo "== stress alokasi (B1)"
expect_eq "stress alokasi" "ok 46500 610" "$("$CPLUS" tests/stress.cp 2>&1)"

echo "== supervisor"
expect_eq "supervisor start stop" "running
a 0
a 1
true
stopped" "$("$CPLUS" -e 'import "supervisor_native"
fn w() {
  let i = 0
  while i < 2 { print("a", i); i = i + 1 }
}
let h = supervisor_native.start([
  {"id": "a", "start": w, "restart": "temporary"}
], {"tick_ms": 2})
print(supervisor_native.status(h))
print(supervisor_native.stop(h, 2000))
print(supervisor_native.status(h))')"
expect_eq "supervisor strategi one_for_one/one_for_all/rest_for_one" "one_for_one a= 1 b= 2 c= 1
one_for_all a= 2 b= 2 c= 2
rest_for_one a= 1 b= 2 c= 2" "$("$CPLUS" -e 'import "supervisor_native"
import "threading"
fn run_for(strategy) {
  let state = {"a": 0, "b": 0, "c": 0}
  fn worker_a() {
    state["a"] = state["a"] + 1
    while true { threading.sleep(20) }
  }
  fn worker_b() {
    state["b"] = state["b"] + 1
    if state["b"] == 1 { error("b crashes once") }
    while true { threading.sleep(20) }
  }
  fn worker_c() {
    state["c"] = state["c"] + 1
    while true { threading.sleep(20) }
  }
  let h = supervisor_native.start([
    {"id": "a", "start": worker_a},
    {"id": "b", "start": worker_b},
    {"id": "c", "start": worker_c}
  ], {"strategy": strategy, "max_restarts": 10, "tick_ms": 2})
  threading.sleep(200)
  supervisor_native.stop(h, 3000)
  print(strategy, "a=", state["a"], "b=", state["b"], "c=", state["c"])
}
run_for("one_for_one")
run_for("one_for_all")
run_for("rest_for_one")')"
expect_eq "supervisor restart permanent/transient/temporary" "temporary runs= 1 alive= false
transient runs= 2 alive= false
permanent runs= 3 alive= true" "$("$CPLUS" -e 'import "supervisor_native"
import "threading"
fn scenario(policy) {
  let runs = {"n": 0}
  fn child() {
    runs["n"] = runs["n"] + 1
    if runs["n"] == 1 { error("first run fails") }
    if runs["n"] == 2 { threading.sleep(30); return }
    while true { threading.sleep(20) }
  }
  let h = supervisor_native.start([
    {"id": "c", "start": child, "restart": policy}
  ], {"tick_ms": 2, "max_restarts": 5})
  threading.sleep(250)
  print(policy, "runs=", runs["n"], "alive=", supervisor_native.which_children(h)[0]["alive"])
  supervisor_native.stop(h, 3000)
}
scenario("temporary")
scenario("transient")
scenario("permanent")')"
expect_eq "supervisor restart intensity raise" "caught true
failed
run raised" "$("$CPLUS" -e 'import "supervisor_native"
import "text"
fn bad() { error("boom") }
let h = supervisor_native.start([
  {"id": "a", "start": bad}
], {"max_restarts": 2, "max_seconds": 1, "tick_ms": 2})
try {
  supervisor_native.wait(h)
} catch e {
  print("caught", text.contains(e, "exceeded restart intensity"))
}
print(supervisor_native.status(h))
try {
  supervisor_native.run([{"id": "a", "start": bad}], {"max_restarts": 0, "tick_ms": 2})
} catch e {
  print("run raised")
}')"
expect_eq "supervisor terminate dan restart child" "true false 1
true true 1
runs= 2 specs= 1 active= 1 supervisors= 0" "$("$CPLUS" -e 'import "supervisor_native"
import "threading"
let runs = {"n": 0}
fn w() {
  runs["n"] = runs["n"] + 1
  while true { threading.sleep(20) }
}
let h = supervisor_native.start([
  {"id": "w", "start": w}
], {"tick_ms": 2})
threading.sleep(100)
print(supervisor_native.terminate_child(h, "w"), supervisor_native.which_children(h)[0]["alive"], runs["n"])
threading.sleep(30)
print(supervisor_native.restart_child(h, "w"), supervisor_native.which_children(h)[0]["alive"], runs["n"])
threading.sleep(80)
let counts = supervisor_native.count_children(h)
print("runs=", runs["n"], "specs=", counts["specs"], "active=", counts["active"], "supervisors=", counts["supervisors"])
supervisor_native.stop(h, 2000)')"
expect_eq "supervisor anak bertipe supervisor" "true running true" "$("$CPLUS" -e 'import "supervisor_native"
import "threading"
fn leaf() { threading.sleep(10) }
fn group() {
  let inner = supervisor_native.start([
    {"id": "leaf", "start": leaf, "restart": "temporary"}
  ], {"tick_ms": 2})
  supervisor_native.wait(inner)
}
let outer = supervisor_native.start([
  {"id": "g", "start": group, "type": "supervisor"}
], {"tick_ms": 2})
threading.sleep(80)
let child = supervisor_native.which_children(outer)[0]
print(child["type"] == "supervisor", supervisor_native.status(outer), supervisor_native.stop(outer, 2000))')"
expect_err "supervisor id duplikat" "unique" 1 "$CPLUS" -e 'import "supervisor_native"
fn w() { return 1 }
supervisor_native.start([
  {"id": "a", "start": w},
  {"id": "a", "start": w}
])'
expect_err "supervisor spec bukan dict" "dictionary" 1 "$CPLUS" -e 'import "supervisor_native"
supervisor_native.start([1])'
expect_err "supervisor start wajib fungsi" "requires start to be a function" 1 "$CPLUS" -e 'import "supervisor_native"
supervisor_native.start([{"id": "a", "start": 1}])'
expect_err "supervisor strategi tidak dikenal" "one_for_one" 1 "$CPLUS" -e 'import "supervisor_native"
fn w() { return 1 }
supervisor_native.start([], {"strategy": "nope"})'
expect_err "supervisor restart tidak dikenal" "permanent" 1 "$CPLUS" -e 'import "supervisor_native"
fn w() { return 1 }
supervisor_native.start([{"id": "a", "start": w, "restart": "nope"}])'
expect_err "supervisor child tidak dikenal" "unknown child id" 1 "$CPLUS" -e 'import "supervisor_native"
fn w() { return 1 }
let h = supervisor_native.start([], {"tick_ms": 2})
supervisor_native.terminate_child(h, "ghost")'
expect_eq "builtin error bisa ditangkap" "true" "$("$CPLUS" -e 'import "text"
try {
  error("pesan khusus")
} catch e {
  print(text.contains(e, "pesan khusus"))
}')"

echo "== ownership & closure (B3)"
expect_eq "member access dalam loop" "leaks 312500
supervisor true 1" "$("$CPLUS" tests/leaks.cp 2>&1)"
expect_eq "member chain dari hasil index" "6 2" "$("$CPLUS" -e 'let d = {"a": [{"b": 6}, 2]}
print(d["a"][0].b, d["a"][1])' 2>&1)"
expect_eq "modul tetap hidup setelah scope import" "61 62" "$("$CPLUS" -e 'fn first() {
  import "crypto"
  return crypto.hex_encode("a")
}
let a = first()
import "crypto"
print(a, crypto.hex_encode("b"))' 2>&1)"
expect_eq "closure lokal di loop" "5050 10" "$("$CPLUS" -e 'let total = 0
let i = 0
while i < 100 {
  fn helper(n) { return n + 1 }
  total = total + helper(i)
  i = i + 1
}
let j = 0
let sum = 0
while j < 5 {
  let a = []
  push(a, fn() { return j })
  sum = sum + a[0]()
  j = j + 1
}
print(total, sum)' 2>&1)"
if [ -n "${CPLUS_CO_TEST:-}" ]; then
    expect_eq "1000 coroutines / run token" "coroutines 1000 sockets 1000 done
nested 41 recursion 1000 imports 992 done
failed true failed detached 1
async error caught done
park wake timeout done
pool fs shell http quick timeout cancel restart done" "$(timeout 60 "$CPLUS_CO_TEST" tests/coroutines.cp 2>/dev/null)"
fi

echo "== multiprocessing (fork-safety)"
expect_eq "fork child fs.read setelah worker pool hidup" "child-fs-read
fork true true" "$("$CPLUS" -e 'import "fs"
import "time"
import "multiprocessing_native"
let warm = fs.read("tests/run.sh")
if len(warm) == 0 { error("warm read empty") }
fn child_read() {
  let data = fs.read("tests/run.sh")
  if len(data) == 0 { error("child read empty") }
  print("child-fs-read")
}
let before = time.clock()
let ok = multiprocessing_native._fork_test(child_read)
let elapsed = time.clock() - before
let again = fs.read("tests/run.sh")
if len(again) == 0 { error("parent read empty") }
print("fork", ok, elapsed < 1000)')"
expect_eq "fork child fs.read diulang 200x" "true" \
    "$(timeout 60 "$CPLUS" -e 'import "fs"
import "multiprocessing_native"
let warm = fs.read("tests/run.sh")
if len(warm) == 0 { error("warm read empty") }
fn child_read() {
  let data = fs.read("tests/run.sh")
  if len(data) == 0 { error("child read empty") }
}
let i = 0
let all = true
while i < 200 {
  if multiprocessing_native._fork_test(child_read) == false { all = false }
  i = i + 1
}
print(all)')"
expect_err "fork menolak coroutine non-main aktif" \
    "multiprocessing: fork requires a quiet runtime (no active threads)" 1 \
    "$CPLUS" -e 'import "threading"
import "multiprocessing_native"
let e = threading.event_new()
let t = threading.thread_new(fn() { threading.event_wait(e) })
threading.thread_start(t)
multiprocessing_native._fork_test(fn() {})'
expect_eq "fork mereset lock threading di child" "child-unlocked
true" "$(timeout 10 "$CPLUS" -e 'import "threading"
import "multiprocessing_native"
let l = threading.lock_new()
threading.lock_acquire(l)
let ok = multiprocessing_native._fork_test(fn() {
  threading.lock_acquire(l)
  threading.lock_release(l)
  print("child-unlocked")
})
threading.lock_release(l)
print(ok)')"

echo "== multiprocessing (Process lifecycle)"
mp_dir=$(mktemp -d)
expect_eq "Process: 2 proses menulis file berbeda" "true true 0 0 satu dua" \
    "$("$CPLUS" -e "import \"multiprocessing\"
import \"fs\"
fn tulis(path, isi) { fs.write(path, isi) }
let p1 = multiprocessing.Process(tulis, [\"$mp_dir/a.txt\", \"satu\"])
let p2 = multiprocessing.Process(tulis, [\"$mp_dir/b.txt\", \"dua\"])
p1.start()
p2.start()
let ok1 = p1.join(5000)
let ok2 = p2.join(5000)
print(ok1, ok2, p1.exitcode, p2.exitcode, fs.read(\"$mp_dir/a.txt\"), fs.read(\"$mp_dir/b.txt\"))
p1.close()
p2.close()" 2>&1)"
expect_eq "Process: error child tertangkap di parent" "true true true true" \
    "$("$CPLUS" -e 'import "multiprocessing"
import "text"
let p = multiprocessing.Process(fn() { error("boom") })
p.start()
let ok = p.join(5000)
let err = p.error()
print(ok, p.exitcode != 0, err != nil, text.contains(err, "boom"))
p.close()' 2>&1)"
mp_non_pid="$mp_dir/non.pid"
timeout 5 "$CPLUS" -e "import \"multiprocessing\"
import \"threading\"
import \"fs\"
fn sleeper() { threading.sleep(200) }
let p = multiprocessing.Process(sleeper)
p.start()
fs.write(\"$mp_non_pid\", str(p.pid))
exit(0)" >/dev/null 2>&1
mp_rc=$?
mp_child=$(cat "$mp_non_pid" 2>/dev/null)
if [ "$mp_rc" -eq 0 ] && [ -n "$mp_child" ] && ! kill -0 "$mp_child" 2>/dev/null; then
    ok "Process: parent exit(0) menjemput child non-daemon (tanpa zombie)"
else
    bad "Process: parent exit(0) menjemput child non-daemon (tanpa zombie)" \
        "rc=$mp_rc pid=$mp_child"
fi
mp_daemon_pid="$mp_dir/daemon.pid"
mp_daemon_out=$(timeout 5 "$CPLUS" -e "import \"multiprocessing\"
import \"threading\"
import \"fs\"
fn sleeper() { threading.sleep(10000) }
let p = multiprocessing.Process(sleeper)
p.set_daemon(true)
print(p.daemon)
p.start()
fs.write(\"$mp_daemon_pid\", str(p.pid))
exit(0)" 2>&1)
mp_rc=$?
mp_child=$(cat "$mp_daemon_pid" 2>/dev/null)
if [ "$mp_rc" -eq 0 ] && [ "$mp_daemon_out" = "true" ] && \
   [ -n "$mp_child" ] && ! kill -0 "$mp_child" 2>/dev/null; then
    ok "Process: daemon dimatikan saat parent exit"
else
    bad "Process: daemon dimatikan saat parent exit" \
        "rc=$mp_rc out=$mp_daemon_out pid=$mp_child"
fi
expect_eq "Process: 100 proses berurutan tanpa bocor fd" "true" \
    "$(timeout 30 "$CPLUS" -e 'import "multiprocessing"
import "fs"
let warm = fs.list("/proc/self/fd")
let before = len(fs.list("/proc/self/fd"))
fn noop(i) { return i }
let i = 0
let all = true
while i < 100 {
  let p = multiprocessing.Process(noop, [i])
  p.start()
  if p.join(5000) == false { all = false }
  p.close()
  i = i + 1
}
let after = len(fs.list("/proc/self/fd"))
print(all and before == after)' 2>&1)"
rm -rf "$mp_dir"

echo "== multiprocessing (Marshal + Queue)"
expect_eq "Queue: roundtrip tipe JSON, empty, qsize" "42 true nil 1.5 x true 0 false 1" \
    "$(timeout 10 "$CPLUS" -e 'import "multiprocessing"
let q = multiprocessing.Queue()
let v1 = {"n": 42, "b": true, "z": nil, "f": 1.5, "arr": [1, "x", false]}
let e0 = q.empty()
let s0 = q.qsize()
q.put(v1)
let e1 = q.empty()
let s1 = q.qsize()
let out = q.get(1000)
print(out["n"], out["b"], out["z"], out["f"], out["arr"][1], e0, s0, e1, s1)
q.close()' 2>&1)"
expect_eq "Queue: get(1) kosong -> Empty tertangkap" "true true" \
    "$(timeout 10 "$CPLUS" -e 'import "multiprocessing"
import "text"
let q = multiprocessing.Queue()
let caught = false
try { q.get(1) } catch e { caught = text.contains(e, "Empty") }
print(caught, q.empty())
q.close()' 2>&1)"
expect_eq "Queue: maxsize penuh -> Full tertangkap" "true a true" \
    "$(timeout 10 "$CPLUS" -e 'import "multiprocessing"
import "text"
let q = multiprocessing.Queue(1)
q.put("a")
let caught = false
try { q.put("b", 1) } catch e { caught = text.contains(e, "Full") }
let out = q.get(1000)
print(caught, out, q.empty())
q.close()' 2>&1)"
expect_eq "Queue: coroutine producer/consumer park bergantian" "prod 4950" \
    "$(timeout 10 "$CPLUS" -e 'import "multiprocessing"
async fn prod(q) {
  let i = 0
  while i < 100 {
    q.put(i, 2000)
    i = i + 1
  }
  return "prod"
}
async fn cons(q) {
  let sum = 0
  let i = 0
  while i < 100 {
    sum = sum + q.get(2000)
    i = i + 1
  }
  return sum
}
let q = multiprocessing.Queue(4)
let c = cons(q)
let p = prod(q)
print(await p, await c)
q.close()' 2>&1)"
expect_eq "Queue: EOF setelah pipe ditutup" "akhir true" \
    "$(timeout 10 "$CPLUS" -e 'import "multiprocessing_native"
import "text"
let h = multiprocessing_native.queue_new()
multiprocessing_native.queue_put(h, "akhir", 1000)
multiprocessing_native.queue_close(h)
let v = multiprocessing_native.queue_get(h, 1000)
let caught = false
try { multiprocessing_native.queue_get(h, 100) } catch e { caught = text.contains(e, "EOF") }
print(v, caught)' 2>&1)"
expect_err "Queue: tolak nilai tak termarshal" \
    "cannot marshal value of type function" 1 \
    "$CPLUS" -e 'import "multiprocessing"; let q = multiprocessing.Queue(); q.put(fn() {})'
expect_eq "Queue: tolak float non-finite" "true" \
    "$(timeout 10 "$CPLUS" -e 'import "multiprocessing"
import "text"
let q = multiprocessing.Queue()
let caught = false
try { q.put(1e400) } catch e { caught = text.contains(e, "non-finite float") }
print(caught)
q.close()' 2>&1)"
expect_eq "Queue: tolak array terlalu dalam" "true" \
    "$(timeout 10 "$CPLUS" -e 'import "multiprocessing"
import "text"
let q = multiprocessing.Queue()
let a = []
let i = 0
while i < 70 { a = [a]; i = i + 1 }
let caught = false
try { q.put(a) } catch e { caught = text.contains(e, "nesting is too deep") }
print(caught)
q.close()' 2>&1)"
expect_eq "cpu_count positif" "true" \
    "$(timeout 10 "$CPLUS" -e 'import "multiprocessing"; print(multiprocessing.cpu_count() > 0)' 2>&1)"
expect_eq "Queue: qsize/maxsize lintas proses" "satu 1 false 0 true dua true" \
    "$(timeout 10 "$CPLUS" -e 'import "multiprocessing"
import "text"
fn child(q, sig, ack) {
  q.put("satu")
  sig.put(1)
  ack.get(5000)
  q.put("dua")
}
let q = multiprocessing.Queue(1)
let sig = multiprocessing.Queue()
let ack = multiprocessing.Queue()
let p = multiprocessing.Process(child, [q, sig, ack])
p.start()
sig.get(5000)
let s1 = q.qsize()
let e1 = q.empty()
let full = false
try { q.put("penuh", 1) } catch e { full = text.contains(e, "Full") }
let v1 = q.get(1000)
let s2 = q.qsize()
ack.put(1)
let v2 = q.get(5000)
let joined = p.join(5000)
print(v1, s1, e1, s2, full, v2, joined)
p.close()
q.close()
sig.close()
ack.close()' 2>&1)"
if [ "$has_crypto" = yes ]; then
expect_eq "Queue: 2 penulis besar bersamaan tidak interleave" "true 20 20 true true 0 0" \
    "$(timeout 15 "$CPLUS" -e 'import "multiprocessing"
import "crypto"
fn build() {
  let unit = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
  let chunk = ""
  let i = 0
  while i < 32 { chunk = chunk + unit; i = i + 1 }
  let big = ""
  i = 0
  while i < 8 { big = big + chunk; i = i + 1 }
  return big
}
fn writer(q, id) {
  let s = build()
  let i = 0
  while i < 20 {
    q.put({"w": id, "i": i, "s": s})
    i = i + 1
  }
}
let s = build()
let h = crypto.sha256(s)
let q = multiprocessing.Queue()
let p1 = multiprocessing.Process(writer, [q, 1])
let p2 = multiprocessing.Process(writer, [q, 2])
p1.start()
p2.start()
let c1 = 0
let c2 = 0
let ok = true
let n = 0
while n < 40 {
  let v = q.get(5000)
  let w = v["w"]
  let i = v["i"]
  if len(v["s"]) != len(s) or crypto.sha256(v["s"]) != h { ok = false }
  if w == 1 {
    if i != c1 { ok = false }
    c1 = c1 + 1
  } else {
    if w == 2 {
      if i != c2 { ok = false }
      c2 = c2 + 1
    } else { ok = false }
  }
  n = n + 1
}
let j1 = p1.join(5000)
let j2 = p2.join(5000)
print(ok, c1, c2, j1, j2, p1.exitcode, p2.exitcode)
p1.close()
p2.close()
q.close()' 2>&1)"
else
    echo "  skip  Queue 2 penulis besar (build tanpa OpenSSL crypto)"
fi
expect_eq "Queue: 10.000 pesan bolak-balik < 2 detik" "true true true 0" \
    "$(timeout 20 "$CPLUS" -e 'import "multiprocessing"
import "time"
fn echo(qin, qout) {
  let i = 0
  while i < 5000 {
    let v = qin.get()
    qout.put(v + 1)
    i = i + 1
  }
  qin.close()
  qout.close()
}
let a = multiprocessing.Queue()
let b = multiprocessing.Queue()
let p = multiprocessing.Process(echo, [a, b])
let t0 = time.clock()
p.start()
let ok = true
let i = 0
while i < 5000 {
  a.put(i)
  if b.get(5000) != i + 1 { ok = false }
  i = i + 1
}
let elapsed = time.clock() - t0
let joined = p.join(5000)
print(ok, elapsed < 2000, joined, p.exitcode)
p.close()
a.close()
b.close()' 2>&1)"
if [ "$has_crypto" = yes ]; then
expect_eq "Queue: payload 1 MB utuh (sha256)" "1048576 true true true 0" \
    "$(timeout 20 "$CPLUS" -e 'import "multiprocessing"
import "crypto"
fn worker(qin, qout) {
  let s = qin.get(5000)
  qout.put([len(s), crypto.sha256(s)])
}
fn build_big() {
  let unit = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
  let chunk = ""
  let i = 0
  while i < 64 { chunk = chunk + unit; i = i + 1 }
  let big = ""
  i = 0
  while i < 256 { big = big + chunk; i = i + 1 }
  return big
}
let s = build_big()
let h = crypto.sha256(s)
let qin = multiprocessing.Queue()
let qout = multiprocessing.Queue()
let p = multiprocessing.Process(worker, [qin, qout])
p.start()
qin.put(s)
let r = qout.get(10000)
let joined = p.join(5000)
print(len(s), r[0] == len(s), r[1] == h, joined, p.exitcode)
p.close()
qin.close()
qout.close()' 2>&1)"
else
    echo "  skip  Queue payload 1 MB (build tanpa OpenSSL crypto)"
fi
# Pola benar: baca queue selagi child hidup, baru join. Pola salah (join dulu
# sebelum menguras queue saat payload melebihi buffer pipe) akan menggantung;
# peringatannya ada di komentar lib/multiprocessing.cp.
expect_eq "Queue: parent get sebelum join (pola bebas deadlock)" "1048576 true true 0" \
    "$(timeout 10 "$CPLUS" -e 'import "multiprocessing"
fn child(q) {
  let unit = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
  let chunk = ""
  let i = 0
  while i < 64 { chunk = chunk + unit; i = i + 1 }
  let big = ""
  i = 0
  while i < 256 { big = big + chunk; i = i + 1 }
  q.put(big)
}
let q = multiprocessing.Queue()
let p = multiprocessing.Process(child, [q])
p.start()
let v = q.get(5000)
let joined = p.join(5000)
print(len(v), len(v) == 1048576, joined, p.exitcode)
p.close()
q.close()' 2>&1)"

echo "== multiprocessing (Pipe + Pool + current_process)"
expect_eq "Pipe: roundtrip dua arah, poll, EOF" "false true 7 3 true" \
    "$(timeout 10 "$CPLUS" -e 'import "multiprocessing"
import "text"
let pair = multiprocessing.pipe()
let a = pair[0]
let b = pair[1]
a.send({"x": 7})
let ready = b.poll(1000)
let got = b.recv(1000)
let empty = a.poll(1)
b.send([1, 2, 3])
let back = a.recv(1000)
a.close()
let eof = false
try { b.recv(100) } catch e { eof = text.contains(e, "EOF") }
print(empty, ready, got["x"], back[2], eof)
b.close()' 2>&1)"
expect_eq "Pipe: payload 1 MB lintas proses + active_children" \
    "true true true true true true true true 0 0" \
    "$(timeout 20 "$CPLUS" -e 'import "multiprocessing"
import "text"
fn worker(conn) {
  let big = conn.recv(5000)
  let me = multiprocessing.current_process()
  conn.send({
    "len": len(big),
    "pid_ok": me.pid > 0,
    "kids": len(multiprocessing.active_children())
  })
  conn.close()
}
let pair = multiprocessing.pipe()
let a = pair[0]
let b = pair[1]
let p = multiprocessing.Process(worker, [b], "anak")
p.start()
b.close()
let kids = multiprocessing.active_children()
let kid_ok = len(kids) == 1 and kids[0].pid == p.pid and kids[0].name == "anak"
let cur = multiprocessing.current_process()
let unit = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
let chunk = ""
let i = 0
while i < 64 { chunk = chunk + unit; i = i + 1 }
let big = ""
i = 0
while i < 256 { big = big + chunk; i = i + 1 }
a.send(big)
let reply = a.recv(10000)
let eof = false
try { a.recv(100) } catch e { eof = text.contains(e, "EOF") }
let joined = p.join(5000)
let after = len(multiprocessing.active_children())
print(kid_ok, cur.pid > 0, cur.name == "MainProcess", reply["len"] == 1048576, reply["pid_ok"], reply["kids"] == 0, eof, joined, p.exitcode, after)
a.close()
p.close()' 2>&1)"
expect_eq "Pool: map 8 task < 0.6x serial" "true true true" \
    "$(timeout 60 "$CPLUS" -e 'import "time"
import "multiprocessing"
fn work(n) {
  let x = 1
  let i = 0
  while i < n {
    x = (x * 1103515245 + 12345) % 2147483647
    i = i + 1
  }
  return x
}
let ns = 150000
let t0 = time.clock()
let serial = []
let i = 0
while i < 8 { push(serial, work(ns)); i = i + 1 }
let serial_ms = time.clock() - t0
let pool = multiprocessing.Pool(4)
let t1 = time.clock()
let parallel = pool.map(fn(x) { return work(ns) }, [0, 1, 2, 3, 4, 5, 6, 7])
let parallel_ms = time.clock() - t1
let ok = len(parallel) == 8
i = 0
while i < 8 {
  if parallel[i] != serial[i] { ok = false }
  i = i + 1
}
pool.close()
pool.join()
print(ok, parallel_ms * 10 < serial_ms * 6, serial_ms > 0)' 2>&1)"
expect_eq "Pool: closure map, starmap, apply, array kosong" \
    "4 7 10 13 6 20 5 0" \
    "$(timeout 20 "$CPLUS" -e 'import "multiprocessing"
fn make_scale(k) {
  return fn(x) { return x * k + 1 }
}
let pool = multiprocessing.Pool(2)
let a = pool.map(make_scale(3), [1, 2, 3, 4])
let b = pool.starmap(fn(x, y) { return x * y }, [[2, 3], [4, 5]])
let c = pool.apply(fn(x, y) { return x - y }, [9, 4])
let empty = pool.map(fn(x) { return x }, [])
print(a[0], a[1], a[2], a[3], b[0], b[1], c, len(empty))
pool.close()
pool.join()' 2>&1)"
expect_eq "Pool: error worker diteruskan dan pool tertutup ditolak" \
    "true true true" \
    "$(timeout 20 "$CPLUS" -e 'import "multiprocessing"
import "text"
fn bad(x) {
  if x == 2 { error("pool boom") }
  return x
}
let pool = multiprocessing.Pool(2)
let caught = false
let msg = ""
try { pool.map(bad, [1, 2, 3, 4]) } catch e { caught = true; msg = e }
pool.close()
let closed = false
try { pool.map(fn(x) { return x }, [1]) } catch e { closed = text.contains(e, "closed") }
print(caught, text.contains(msg, "pool boom"), closed)' 2>&1)"
expect_eq "Pool: worker exit tanpa hasil -> error jelas" "true true" \
    "$(timeout 20 "$CPLUS" -e 'import "multiprocessing"
import "text"
fn exiter(x) {
  if x == 2 { exit(7) }
  return x
}
let pool = multiprocessing.Pool(2)
let caught = false
let msg = ""
try { pool.map(exiter, [1, 2, 3, 4]) } catch e { caught = true; msg = e }
pool.close()
print(caught, text.contains(msg, "worker"))' 2>&1)"
expect_err "Pool: jumlah proses harus positif" "positive" 1 \
    "$CPLUS" -e 'import "multiprocessing"
multiprocessing.Pool(0)'
expect_err "Pool: target map harus fungsi" "function target" 1 \
    "$CPLUS" -e 'import "multiprocessing"
let pool = multiprocessing.Pool(2)
pool.map(42, [1])
pool.close()'
expect_eq "fork quiet: Pool.map menolak saat thread/coroutine aktif" "true true" \
    "$(timeout 15 "$CPLUS" -e 'import "multiprocessing"
import "threading"
import "text"
let e = threading.event_new()
let t = threading.thread_new(fn() { threading.event_wait(e) })
threading.thread_start(t)
let pool = multiprocessing.Pool(2)
let caught = false
try {
  pool.map(fn(x) { return x + 1 }, [1, 2])
} catch err {
  caught = text.contains(err, "quiet runtime")
}
pool.close()
threading.event_set(e)
let joined = threading.thread_join(t, 2000)
print(caught, joined)' 2>&1)"
expect_eq "fork quiet: Pool.map menolak saat job worker async aktif" "true true" \
    "$(timeout 15 "$CPLUS" -e 'import "multiprocessing"
import "threading"
import "shell"
import "text"
let t = threading.thread_new(fn() {
  let r = shell.run("sleep 0.4")
  return r["ok"]
})
threading.thread_start(t)
threading.sleep(50)
let pool = multiprocessing.Pool(2)
let caught = false
try {
  pool.map(fn(x) { return x + 1 }, [1, 2])
} catch err {
  caught = text.contains(err, "quiet runtime")
}
pool.close()
let joined = threading.thread_join(t, 2000)
print(caught, joined)' 2>&1)"
expect_eq "fork quiet: Pool.map menolak saat supervisor aktif" \
    "true true true" \
    "$(timeout 15 "$CPLUS" -e 'import "multiprocessing"
import "supervisor_native"
import "threading"
import "text"
fn worker() { while true { threading.sleep(20) } }
let h = supervisor_native.start([
  {"id": "w", "start": worker}
], {"tick_ms": 2})
let caught = false
try {
  multiprocessing.Pool(2).map(fn(x) { return x + 1 }, [1, 2])
} catch err {
  caught = text.contains(err, "quiet runtime")
}
let stopped = supervisor_native.stop(h, 3000)
let after = len(multiprocessing.active_children()) == 0
print(caught, stopped, after)' 2>&1)"

echo "== multiprocessing (Sync lintas proses + context)"
expect_eq "Sync: Lock/Event/Semaphore/Barrier dasar" "false true false false true true false
false false true true false
true true false true 0" \
    "$(timeout 10 "$CPLUS" -e 'import "multiprocessing"
let l = multiprocessing.Lock()
let a0 = l.locked()
let a1 = l.acquire(0)
let a2 = l.acquire(0)
let a3 = l.acquire(10)
let lk = l.locked()
l.release()
let a4 = l.acquire(0)
l.release()
let lk2 = l.locked()
l.close()
let e = multiprocessing.Event()
let e0 = e.is_set()
let w0 = e.wait(5)
e.set()
let e1 = e.is_set()
let w1 = e.wait(0)
e.clear()
let e2 = e.is_set()
e.close()
let s = multiprocessing.Semaphore(2)
let s1 = s.acquire(0)
let s2 = s.acquire(0)
let s3 = s.acquire(0)
s.release()
let s4 = s.acquire(0)
s.release()
s.release()
s.close()
let b = multiprocessing.Barrier(1)
let bi = b.wait(0)
b.close()
print(a0, a1, a2, a3, lk, a4, lk2)
print(e0, w0, e1, w1, e2)
print(s1, s2, s3, s4, bi)' 2>&1)"
mp_sync_dir=$(mktemp -d)
printf '0' > "$mp_sync_dir/counter"
expect_eq "Lock lintas proses: 2 proses x 100 increment file = 200" \
    "true true 0 0 200" \
    "$(timeout 40 "$CPLUS" -e "import \"multiprocessing\"
import \"fs\"
fn bump(lock, path) {
  let i = 0
  while i < 100 {
    lock.acquire()
    let n = int(fs.read(path))
    fs.write(path, str(n + 1))
    lock.release()
    i = i + 1
  }
}
let lock = multiprocessing.Lock()
let p1 = multiprocessing.Process(bump, [lock, \"$mp_sync_dir/counter\"])
let p2 = multiprocessing.Process(bump, [lock, \"$mp_sync_dir/counter\"])
p1.start()
p2.start()
let j1 = p1.join(15000)
let j2 = p2.join(15000)
let n = fs.read(\"$mp_sync_dir/counter\")
print(j1, j2, p1.exitcode, p2.exitcode, n)
p1.close()
p2.close()
lock.close()" 2>&1)"
printf '0' > "$mp_sync_dir/nolock"
expect_eq "Lock lintas proses: tanpa lock kehilangan update (< 200)" \
    "true true 0 0 true" \
    "$(timeout 40 "$CPLUS" -e "import \"multiprocessing\"
import \"fs\"
fn bump_unlocked(bar, path) {
  let i = 0
  while i < 100 {
    let n = int(fs.read(path))
    bar.wait(5000)
    fs.write(path, str(n + 1))
    bar.wait(5000)
    i = i + 1
  }
}
let bar = multiprocessing.Barrier(2)
let p1 = multiprocessing.Process(bump_unlocked, [bar, \"$mp_sync_dir/nolock\"])
let p2 = multiprocessing.Process(bump_unlocked, [bar, \"$mp_sync_dir/nolock\"])
p1.start()
p2.start()
let j1 = p1.join(15000)
let j2 = p2.join(15000)
let n = int(fs.read(\"$mp_sync_dir/nolock\"))
print(j1, j2, p1.exitcode, p2.exitcode, n < 200)
p1.close()
p2.close()
bar.close()" 2>&1)"
rm -rf "$mp_sync_dir"
expect_eq "Event lintas proses: parent set, child lihat dan set balik" \
    "false true true true 0 true true" \
    "$(timeout 15 "$CPLUS" -e 'import "multiprocessing"
fn child(go, done, q) {
  let got = go.wait(2000)
  done.set()
  q.put(got)
}
let go = multiprocessing.Event()
let done = multiprocessing.Event()
let q = multiprocessing.Queue()
let p = multiprocessing.Process(child, [go, done, q])
p.start()
let early = go.wait(10)
go.set()
let finished = done.wait(2000)
let got = q.get(2000)
let j = p.join(3000)
print(early, finished, got, j, p.exitcode, go.is_set(), done.is_set())
p.close()
q.close()
go.close()
done.close()' 2>&1)"
expect_eq "Semaphore lintas proses: parent pegang, child menunggu" \
    "true false true true 0" \
    "$(timeout 15 "$CPLUS" -e 'import "multiprocessing"
fn child(sem, q) {
  let a = sem.acquire(0)
  q.put(a)
  let b = sem.acquire(2000)
  q.put(b)
}
let sem = multiprocessing.Semaphore(1)
let first = sem.acquire(0)
let q = multiprocessing.Queue()
let p = multiprocessing.Process(child, [sem, q])
p.start()
let a = q.get(2000)
sem.release()
let b = q.get(3000)
let j = p.join(3000)
print(first, a, b, j, p.exitcode)
p.close()
q.close()
sem.close()' 2>&1)"
expect_eq "Barrier 3 proses lintas proses dua siklus tidak menggantung" \
    "6 true true true 0 0 0" \
    "$(timeout 20 "$CPLUS" -e 'import "multiprocessing"
fn party(bar, q) {
  let a = bar.wait(5000)
  let b = bar.wait(5000)
  q.put(a + b)
}
let bar = multiprocessing.Barrier(3)
let q = multiprocessing.Queue()
let p1 = multiprocessing.Process(party, [bar, q])
let p2 = multiprocessing.Process(party, [bar, q])
let p3 = multiprocessing.Process(party, [bar, q])
p1.start()
p2.start()
p3.start()
let x = q.get(5000)
let y = q.get(5000)
let z = q.get(5000)
let j1 = p1.join(5000)
let j2 = p2.join(5000)
let j3 = p3.join(5000)
print(x + y + z, j1, j2, j3, p1.exitcode, p2.exitcode, p3.exitcode)
p1.close()
p2.close()
p3.close()
q.close()
bar.close()' 2>&1)"
expect_eq "Barrier timeout mematahkan barrier dan error catchable" \
    "true true" \
    "$(timeout 10 "$CPLUS" -e 'import "multiprocessing"
import "text"
let b = multiprocessing.Barrier(2)
let first = false
try { b.wait(20) } catch e { first = text.contains(e, "broken barrier") }
let second = false
try { b.wait(10) } catch e { second = text.contains(e, "broken barrier") }
print(first, second)
b.close()' 2>&1)"
expect_eq "start_method/get_context: fork dan API konteks" \
    "fork fork fork fork
fork true true x true 0
true 0" \
    "$(timeout 15 "$CPLUS" -e 'import "multiprocessing"
import "multiprocessing_native"
fn kerja() { return nil }
let sm = multiprocessing.start_method()
let sm_native = multiprocessing_native.start_method()
let ctx = multiprocessing.get_context()
let chosen = ctx["method"]
let ctx_native = multiprocessing_native.get_context()
let l = ctx.Lock()
let acq = l.acquire(0)
let lk = l.locked()
l.release()
l.close()
let q = ctx.Queue()
q.put("x")
let got = q.get(1000)
q.close()
let sem = ctx.Semaphore(2)
sem.acquire(0)
sem.release()
sem.close()
let ev = ctx.Event()
ev.set()
let yes = ev.is_set()
ev.clear()
ev.close()
let bar = ctx.Barrier(1)
let idx = bar.wait()
bar.close()
let p = ctx.Process(kerja, [])
p.start()
let joined = p.join(5000)
let code = p.exitcode
p.close()
print(sm, sm_native, chosen, ctx_native)
print(ctx.start_method(), acq, lk, got, yes, idx)
print(joined, code)' 2>&1)"
expect_eq "set_start_method/get_context: spawn + forkserver" \
    "spawn spawn spawn
forkserver forkserver" \
    "$("$CPLUS" -e 'import "multiprocessing"
multiprocessing.set_start_method("spawn", true)
let a = multiprocessing.start_method()
let ca = multiprocessing.get_context("spawn")
let cg = multiprocessing.get_context().start_method()
multiprocessing.set_start_method("forkserver", true)
let b = multiprocessing.start_method()
let cb = multiprocessing.get_context("forkserver")
print(a, ca.start_method(), cg)
print(b, cb.start_method())' 2>&1)"
expect_err "set_start_method: konteks sudah diset" "already been set" 1 \
    "$CPLUS" -e 'import "multiprocessing"
multiprocessing.set_start_method("fork", true)
multiprocessing.set_start_method("spawn")'
expect_err "get_context: nama tidak dikenal" "unknown start method" 1 \
    "$CPLUS" -e 'import "multiprocessing"
multiprocessing.get_context("ngawur")'
expect_err "Lock: release tanpa acquire" "unlocked lock" 1 \
    "$CPLUS" -e 'import "multiprocessing"
multiprocessing.Lock().release()'
expect_err "Semaphore: nilai negatif" "non-negative" 1 \
    "$CPLUS" -e 'import "multiprocessing"
multiprocessing.Semaphore(-1)'
expect_err "Barrier: parties harus positif" "positive" 1 \
    "$CPLUS" -e 'import "multiprocessing"
multiprocessing.Barrier(0)'
expect_err "Sync native: handle tidak valid" "valid lock handle" 1 \
    "$CPLUS" -e 'import "multiprocessing_native"
multiprocessing_native.mlock_acquire(99, 0)'

echo "== multiprocessing (kwargs + member assignment)"
expect_eq "kwargs: fungsi user, default, posisional, member call" "123 129 728 124 7" \
    "$("$CPLUS" -e 'fn f(a, b = 2, c = 3) { return a * 100 + b * 10 + c }
fn g(a, b = 2) { return a + b }
let d = {"g": g}
print(f(1), f(1, c = 9), f(c = 8, a = 7), f(1, 2, c = 4), d.g(a = 5))' 2>&1)"
expect_eq "kwargs: panggilan posisional >4 arg tanpa keyword" "21" \
    "$("$CPLUS" -e 'fn sum6(a, b, c, d, e, f) { return a + b + c + d + e + f }
print(sum6(1, 2, 3, 4, 5, 6))' 2>&1)"
expect_eq "kwargs: async fn" "7 12" \
    "$("$CPLUS" -e 'async fn awork(a, b = 2) { return a + b }
print(await awork(a = 5), await awork(5, b = 7))' 2>&1)"
expect_err "kwargs: keyword tidak dikenal" "unexpected keyword argument 'c'" 1 \
    "$CPLUS" -e 'fn f(a) { return a }
f(1, c = 2)'
expect_err "kwargs: argumen ganda posisional+keyword" \
    "multiple values for argument 'a'" 1 \
    "$CPLUS" -e 'fn f(a) { return a }
f(1, a = 2)'
expect_err "kwargs: argumen wajib hilang" "missing required argument 'a'" 1 \
    "$CPLUS" -e 'fn f(a, b = 2) { return a + b }
f(b = 3)'
expect_err "kwargs: duplikat keyword" "duplicate keyword argument" 1 \
    "$CPLUS" -e 'fn f(a) { return a }
f(a = 1, a = 2)'
expect_err "kwargs: posisional setelah keyword" \
    "positional argument follows keyword argument" 1 \
    "$CPLUS" -e 'fn f(a, b = 2) { return a + b }
f(a = 1, 2)'
expect_err "kwargs: builtin menolak keyword" \
    "does not accept keyword arguments" 1 \
    "$CPLUS" -e 'print(x = 1)'
expect_err "kwargs: native menolak keyword" \
    "does not accept keyword arguments" 1 \
    "$CPLUS" -e 'import "multiprocessing_native"
multiprocessing_native.cpu_count(foo = 1)'
expect_eq "Process: kwargs dan p.daemon = true sebelum/sesudah start" \
    "true pekerja 42 true true true 0" \
    "$(timeout 15 "$CPLUS" -e 'import "multiprocessing"
import "text"
fn worker(n, q) { q.put(n * 2) }
let q = multiprocessing.Queue()
let p = multiprocessing.Process(target=worker, args=[21, q], name="pekerja")
p.daemon = true
let d0 = p.daemon
let nm = p.name
p.start()
let got = q.get(2000)
let caught = false
try { p.daemon = false } catch e { caught = text.contains(e, "before start") }
let joined = p.join(2000)
print(d0, nm, got, caught, p.daemon, joined, p.exitcode)
p.close()
q.close()' 2>&1)"
expect_eq "member assignment: dict, alias, nested, modul" "5 7 9 2 9" \
    "$("$CPLUS" -e 'let d = {"x": 1, "nested": {"v": 2}}
let alias = d
d.x = 5
d.y = 7
alias.nested.v = 9
import "text"
text._fase4_member = 9
print(d.x, alias.y, d.nested.v, alias.nested["v"] - 7, text._fase4_member)' 2>&1)"
expect_err "member assignment: target bukan dict/modul" \
    "requires a dictionary or module" 1 \
    "$CPLUS" -e 'let x = 1
x.y = 2'
expect_err "member assignment: lvalue invalid" "invalid assignment target" 1 \
    "$CPLUS" -e '1 = 2'
expect_err "member assignment: lvalue biner invalid" "invalid assignment target" 1 \
    "$CPLUS" -e 'let a = 1
a + 1 = 2'

echo "== multiprocessing (statement with)"
expect_eq "with: urutan enter/exit, multi manager, alias, nested 3 level" \
    "[enter a, enter b, body 30, exit b nil, exit a nil, enter c, enter d, enter e, nested 5, exit e nil, exit d nil, exit c nil]" \
    "$("$CPLUS" -e 'let log = []
fn cm(name, val) {
  return {
    "__enter__": fn() {
      push(log, "enter " + name)
      return val
    },
    "__exit__": fn(err) {
      if err == nil { push(log, "exit " + name + " nil") }
      else { push(log, "exit " + name + " err") }
      return nil
    }
  }
}
with cm("a", 10) as x, cm("b", 20) as y {
  push(log, "body " + str(x + y))
}
with cm("c", 1) {
  with cm("d", 2) as z {
    with cm("e", 3) as w {
      push(log, "nested " + str(z + w))
    }
  }
}
print(log)' 2>&1)"
expect_eq "with: error body memanggil __exit__(pesan) terbalik lalu diteruskan" \
    "[enter a, enter b, body, exit b err, exit a err] true true" \
    "$("$CPLUS" -e 'import "text"
let log = []
fn cm(name) {
  return {
    "__enter__": fn() { push(log, "enter " + name); return name },
    "__exit__": fn(err) {
      if err == nil { push(log, "exit " + name + " nil") }
      else { push(log, "exit " + name + " err") }
      return nil
    }
  }
}
let caught = false
let msg_ok = false
try {
  with cm("a") as a, cm("b") as b {
    push(log, "body")
    error("with boom")
  }
} catch e {
  caught = true
  msg_ok = text.contains(e, "with boom")
}
print(log, caught, msg_ok)' 2>&1)"
expect_eq "with: Pool menutup normal maupun saat error" \
    "[2, 4, 6] true true true" \
    "$(timeout 20 "$CPLUS" -e 'import "multiprocessing"
import "text"
let pool = multiprocessing.Pool(2)
let vals = nil
with pool as p {
  vals = p.map(fn(x) { return x * 2 }, [1, 2, 3])
}
let closed_after = false
try { pool.map(fn(x) { return x }, [1]) } catch e { closed_after = text.contains(e, "closed") }
let pool2 = multiprocessing.Pool(2)
let caught = false
let closed_err = false
try {
  with pool2 as p {
    let _ = p.map(fn(x) { return x + 1 }, [1, 2])
    error("pool with boom")
  }
} catch e { caught = text.contains(e, "pool with boom") }
try { pool2.map(fn(x) { return x }, [1]) } catch e { closed_err = text.contains(e, "closed") }
print(vals, closed_after, caught, closed_err)' 2>&1)"
expect_eq "with: return/break/continue tetap menjalankan __exit__" \
    "77 2 [r1, r2, r3, xr3:true, xr2:true, xr1:true, l0, xl0:true, l1, xl1:true]" \
    "$("$CPLUS" -e 'let log = []
fn cm(name) {
  return {
    "__enter__": fn() { push(log, name); return nil },
    "__exit__": fn(e) { push(log, "x" + name + ":" + str(e == nil)); return 5 }
  }
}
fn f() {
  with cm("r1") as a, cm("r2") as b {
    with cm("r3") as c { return 77 }
  }
  return 0
}
let r = f()
let i = 0
while i < 2 {
  with cm("l" + str(i)) as a {
    i = i + 1
    if i == 1 { continue }
    break
  }
}
print(r, i, log)' 2>&1)"
expect_eq "with: variabel/fungsi bernama with tetap kompatibel" "12 2 6" \
    "$("$CPLUS" -e 'let out = {"v": 0}
let with = fn(x) { out["v"] = x * 3; return x }
with(4)
with = {"x": 1}
with.x = 2
let with2 = 5
with2 = with2 + 1
print(out["v"], with.x, with2)' 2>&1)"
expect_err "with: nilai non-protokol" "with protocol requires a dictionary" 1 \
    "$CPLUS" -e 'with 42 as x { print(x) }'
expect_err "with: field __exit__ wajib ada" "requires '__exit__'" 1 \
    "$CPLUS" -e 'with {"__enter__": fn() { return 1 }} as x { print(x) }'
expect_err "with: field protokol harus fungsi" \
    "with protocol field '__enter__' must be a function" 1 \
    "$CPLUS" -e 'with {"__enter__": 1, "__exit__": fn(e) { return nil }} as x { print(x) }'
expect_err "with: wajib punya block" "with requires a '{ ... }' block" 1 \
    "$CPLUS" -e 'with 1'


echo "== multiprocessing (spawn/forkserver, Manager, Array, Value, shared_memory)"
f7dir=$(mktemp -d)
cat > "$f7dir/spawn.cp" <<EOF
import "multiprocessing"
import "fs"
fn kerja(x, path) {
  fs.write(path, str(x * 2))
  return nil
}
if __name__ == "__main__" {
  multiprocessing.set_start_method("spawn", true)
  let f = "$f7dir/spawn_out.txt"
  let p = multiprocessing.Process(kerja, [21, f])
  p.start()
  let ok = p.join(5000)
  print("main", ok, p.exitcode, p.error(), fs.read(f))
  p.close()
}
EOF
expect_eq "spawn: guard __name__, target top-level, hasil benar" \
    "main true 0 nil 42" "$("$CPLUS" "$f7dir/spawn.cp" 2>&1)"

cat > "$f7dir/spawn_ctx.cp" <<EOF
import "multiprocessing"
import "fs"
fn kerja(x, path) {
  fs.write(path, str(x + 1))
  return nil
}
if __name__ == "__main__" {
  let ctx = multiprocessing.get_context("spawn")
  let f = "$f7dir/spawn_ctx_out.txt"
  let p = ctx.Process(kerja, [41, f])
  p.start()
  let ok = p.join(5000)
  print("ctx", ok, p.exitcode, fs.read(f))
  p.close()
}
EOF
expect_eq "get_context(spawn).Process" \
    "ctx true 0 42" "$("$CPLUS" "$f7dir/spawn_ctx.cp" 2>&1)"

cat > "$f7dir/forkserver.cp" <<EOF
import "multiprocessing"
import "fs"
fn cek(path) {
  let fds = fs.list("/proc/self/fd")
  fs.write(path, str(len(fds)))
  return nil
}
if __name__ == "__main__" {
  let q = multiprocessing.Queue()
  let pair = multiprocessing.pipe()
  multiprocessing.set_start_method("forkserver", true)
  let f = "$f7dir/fds.txt"
  let p = multiprocessing.Process(cek, [f])
  p.start()
  let ok = p.join(5000)
  let child_n = int(fs.read(f))
  let parent_n = len(fs.list("/proc/self/fd"))
  print(ok, p.exitcode, child_n <= 6, parent_n > child_n)
  p.close()
  q.close()
  pair[0].close()
  pair[1].close()
}
EOF
expect_eq "forkserver: child bersih dari fd/socket parent" \
    "true 0 true true" "$("$CPLUS" "$f7dir/forkserver.cp" 2>&1)"

cat > "$f7dir/manager.cp" <<'EOF'
import "multiprocessing"
fn writer(d, i) {
  d["k" + str(i)] = i * 10
}
if __name__ == "__main__" {
  with multiprocessing.Manager() as m {
    let d = m.dict()
    let ns = m.Namespace()
    ns.a = 5
    let l = m.list()
    push(l, 7)
    push(l, 8)
    let q = m.Queue()
    q.put("hi")
    let p1 = multiprocessing.Process(writer, [d, 1])
    let p2 = multiprocessing.Process(writer, [d, 2])
    p1.start()
    p2.start()
    p1.join(5000)
    p2.join(5000)
    print("res", d["k1"], d["k2"], len(d), ns.a, len(l), l[0], q.get(1000))
    p1.close()
    p2.close()
  }
}
EOF
expect_eq "Manager: 2 proses menulis dict bersama + Namespace/list/Queue" \
    "res 10 20 2 5 2 7 hi" "$("$CPLUS" "$f7dir/manager.cp" 2>&1)"

cat > "$f7dir/array.cp" <<'EOF'
import "multiprocessing"
let a = multiprocessing.Array("i", 10)
fn worker() {
  let lk = a.get_lock()
  let i = 0
  while i < 200 {
    lk.acquire()
    a[0] = a[0] + 1
    lk.release()
    i = i + 1
  }
  lk.close()
}
if __name__ == "__main__" {
  let p1 = multiprocessing.Process(worker, [])
  let p2 = multiprocessing.Process(worker, [])
  p1.start()
  p2.start()
  p1.join(10000)
  p2.join(10000)
  print("arr", a[0])
  p1.close()
  p2.close()
  a.close()
}
EOF
expect_eq "Array(\"i\",10): 2 proses increment, hasil akhir benar" \
    "arr 400" "$("$CPLUS" "$f7dir/array.cp" 2>&1)"

expect_eq "Value/Array: type code numerik, index, atribut value" \
    "42 43 3 1.5 1.5" \
    "$("$CPLUS" -e 'import "multiprocessing"
let a = multiprocessing.Array("i", 3)
a[0] = 42
a[1] = 43
a[2] = a[0] + 1
let v = multiprocessing.Value("d", 1.5)
print(a[0], a[1], len(a), v.value, v[0])
a.close()
v.close()' 2>&1)"

expect_eq "shared_memory: with, size, read/write" \
    "64 abc" \
    "$("$CPLUS" -e 'import "multiprocessing"
with multiprocessing.shared_memory(64) as shm {
  shm.write(0, "abc")
  print(shm.size, shm.read(0, 3))
}' 2>&1)"

expect_err "Array: type code invalid" "requires type code" 1 \
    "$CPLUS" -e 'import "multiprocessing"
multiprocessing.Array("x", 5)'
expect_err "Value: type code invalid" "requires type code" 1 \
    "$CPLUS" -e 'import "multiprocessing"
multiprocessing.Value("z")'
expect_err "shared_memory: ukuran negatif" "non-negative" 1 \
    "$CPLUS" -e 'import "multiprocessing"
multiprocessing.shared_memory(-1)'
expect_err "Manager: kind tidak dikenal" "requires kind" 1 \
    "$CPLUS" -e 'import "multiprocessing"
multiprocessing.manager_create(0, "bogus")'
rm -rf "$f7dir"

echo "== multiprocessing (stress + audit zombie/fd)"
expect_eq "stress: 200 fork berurutan tanpa bocor fd/zombie" \
    "true true true" \
    "$(timeout 60 "$CPLUS" -e 'import "multiprocessing"
import "fs"
let before = len(fs.list("/proc/self/fd"))
fn noop(i) { return i }
let i = 0
let all = true
while i < 200 {
  let p = multiprocessing.Process(noop, [i])
  p.start()
  if p.join(5000) == false or p.exitcode != 0 { all = false }
  p.close()
  i = i + 1
}
let after = len(fs.list("/proc/self/fd"))
print(all, before == after, len(multiprocessing.active_children()) == 0)' 2>&1)"
expect_eq "stress: 1000 pesan Queue lintas proses" \
    "true 499500 true 0" \
    "$(timeout 30 "$CPLUS" -e 'import "multiprocessing"
fn prod(q) {
  let i = 0
  while i < 1000 { q.put(i); i = i + 1 }
  q.close()
}
let q = multiprocessing.Queue()
let p = multiprocessing.Process(prod, [q])
p.start()
let sum = 0
let n = 0
let ok = true
while n < 1000 {
  let v = q.get(5000)
  if v != n { ok = false }
  sum = sum + v
  n = n + 1
}
let j = p.join(10000)
print(ok, sum, j, p.exitcode)
p.close()
q.close()' 2>&1)"
expect_eq "stress: Pool(16) map 32 item + urutan tetap" \
    "true true 992" \
    "$(timeout 30 "$CPLUS" -e 'import "multiprocessing"
let pool = multiprocessing.Pool(16)
let items = []
let i = 0
while i < 32 { push(items, i); i = i + 1 }
let out = pool.map(fn(x) { return x * 2 }, items)
let sum = 0
for v in out { sum = sum + v }
print(len(out) == 32, out[31] == 62, sum)
pool.close()
pool.join()' 2>&1)"

# ---------- .cpc cache/CLI (Fase 4) ----------
echo "== cpc cache/cli =="
CPC_TMP=$(mktemp -d)
cat > "$CPC_TMP/hello.cp" << 'CP'
print("hello cpc")
CP
# compile + execute
"$CPLUS" compile "$CPC_TMP/hello.cp" -o "$CPC_TMP/hello.cpc"
out=$("$CPLUS" execute "$CPC_TMP/hello.cpc" 2>&1)
[ "$out" = "hello cpc" ] || { echo "GAGAL execute cpc: $out"; exit 1; }
# direct .cpc
out=$("$CPLUS" "$CPC_TMP/hello.cpc" 2>&1)
[ "$out" = "hello cpc" ] || { echo "GAGAL direct cpc: $out"; exit 1; }
# shebang-prefixed cpc (compile menghasilkan shebang + executable otomatis)
head -n 1 "$CPC_TMP/hello.cpc" | grep -q '^#!' || { echo "GAGAL shebang cpc: shebang hilang"; exit 1; }
[ -x "$CPC_TMP/hello.cpc" ] || { echo "GAGAL shebang cpc: file tidak executable"; exit 1; }
out=$("$CPC_TMP/hello.cpc" 2>&1)
[ "$out" = "hello cpc" ] || { echo "GAGAL shebang cpc: $out"; exit 1; }
# execute tanpa source .cp
rm -f "$CPC_TMP/hello.cp"
out=$("$CPLUS" execute "$CPC_TMP/hello.cpc" 2>&1)
[ "$out" = "hello cpc" ] || { echo "GAGAL execute cpc tanpa source: $out"; exit 1; }
# NUL byte dalam source ditolak sebelum parsing (tidak bergantung ekstensi)
expect_err "compile: input .cpc ditolak" "source string cannot contain null bytes" 1 \
    "$CPLUS" compile "$CPC_TMP/hello.cpc" -o "$CPC_TMP/chain.cpc"
[ ! -e "$CPC_TMP/chain.cpc" ] || { echo "GAGAL compile .cpc membuat output"; exit 1; }
printf 'print("ok")\n\000' > "$CPC_TMP/nul.cp"
expect_err "run VM: source NUL ditolak" "source string cannot contain null bytes" 1 \
    "$CPLUS" "$CPC_TMP/nul.cp"
expect_err "run AST: source NUL ditolak" "source string cannot contain null bytes" 1 \
    "$CPLUS" --ast "$CPC_TMP/nul.cp"
expect_err "compile: source NUL ditolak" "source string cannot contain null bytes" 1 \
    "$CPLUS" compile "$CPC_TMP/nul.cp" -o "$CPC_TMP/nul.cpc"
[ ! -e "$CPC_TMP/nul.cpc" ] || { echo "GAGAL compile source NUL membuat output"; exit 1; }
expect_err "check: source NUL ditolak" "source string cannot contain null bytes" 1 \
    "$CPLUS" --check "$CPC_TMP/nul.cp"
nul_stdin_err=$(printf 'print("ok")\n\000' | "$CPLUS" --check-stdin nul-stdin.cp 2>&1 >/dev/null)
nul_stdin_rc=$?
case "$nul_stdin_err" in
    *"source string cannot contain null bytes"*)
        [ "$nul_stdin_rc" -eq 1 ] && ok "check-stdin: source NUL ditolak" \
            || bad "check-stdin: source NUL ditolak" "exit $nul_stdin_rc, diharapkan 1" ;;
    *) bad "check-stdin: source NUL ditolak" "stderr: [$nul_stdin_err]" ;;
esac
mkdir -p "$CPC_TMP/nulmod/modules"
printf 'print("ok")\n\000' > "$CPC_TMP/nulmod/modules/bad.cp"
printf 'import "bad"\n' > "$CPC_TMP/nulmod/main.cp"
expect_err "module: source NUL ditolak" "source string cannot contain null bytes" 1 \
    "$CPLUS" "$CPC_TMP/nulmod/main.cp"
# auto cache (butuh opt-in cache)
CACHE_DIR="$CPC_TMP/cache"
rm -rf "$CACHE_DIR"
cat > "$CPC_TMP/cachetest.cp" << 'CP'
print("v1")
CP
CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$CACHE_DIR" "$CPLUS" --vm "$CPC_TMP/cachetest.cp" >/dev/null 2>&1
[ -n "$(ls "$CACHE_DIR"/*.cpc 2>/dev/null)" ] || { echo "GAGAL cache file tidak dibuat"; exit 1; }
# stale invalidation
sleep 1
cat > "$CPC_TMP/cachetest.cp" << 'CP'
print("v2")
CP
out=$(CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$CACHE_DIR" "$CPLUS" --vm "$CPC_TMP/cachetest.cp" 2>&1)
[ "$out" = "v2" ] || { echo "GAGAL stale cache: $out"; exit 1; }
# corrupt fallback
cp "$CPC_TMP/cachetest.cp" "$CPC_TMP/corrupt.cp"
CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$CACHE_DIR" "$CPLUS" --vm "$CPC_TMP/corrupt.cp" >/dev/null 2>&1
for f in "$CACHE_DIR"/*.cpc; do echo BAD > "$f"; done
out=$(CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$CACHE_DIR" "$CPLUS" --vm "$CPC_TMP/corrupt.cp" 2>&1)
[ "$out" = "v2" ] || { echo "GAGAL corrupt cache fallback: $out"; exit 1; }
# no-cache/check tidak menulis
rm -rf "$CPC_TMP/nocache"
CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$CPC_TMP/nocache" "$CPLUS" --vm --no-cache "$CPC_TMP/corrupt.cp" >/dev/null 2>&1
[ ! -d "$CPC_TMP/nocache" ] || [ -z "$(ls -A "$CPC_TMP/nocache" 2>/dev/null)" ] || { echo "GAGAL --no-cache menulis cache"; exit 1; }
rm -rf "$CPC_TMP/checkcache"
CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$CPC_TMP/checkcache" "$CPLUS" --check "$CPC_TMP/corrupt.cp" >/dev/null 2>&1
[ ! -d "$CPC_TMP/checkcache" ] || [ -z "$(ls -A "$CPC_TMP/checkcache" 2>/dev/null)" ] || { echo "GAGAL --check menulis cache"; exit 1; }
# argc/arg(i)/__FILE__ dari .cpc
cat > "$CPC_TMP/args.cp" << 'CP'
print(argc())
print(arg(0))
print(__FILE__)
CP
"$CPLUS" compile "$CPC_TMP/args.cp" -o "$CPC_TMP/args.cpc"
out=$("$CPLUS" execute "$CPC_TMP/args.cpc" foo bar 2>&1)
printf '%s\n' "$out" | grep -q '^2$' || { echo "GAGAL argc cpc: $out"; exit 1; }
printf '%s\n' "$out" | grep -q '^foo$' || { echo "GAGAL arg cpc: $out"; exit 1; }
printf '%s\n' "$out" | grep -q 'args.cp$' || { echo "GAGAL __FILE__ cpc: $out"; exit 1; }
# cache root independen dari cwd (marker .git)
mkdir -p "$CPC_TMP/proj/sub"
printf 'print("root")\n' > "$CPC_TMP/proj/sub/app.cp"
mkdir -p "$CPC_TMP/proj/.git"
(cd "$CPC_TMP" && CPLUS_NO_CACHE= CPLUS_CACHE_DIR= "$CPLUS" --vm "$CPC_TMP/proj/sub/app.cp" >/dev/null 2>&1)
[ -d "$CPC_TMP/proj/.cpcache/bytecode" ] || { echo "GAGAL cache root independen cwd"; exit 1; }
[ ! -d "$CPC_TMP/.cpcache" ] || { echo "GAGAL cache root pakai cwd"; exit 1; }
# collision nama basename beda direktori
mkdir -p "$CPC_TMP/a" "$CPC_TMP/b"
printf 'print("A")\n' > "$CPC_TMP/a/same.cp"
printf 'print("B")\n' > "$CPC_TMP/b/same.cp"
rm -rf "$CPC_TMP/collcache"
CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$CPC_TMP/collcache" "$CPLUS" --vm "$CPC_TMP/a/same.cp" >/dev/null 2>&1
CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$CPC_TMP/collcache" "$CPLUS" --vm "$CPC_TMP/b/same.cp" >/dev/null 2>&1
outa=$(CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$CPC_TMP/collcache" "$CPLUS" --vm "$CPC_TMP/a/same.cp" 2>&1)
outb=$(CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$CPC_TMP/collcache" "$CPLUS" --vm "$CPC_TMP/b/same.cp" 2>&1)
[ "$outa" = "A" ] || { echo "GAGAL collision A: $outa"; exit 1; }
[ "$outb" = "B" ] || { echo "GAGAL collision B: $outb"; exit 1; }
# pemisahan cache vs artefak -o
rm -rf "$CPC_TMP/collcache"
"$CPLUS" compile "$CPC_TMP/a/same.cp" -o "$CPC_TMP/out.cpc"
[ -f "$CPC_TMP/out.cpc" ] || { echo "GAGAL compile -o tidak menghasilkan file"; exit 1; }
[ ! -d "$CPC_TMP/a/.cpcache" ] || { echo "GAGAL compile -o menulis cache"; exit 1; }
# verifier: versi/build mismatch ditolak
cp "$CPC_TMP/out.cpc" "$CPC_TMP/badver.cpc"
python3 -c "p='$CPC_TMP/badver.cpc'; b=bytearray(open(p,'rb').read()); off=b.find(b'CPC\\0'); b[off+4]=99; open(p,'wb').write(b)"
if "$CPLUS" execute "$CPC_TMP/badver.cpc" >/dev/null 2>&1; then echo "GAGAL versi mismatch harus ditolak"; exit 1; fi
cp "$CPC_TMP/out.cpc" "$CPC_TMP/badbuild.cpc"
python3 -c "p='$CPC_TMP/badbuild.cpc'; b=bytearray(open(p,'rb').read()); off=b.find(b'CPC\\0'); b[off+12]^=0xFF; open(p,'wb').write(b)"
if "$CPLUS" execute "$CPC_TMP/badbuild.cpc" >/dev/null 2>&1; then echo "GAGAL build mismatch harus ditolak"; exit 1; fi
# cache read-only fallback
mkdir -p "$CPC_TMP/ro"
printf 'print("ro")\n' > "$CPC_TMP/ro/app.cp"
mkdir -p "$CPC_TMP/rocache"
chmod 555 "$CPC_TMP/rocache"
out=$(CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$CPC_TMP/rocache" "$CPLUS" --vm "$CPC_TMP/ro/app.cp" 2>&1 || true)
chmod 755 "$CPC_TMP/rocache"
[ "$out" = "ro" ] || { echo "GAGAL read-only cache fallback: $out"; exit 1; }
rm -rf "$CPC_TMP"
echo "  ok    cpc cache/cli"

# ---------- from ... use multi-symbol ----------
echo "== from ... use =="
FROM_TMP=$(mktemp -d)
mkdir -p "$FROM_TMP/modules"
cat > "$FROM_TMP/modules/modul.cp" << 'CP'
fn modul1() { return 1 }
fn modul2() { return 2 }
fn modul3() { return 3 }
CP
cat > "$FROM_TMP/main.cp" << 'CP'
from "modul" use modul1, modul2, modul3
print(modul1())
print(modul2())
print(modul3())
CP
expect_eq "from use: multi-symbol VM" "$(printf '1\n2\n3\n')" "$("$CPLUS" "$FROM_TMP/main.cp" 2>&1)"
expect_eq "from use: multi-symbol AST" "$(printf '1\n2\n3\n')" "$("$CPLUS" --ast "$FROM_TMP/main.cp" 2>&1)"
cat > "$FROM_TMP/alias.cp" << 'CP'
from "modul" use modul1 as a, modul2, modul3 as c
print(a())
print(modul2())
print(c())
CP
expect_eq "from use: alias campuran VM" "$(printf '1\n2\n3\n')" "$("$CPLUS" "$FROM_TMP/alias.cp" 2>&1)"
expect_eq "from use: alias campuran AST" "$(printf '1\n2\n3\n')" "$("$CPLUS" --ast "$FROM_TMP/alias.cp" 2>&1)"
cat > "$FROM_TMP/single.cp" << 'CP'
from "modul" use modul1
print(modul1())
CP
expect_eq "from use: satu simbol VM" "1" "$("$CPLUS" "$FROM_TMP/single.cp" 2>&1)"
expect_eq "from use: satu simbol AST" "1" "$("$CPLUS" --ast "$FROM_TMP/single.cp" 2>&1)"
cat > "$FROM_TMP/missing.cp" << 'CP'
from "modul" use modul1, tidak_ada
CP
expect_err "from use: simbol tidak ada" "has no symbol \"tidak_ada\"" 1 "$CPLUS" "$FROM_TMP/missing.cp"
expect_err "from use: simbol tidak ada AST" "has no symbol \"tidak_ada\"" 1 "$CPLUS" --ast "$FROM_TMP/missing.cp"
cat > "$FROM_TMP/trailing.cp" << 'CP'
from "modul" use modul1,
CP
expect_err "from use: trailing comma" "requires a symbol name" 1 "$CPLUS" --check "$FROM_TMP/trailing.cp"
rm -rf "$FROM_TMP"

# ---------- export modul ----------
echo "== export modul =="
EXPORT_TMP=$(mktemp -d)
mkdir -p "$EXPORT_TMP/modules"
cat > "$EXPORT_TMP/modules/pustaka.cp" << 'CP'
let privat = 7
fn rahasia() { return privat }
export fn publik(x) { return x + rahasia() }
export let nilai = 42
export async fn ambil() { return 99 }
CP
cat > "$EXPORT_TMP/main.cp" << 'CP'
import "pustaka"
from "pustaka" use publik as p, nilai, ambil
print(pustaka.publik(1), pustaka.nilai)
print(p(2), nilai)
print(await ambil())
CP
EXPORT_EXPECTED=$(printf '8 42\n9 42\n99')
expect_eq "export: akses publik VM" "$EXPORT_EXPECTED" "$("$CPLUS" "$EXPORT_TMP/main.cp" 2>&1)"
expect_eq "export: akses publik AST" "$EXPORT_EXPECTED" "$("$CPLUS" --ast "$EXPORT_TMP/main.cp" 2>&1)"
expect_eq "export: --check valid" "" "$("$CPLUS" --check "$EXPORT_TMP/modules/pustaka.cp" 2>&1)"
cat > "$EXPORT_TMP/private_member.cp" << 'CP'
import "pustaka"
print(pustaka.privat)
CP
expect_err "export: member privat VM" "does not export member 'privat'" 1 \
    "$CPLUS" "$EXPORT_TMP/private_member.cp"
expect_err "export: member privat AST" "does not export member 'privat'" 1 \
    "$CPLUS" --ast "$EXPORT_TMP/private_member.cp"
cat > "$EXPORT_TMP/private_symbol.cp" << 'CP'
from "pustaka" use rahasia
CP
expect_err "export: from use simbol privat VM" "does not export symbol \"rahasia\"" 1 \
    "$CPLUS" "$EXPORT_TMP/private_symbol.cp"
expect_err "export: from use simbol privat AST" "does not export symbol \"rahasia\"" 1 \
    "$CPLUS" --ast "$EXPORT_TMP/private_symbol.cp"
cat > "$EXPORT_TMP/private_set.cp" << 'CP'
import "pustaka"
pustaka.privat = 9
CP
expect_err "export: assignment privat VM" "does not export member 'privat'" 1 \
    "$CPLUS" "$EXPORT_TMP/private_set.cp"
expect_err "export: assignment privat AST" "does not export member 'privat'" 1 \
    "$CPLUS" --ast "$EXPORT_TMP/private_set.cp"
cat > "$EXPORT_TMP/public_set.cp" << 'CP'
import "pustaka"
pustaka.nilai = 5
print(pustaka.nilai)
CP
expect_eq "export: assignment publik VM" "5" "$("$CPLUS" "$EXPORT_TMP/public_set.cp" 2>&1)"
expect_eq "export: assignment publik AST" "5" "$("$CPLUS" --ast "$EXPORT_TMP/public_set.cp" 2>&1)"
cat > "$EXPORT_TMP/modules/lama.cp" << 'CP'
fn biasa() { return "ok" }
let nilai_lama = 3
CP
cat > "$EXPORT_TMP/legacy.cp" << 'CP'
import "lama"
from "lama" use biasa, nilai_lama
print(lama.biasa(), lama.nilai_lama, biasa(), nilai_lama)
CP
expect_eq "export: modul tanpa export tetap terbuka VM" "ok 3 ok 3" \
    "$("$CPLUS" "$EXPORT_TMP/legacy.cp" 2>&1)"
expect_eq "export: modul tanpa export tetap terbuka AST" "ok 3 ok 3" \
    "$("$CPLUS" --ast "$EXPORT_TMP/legacy.cp" 2>&1)"
cat > "$EXPORT_TMP/contextual.cp" << 'CP'
export fn f() { return 1 }
let export = 3
export = export + 1
print(export, f())
CP
expect_eq "export: contextual keyword" "4 1" "$("$CPLUS" "$EXPORT_TMP/contextual.cp" 2>&1)"
cat > "$EXPORT_TMP/nested_fn.cp" << 'CP'
fn f() {
  export fn g() { return 1 }
}
CP
expect_err "export: di dalam fungsi ditolak" "export is only allowed at the top level" 1 \
    "$CPLUS" --check "$EXPORT_TMP/nested_fn.cp"
cat > "$EXPORT_TMP/nested_block.cp" << 'CP'
if true {
  export let x = 1
}
CP
expect_err "export: di dalam blok ditolak" "export is only allowed at the top level" 1 \
    "$CPLUS" --check "$EXPORT_TMP/nested_block.cp"
expect_eq "export: cache run pertama" "$EXPORT_EXPECTED" \
    "$(CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$EXPORT_TMP/cache" "$CPLUS" "$EXPORT_TMP/main.cp" 2>&1)"
expect_eq "export: cache run kedua" "$EXPORT_EXPECTED" \
    "$(CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$EXPORT_TMP/cache" "$CPLUS" "$EXPORT_TMP/main.cp" 2>&1)"
expect_err "export: privat tetap ditolak dari cache" "does not export member 'privat'" 1 \
    env CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$EXPORT_TMP/cache" "$CPLUS" "$EXPORT_TMP/private_member.cp"
rm -rf "$EXPORT_TMP"


# ---------- class / OOP ----------
echo "== class / OOP =="
OOP_TMP=$(mktemp -d)
oop_expect_both() {
    oop_name=$1; oop_expected=$2; oop_file=$3
    expect_eq "OOP: $oop_name VM" "$oop_expected" "$("$CPLUS" "$oop_file" 2>&1)"
    expect_eq "OOP: $oop_name AST" "$oop_expected" "$("$CPLUS" --ast "$oop_file" 2>&1)"
}
oop_expect_err_both() {
    oop_name=$1; oop_want=$2; oop_file=$3
    expect_err "OOP: $oop_name VM" "$oop_want" 1 "$CPLUS" "$oop_file"
    expect_err "OOP: $oop_name AST" "$oop_want" 1 "$CPLUS" --ast "$oop_file"
}

cat > "$OOP_TMP/dasar.cp" << 'CP'
class Hewan {
  fn __init__(self, nama, suara = "...") {
    self.nama = nama
    self.suara = suara
  }
  fn bicara(self) { return self.nama + ":" + self.suara }
  fn jumlah(self, a, b = 2) { return a + b }
  async fn tunggu(self, n) { return self.nama + n }
}
let h = Hewan("Ani", suara = "meong")
let f = h.bicara
let u = Hewan.bicara
print(h.bicara(), f(), u(h))
print(h.jumlah(3), h.jumlah(1, b = 10), h.jumlah(b = 4, a = 1))
print(type(h), type(Hewan), type(f))
print(h, Hewan, h.bicara)
print(h == h, h == Hewan("Lain"), Hewan == Hewan)
print(h.nama, h.suara)
h.nama = "Budi"
h.n = 1
h.n += 4
print(h.nama, h.n)
print(await h.tunggu(1))
let ft = h.tunggu
print(await ft(2))
let t = spawn(ft, 3)
print(await t)
print(await Hewan.tunggu(h, 4))
let f2 = h.jumlah
h.jumlah = fn(x) { return x * 100 }
print(h.jumlah(2), f2(5))
CP
OOP_BASIC_EXPECTED=$(printf '%s\n' \
    'Ani:meong Ani:meong Ani:meong' \
    '5 11 5' \
    'Hewan class function' \
    '<instance Hewan> <class Hewan> <bound method Hewan.bicara>' \
    'true false true' \
    'Ani meong' \
    'Budi 5' \
    'Budi1' \
    'Budi2' \
    'Budi3' \
    'Budi4' \
    '200 7')
oop_expect_both "class dasar, method, callback, bound/unbound, async" "$OOP_BASIC_EXPECTED" "$OOP_TMP/dasar.cp"

cat > "$OOP_TMP/warisan.cp" << 'CP'
class Nenek {
  fn __init__(self, nama) { self.nama = nama }
  fn suara(self) { return self.nama + ":nenek" }
  fn info(self) { return "N" }
}
class Ibu extends Nenek {
  fn __init__(self, nama, gelar) {
    super.__init__(nama)
    self.gelar = gelar
  }
  fn suara(self) { return self.nama + ":ibu" }
  fn info(self) { return "I>" + super.info() }
}
class Anak extends Ibu {
  fn suara(self) { return self.nama + ":anak" }
  fn info(self) { return "A>" + super.info() + ":" + "${super.suara()}" }
}
let a = Anak("Sari", "S.Kom")
print(a.nama, a.gelar)
print(a.suara(), a.info())
print(Nenek.suara(a), Ibu.suara(a), Anak.suara(a))
let fs = a.suara
print(fs(), Ibu.suara(a))
class Kosong {}
print(Kosong(), type(Kosong()))
class Turunan extends Nenek {}
let turun = Turunan("Cici")
print(turun.nama, turun.suara(), Turunan.suara(turun))
class P {
  fn __init__(self, a, b = 2) { self.a = a; self.b = b }
}
class Q extends P {
  fn __init__(self, a) { super.__init__(a, b = 9) }
}
let q = Q(1)
print(q.a, q.b)
CP
OOP_INHERIT_EXPECTED=$(printf '%s\n' \
    'Sari S.Kom' \
    'Sari:anak A>I>N:Sari:ibu' \
    'Sari:nenek Sari:ibu Sari:anak' \
    'Sari:anak Sari:ibu' \
    '<instance Kosong> Kosong' \
    'Cici Cici:nenek Cici:nenek' \
    '1 9')
oop_expect_both "inheritance, override, super, unbound owner" "$OOP_INHERIT_EXPECTED" "$OOP_TMP/warisan.cp"

cat > "$OOP_TMP/hook.cp" << 'CP'
class Hooks {
  fn __init__(self) {
    raw_setattr(self, "log", [])
    raw_setattr(self, "v", 1)
  }
  fn __getattr__(self, nama) { return "missing:" + nama }
  fn __setattr__(self, nama, nilai) {
    push(self.log, nama)
    raw_setattr(self, nama, nilai)
  }
  fn __len__(self) { return self.v + 2 }
  fn __getindex__(self, k) {
    if k == "a" { return "huruf" }
    return k + self.v
  }
  fn __setindex__(self, k, v) {
    push(self.log, "set:" + str(k) + "=" + str(v))
    raw_setattr(self, "last", [k, v])
  }
}
class Sub extends Hooks {
  fn __len__(self) { return super.__len__() * 10 }
}
let h = Sub()
h.v = 3
print(h.v, h.log, h.tidak_ada)
print(len(h))
print(h[0], h["a"])
h[1] = 7
print(h.last)
h[1] += 2
print(h.last, h.log)
class Mgr {
  fn __init__(self) { self.events = [] }
  fn __enter__(self) { push(self.events, "enter"); return "nilai" }
  fn __exit__(self, err) {
    if err == nil { push(self.events, "exit-nil") } else { push(self.events, "exit-err") }
  }
}
let m = Mgr()
fn kerja() {
  with m as x {
    print("dalam", x)
    return 9
  }
}
print(kerja(), m.events)
let m2 = Mgr()
try {
  with m2 as x { error("boom") }
} catch e {
  print("caught", len(e) > 0)
}
print(m2.events)
let d = {"__enter__": fn() { return 5 }, "__exit__": fn(e) { print("dict-exit", e) }}
with d as x { print("dict", x) }
CP
OOP_HOOK_EXPECTED=$(printf '%s\n' \
    '3 [v] missing:tidak_ada' \
    '50' \
    '3 huruf' \
    '[1, 7]' \
    '[1, 6] [v, set:1=7, set:1=6]' \
    'dalam nilai' \
    '9 [enter, exit-nil]' \
    'caught true' \
    '[enter, exit-err]' \
    'dict 5' \
    'dict-exit nil')
oop_expect_both "hook protokol instance dan regresi dictionary" "$OOP_HOOK_EXPECTED" "$OOP_TMP/hook.cp"

cat > "$OOP_TMP/kontekstual.cp" << 'CP'
let class = 2
class = class + 1
let extends = 3
let super = 4
let panggil = fn(class) { return class * 2 }
print(class, extends, super, panggil(5), {"class": 6}.class)
CP
oop_expect_both "contextual keyword class/extends/super" "3 3 4 10 6" "$OOP_TMP/kontekstual.cp"

cat > "$OOP_TMP/cleanup.cp" << 'CP'
class Akar {
  fn m(self) { return "akar" }
}
class Anak extends Akar {
  fn m(self) { return super.m() }
  fn gagal(self) { return super.tidak_ada() }
}
class GagalInit {
  fn __init__(self) { error("init gagal") }
}
let a = Anak()
let n = 0
let i = 0
while i < 5 {
  try { a.gagal() } catch e { n += 1 }
  try { a.tidak_ada } catch e { n += 1 }
  try { GagalInit() } catch e { n += 1 }
  i += 1
}
print(n, a.m())
CP
oop_expect_both "cleanup error method/init dan konteks super" "15 akar" "$OOP_TMP/cleanup.cp"

# export class dan cache .cpc
mkdir -p "$OOP_TMP/modules"
cat > "$OOP_TMP/modules/hewan.cp" << 'CP'
let rahasia = 7
fn bantu() { return rahasia }
class Dasar {
  fn __init__(self, n) { self.n = n }
  fn nilai(self) { return self.n + bantu() }
  fn suara(self) { return "..." }
}
export class Kucing extends Dasar {
  fn __init__(self, n) { super.__init__(n) }
  fn suara(self) { return "meong" }
  async fn tunggu(self) { return self.nilai() }
}
export class Anjing extends Dasar {
  fn suara(self) { return "woof" }
}
CP
cat > "$OOP_TMP/main.cp" << 'CP'
import "hewan"
from "hewan" use Kucing as K
let k = K(3)
let a = hewan.Anjing(4)
print(k.suara(), k.nilai(), a.suara(), a.nilai())
print(type(k), type(hewan.Kucing))
print(await k.tunggu())
CP
OOP_EXPORT_EXPECTED=$(printf '%s\n' 'meong 10 woof 11' 'Kucing class' '10')
oop_expect_both "export class dan parent/helper privat" "$OOP_EXPORT_EXPECTED" "$OOP_TMP/main.cp"
expect_eq "OOP: --check export class valid" "" "$("$CPLUS" --check "$OOP_TMP/modules/hewan.cp" 2>&1)"
cat > "$OOP_TMP/private_member.cp" << 'CP'
import "hewan"
print(hewan.Dasar)
CP
oop_expect_err_both "member class privat ditolak" "does not export member 'Dasar'" "$OOP_TMP/private_member.cp"
cat > "$OOP_TMP/private_helper.cp" << 'CP'
import "hewan"
print(hewan.bantu)
CP
oop_expect_err_both "helper privat ditolak" "does not export member 'bantu'" "$OOP_TMP/private_helper.cp"
cat > "$OOP_TMP/private_use.cp" << 'CP'
from "hewan" use Dasar
CP
oop_expect_err_both "from use class privat ditolak" 'does not export symbol "Dasar"' "$OOP_TMP/private_use.cp"
OOP_CACHE="$OOP_TMP/cache"
expect_eq "OOP: export class cache run pertama" "$OOP_EXPORT_EXPECTED" \
    "$(CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$OOP_CACHE" "$CPLUS" "$OOP_TMP/main.cp" 2>&1)"
expect_eq "OOP: export class cache run kedua" "$OOP_EXPORT_EXPECTED" \
    "$(CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$OOP_CACHE" "$CPLUS" "$OOP_TMP/main.cp" 2>&1)"
expect_err "OOP: privat tetap ditolak dari cache" "does not export member 'Dasar'" 1 \
    env CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$OOP_CACHE" "$CPLUS" "$OOP_TMP/private_member.cp"

# compile/execute .cpc dengan class/inheritance/super/async dan versi format
"$CPLUS" compile "$OOP_TMP/dasar.cp" -o "$OOP_TMP/dasar.cpc"
expect_eq "OOP: compile/execute .cpc" "$OOP_BASIC_EXPECTED" \
    "$("$CPLUS" execute "$OOP_TMP/dasar.cpc" 2>&1)"
expect_eq "OOP: format .cpc versi 4" "4" \
    "$(python3 -c "import sys; b=open(sys.argv[1],'rb').read(); o=b.find(b'CPC\\0'); print(int.from_bytes(b[o+4:o+8],'little'))" "$OOP_TMP/dasar.cpc")"
cp "$OOP_TMP/dasar.cpc" "$OOP_TMP/versi2.cpc"
python3 -c "p='$OOP_TMP/versi2.cpc'; b=bytearray(open(p,'rb').read()); o=b.find(b'CPC\\0'); b[o+4]=2; open(p,'wb').write(b)"
expect_err "OOP: .cpc versi 2 ditolak" "unsupported .cpc version" 1 \
    "$CPLUS" execute "$OOP_TMP/versi2.cpc"
OOP_BASIC_CACHE="$OOP_TMP/basic_cache"
rm -rf "$OOP_BASIC_CACHE"
expect_eq "OOP: cache dasar run pertama" "$OOP_BASIC_EXPECTED" \
    "$(CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$OOP_BASIC_CACHE" "$CPLUS" "$OOP_TMP/dasar.cp" 2>&1)"
for oop_cf in "$OOP_BASIC_CACHE"/*.cpc; do
    python3 -c "import sys; p=sys.argv[1]; b=bytearray(open(p,'rb').read()); o=b.find(b'CPC\\0'); b[o+4]=2; open(p,'wb').write(b)" "$oop_cf"
    break
done
expect_eq "OOP: cache versi lama dibangun ulang" "$OOP_BASIC_EXPECTED" \
    "$(CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$OOP_BASIC_CACHE" "$CPLUS" "$OOP_TMP/dasar.cp" 2>&1)"
for oop_cf in "$OOP_BASIC_CACHE"/*.cpc; do
    echo BAD > "$oop_cf"
    break
done
expect_eq "OOP: cache corrupt fallback compile" "$OOP_BASIC_EXPECTED" \
    "$(CPLUS_NO_CACHE= CPLUS_CACHE_DIR="$OOP_BASIC_CACHE" "$CPLUS" "$OOP_TMP/dasar.cp" 2>&1)"

# fitur OOP lanjutan: static, field default, property, hook, operator, isinstance/classof
cat > "$OOP_TMP/lanjut.cp" << 'CP'
class Dasar {
  x = 1
  daftar = [1, {"a": [2]}]
  label = "dasar"
  static versi = 1
  static fn buat(v) { return Dasar(v) }
  static async fn naik() { Dasar.versi = Dasar.versi + 1; return Dasar.versi }
  fn __init__(self, v = 5) { self.v = v }
  fn nilai(self) { return self.v + self.x }
  fn nama(self) { return self.label + ":" + str(self.v) }
  fn __str__(self) { return "Dasar(" + str(self.v) + ")" }
  fn __eq__(self, o) { return self.v == o.v }
  fn __ne__(self, o) { return self.v != o.v }
  fn __hash__(self) { return self.v }
  fn __add__(self, o) { return Dasar(self.v + self.x + o) }
  fn __radd__(self, o) { return Dasar(o + self.v) }
  fn __sub__(self, o) { return self.v - o }
  fn __mul__(self, o) { return self.v * o }
  fn __truediv__(self, o) { return (self.v * 10) / o }
  fn __mod__(self, o) { return self.v % o }
  fn __lt__(self, o) { return self.v < o.v }
  fn __le__(self, o) { return self.v <= o.v }
  fn __gt__(self, o) { return self.v > o.v }
  fn __ge__(self, o) { return self.v >= o.v }
  fn __len__(self) { return self.v }
  fn __iter__(self) { return [self.v, self.v + 1] }
}
let a = Dasar(3)
let b = Dasar(3)
let c = Dasar(7)
print(a, a.nilai(), Dasar.buat(9).nilai())
print(Dasar.versi, await Dasar.naik(), Dasar.versi)
let d = Dasar(4)
print(d.buat(6).nilai(), Dasar(6).nilai())
print(a == b, a != b, a == c)
print((a + 2), (2 + a), c - 2, c * 3, c / 2, c % 4)
print(a < c, a <= b, c > a, c >= b)
print(a in [Dasar(7), Dasar(3)], Dasar(99) in [a])
print(3 in Dasar(3), 4 in Dasar(3), 5 in Dasar(3), contains(Dasar(3), 4))
let st = set([a, b, c])
print(len(st), contains(st, Dasar(3)), contains(st, Dasar(99)))
if Dasar(0) { print("T") } else { print("F") }
if Dasar(2) { print("T") } else { print("F") }
for n in Dasar(4) { print("iter", n) }
class Teks {
  fn __init__(self, v) { self.v = v }
  fn __str__(self) { return "T" + str(self.v) }
}
let tx = Teks(3)
print("x" + tx, "y${tx}", str(tx))
a.daftar[1].a[0] = 9
let a2 = Dasar(8)
print(a.daftar, a2.daftar)
print(type(a), type(Dasar), isinstance(a, Dasar), isinstance(a, Dasar))
class Turunan extends Dasar {
  x = 2
  fn __init__(self, v) { super.__init__(v) }
  fn nilai(self) { return super.nilai() + 100 }
}
let t = Turunan(1)
print(t.x, t.nilai(), isinstance(t, Dasar), isinstance(t, Turunan), isinstance(a, Turunan))
print(classof(a), classof(Dasar), classof(1))
class Suhu {
  _c = 0
  c = property(fn(self) { return self._c }, fn(self, v) { self._c = v })
  f = property(fn(self) { return self._c * 2 })
  fn __str__(self) { return "Suhu(" + str(self._c) + ")" }
}
let s = Suhu()
print(s.c, s.f)
s.c = 5
print(s.c, s.f, s, type(Suhu.f))
class SuhuBaru extends Suhu {
  fn __str__(self) { return "Baru<" + super.__str__() + ">" }
}
let sb = SuhuBaru()
sb.c = 7
print(sb.c, sb)
class HookProp {
  _v = 1
  v = property(fn(self) { return self._v }, fn(self, n) { self._v = n })
  fn __setattr__(self, k, v) {
    if k == "v" { raw_setattr(self, "_v", v + 10) } else { raw_setattr(self, k, v) }
  }
}
let hp = HookProp()
hp.v = 2
print(hp.v, hp._v)
class Atas {
  x = 1
  arr = [1, 2]
}
class Bawah extends Atas {
  x = 2
  arr = [3]
}
let ba = Bawah()
print(ba.x, ba.arr, Atas().x, Atas().arr)
ba.arr[0] = 99
print(Bawah().arr, Atas().arr)
Atas.x = 10
Atas.arr = [4]
print(Atas().x, Bawah().x, Atas().arr, Bawah().arr)
class FieldOverride {
  fn m(self) { return "method" }
}
class ChildAttr extends FieldOverride {
  m = 42
}
print(ChildAttr().m)
class StaticAsync {
  static n = 1
  static async fn inc() { StaticAsync.n = StaticAsync.n + 1; return StaticAsync.n }
}
print(StaticAsync.n, await StaticAsync.inc(), StaticAsync.n)
class Attrib {
  static fn kali(x) { return x * 2 }
}
let at = Attrib()
print(Attrib.kali(3), at.kali(4))
CP
OOP_LANJUT_EXPECTED=$(printf '%s\n' \
    'Dasar(3) 4 10' \
    '1 2 2' \
    '7 7' \
    'true false false' \
    'Dasar(6) Dasar(5) 5 21 35 3' \
    'true true true true' \
    'true false' \
    'true true false true' \
    '2 true false' \
    'F' \
    'T' \
    'iter 4' \
    'iter 5' \
    'xT3 yT3 T3' \
    '[1, {a: [9]}] [1, {a: [2]}]' \
    'Dasar class true true' \
    '2 103 true true false' \
    '<class Dasar> <class Dasar> nil' \
    '0 0' \
    '5 10 Suhu(5) property' \
    '7 Baru<Suhu(7)>' \
    '12 12' \
    '2 [3] 1 [1, 2]' \
    '[3] [1, 2]' \
    '10 2 [4] [3]' \
    '42' \
    '1 2 2' \
    '6 8')
oop_expect_both "static, field default, property, operator, iter, isinstance/classof" "$OOP_LANJUT_EXPECTED" "$OOP_TMP/lanjut.cp"
"$CPLUS" compile "$OOP_TMP/lanjut.cp" -o "$OOP_TMP/lanjut.cpc"
expect_eq "OOP lanjutan: compile/execute .cpc" "$OOP_LANJUT_EXPECTED" \
    "$("$CPLUS" execute "$OOP_TMP/lanjut.cpc" 2>&1)"

cat > "$OOP_TMP/container_hook.cp" << 'CP'
class A {
  fn __init__(self, v) { self.v = v }
  fn __eq__(self, o) {
    if classof(o) != A { return false }
    return self.v == o.v
  }
  fn __hash__(self) { return self.v }
  fn __ne__(self, o) { return not (self == o) }
}
let a1 = A(1)
let a2 = A(2)
let a3 = A(1)
print((a1,) == (a3,), (a1,) == (a2,))
let s = set([a1, a1, a3])
print(len(s), a1 in s, a2 in s)
let sp = set([(a1, a2)])
print(len(sp), (a3, A(2)) in sp, (a1, A(3)) in sp)
class C {
  static = 7
  fn get(self) { return self.static }
}
print(C().static, C().get())
CP
OOP_CONTAINER_EXPECTED=$(printf '%s\n' \
    'true false' \
    '1 true false' \
    '1 true false' \
    '7 7')
oop_expect_both "OOP: equality/hash hook dalam tuple/set dan field bernama static" \
    "$OOP_CONTAINER_EXPECTED" "$OOP_TMP/container_hook.cp"

# parser errors
cat > "$OOP_TMP/err_static_init.cp" << 'CP'
class A {
  static fn __init__(self) {}
}
CP
expect_err "OOP parser: static __init__ ditolak" "method '__init__' cannot be static" 1 \
    "$CPLUS" --check "$OOP_TMP/err_static_init.cp"
cat > "$OOP_TMP/err_dup_member.cp" << 'CP'
class A {
  x = 1
  fn x(self) {}
}
CP
expect_err "OOP parser: duplicate member field/method" "duplicate member 'x' in class 'A'" 1 \
    "$CPLUS" --check "$OOP_TMP/err_dup_member.cp"
cat > "$OOP_TMP/err_static_super.cp" << 'CP'
class P { fn x(self) { return 1 } }
class A extends P {
  static fn m() { return super.x() }
}
CP
expect_err "OOP parser: super di static method" "super can only be used as super.member inside a class method" 1 \
    "$CPLUS" --check "$OOP_TMP/err_static_super.cp"
cat > "$OOP_TMP/err_prop_getter.cp" << 'CP'
class A {
  x = property(1)
}
CP
oop_expect_err_both "property getter bukan callable" "property() requires a callable getter, got number" "$OOP_TMP/err_prop_getter.cp"
cat > "$OOP_TMP/err_prop_setter.cp" << 'CP'
class A {
  x = property(fn(self) { return 1 })
}
let a = A()
a.x = 2
CP
oop_expect_err_both "property tanpa setter" "property 'x' on instance of \"A\" has no setter" "$OOP_TMP/err_prop_setter.cp"
cat > "$OOP_TMP/err_prop_json.cp" << 'CP'
import "json"
class A { x = property(fn(self) { return 1 }) }
json.stringify(A.x)
CP
oop_expect_err_both "JSON menolak property" "json.stringify() cannot serialize value of type property" "$OOP_TMP/err_prop_json.cp"
cat > "$OOP_TMP/err_prop_marshal.cp" << 'CP'
import "multiprocessing"
class A { x = property(fn(self) { return 1 }) }
let q = multiprocessing.Queue()
q.put(A.x)
CP
oop_expect_err_both "multiprocessing menolak property" "cannot marshal value of type property" "$OOP_TMP/err_prop_marshal.cp"
cat > "$OOP_TMP/err_hash_bad.cp" << 'CP'
class A { fn __hash__(self) { return "x" } }
let s = set([A()])
CP
oop_expect_err_both "__hash__ bukan number" "__hash__() must return a number, got string" "$OOP_TMP/err_hash_bad.cp"
cat > "$OOP_TMP/err_str_bad.cp" << 'CP'
class A { fn __str__(self) { return 1 } }
print(A())
CP
oop_expect_err_both "__str__ bukan string" "__str__() must return a string, got number" "$OOP_TMP/err_str_bad.cp"
cat > "$OOP_TMP/err_isinstance_target.cp" << 'CP'
class A {}
isinstance(A(), 1)
CP
oop_expect_err_both "isinstance target bukan class" "isinstance() second argument must be a class, got number" "$OOP_TMP/err_isinstance_target.cp"

# parser errors
cat > "$OOP_TMP/err_nested.cp" << 'CP'
fn f() {
  class A {}
}
CP
expect_err "OOP parser: nested class ditolak" "class declarations are only allowed at the top level" 1 \
    "$CPLUS" --check "$OOP_TMP/err_nested.cp"
cat > "$OOP_TMP/err_export_nested.cp" << 'CP'
if true {
  export class A {}
}
CP
expect_err "OOP parser: export class bersarang ditolak" "export is only allowed at the top level" 1 \
    "$CPLUS" --check "$OOP_TMP/err_export_nested.cp"
cat > "$OOP_TMP/err_self.cp" << 'CP'
class A {
  fn m(x) { return x }
}
CP
expect_err "OOP parser: method tanpa self" "must have 'self' as its first parameter" 1 \
    "$CPLUS" --check "$OOP_TMP/err_self.cp"
cat > "$OOP_TMP/err_dup.cp" << 'CP'
class A {
  fn m(self) {}
  fn m(self) {}
}
CP
expect_err "OOP parser: method duplikat" "duplicate method 'm'" 1 \
    "$CPLUS" --check "$OOP_TMP/err_dup.cp"
cat > "$OOP_TMP/err_async_init.cp" << 'CP'
class A {
  async fn __init__(self) {}
}
CP
expect_err "OOP parser: async __init__ ditolak" "method '__init__' cannot be async" 1 \
    "$CPLUS" --check "$OOP_TMP/err_async_init.cp"
cat > "$OOP_TMP/err_body.cp" << 'CP'
class A {
  let x = 1
}
CP
expect_err "OOP parser: body class invalid" "class body may only contain fn, async fn, or field declarations" 1 \
    "$CPLUS" --check "$OOP_TMP/err_body.cp"
cat > "$OOP_TMP/err_super_out.cp" << 'CP'
let super = {"x": 1}
print(super.x)
CP
expect_err "OOP parser: super.member di luar method" "super can only be used as super.member inside a class method" 1 \
    "$CPLUS" --check "$OOP_TMP/err_super_out.cp"
cat > "$OOP_TMP/err_super_bare.cp" << 'CP'
class A {
  fn m(self) { return super }
}
CP
expect_err "OOP parser: bare super dalam method" "super can only be used as super.member inside a class method" 1 \
    "$CPLUS" --check "$OOP_TMP/err_super_bare.cp"
cat > "$OOP_TMP/err_super_nested.cp" << 'CP'
class A {
  fn m(self) { let f = fn() { return super.x() } }
}
CP
expect_err "OOP parser: super di nested function" "super can only be used as super.member inside a class method" 1 \
    "$CPLUS" --check "$OOP_TMP/err_super_nested.cp"
cat > "$OOP_TMP/err_super_nested_default.cp" << 'CP'
class P { fn x(self) { return 1 } }
class A extends P {
  fn m(self) { let f = fn(v = super.x()) { return v } }
}
CP
expect_err "OOP parser: super di default nested function" "super can only be used as super.member inside a class method" 1 \
    "$CPLUS" --check "$OOP_TMP/err_super_nested_default.cp"
cat > "$OOP_TMP/err_super_nested_interp.cp" << 'CP'
class A {
  fn m(self) { let f = fn() { return "${super.x()}" } }
}
CP
expect_err "OOP parser: super interpolasi nested" "super can only be used as super.member inside a class method" 1 \
    "$CPLUS" --check "$OOP_TMP/err_super_nested_interp.cp"
cat > "$OOP_TMP/err_extends.cp" << 'CP'
class A extends 1 {}
CP
expect_err "OOP parser: extends bukan identifier/path" "extends requires a class name" 1 \
    "$CPLUS" --check "$OOP_TMP/err_extends.cp"
cat > "$OOP_TMP/err_body_missing.cp" << 'CP'
class A
CP
expect_err "OOP parser: class tanpa body" "class requires a '{ ... }' body" 1 \
    "$CPLUS" --check "$OOP_TMP/err_body_missing.cp"

# runtime errors
cat > "$OOP_TMP/err_missing.cp" << 'CP'
class A {}
print(A().x)
CP
oop_expect_err_both "missing member instance" 'instance of "A" has no member "x"' "$OOP_TMP/err_missing.cp"
cat > "$OOP_TMP/err_class_member.cp" << 'CP'
class A {}
print(A.x)
CP
oop_expect_err_both "missing member class" 'class "A" has no member "x"' "$OOP_TMP/err_class_member.cp"
cat > "$OOP_TMP/err_init_return.cp" << 'CP'
class A {
  fn __init__(self) { return 5 }
}
A()
CP
oop_expect_err_both "__init__ return non-nil" "__init__() must return nil" "$OOP_TMP/err_init_return.cp"
cat > "$OOP_TMP/err_parent.cp" << 'CP'
let x = 1
class A extends x {}
CP
oop_expect_err_both "parent bukan class" "class 'A' can only extend another class, got number" "$OOP_TMP/err_parent.cp"
cat > "$OOP_TMP/err_no_init.cp" << 'CP'
class A {}
A(1)
CP
oop_expect_err_both "tanpa __init__ menolak argumen" 'class "A" takes no arguments, got 1' "$OOP_TMP/err_no_init.cp"
cat > "$OOP_TMP/err_super_missing.cp" << 'CP'
class A {}
class B extends A {
  fn m(self) { return super.tidak_ada() }
}
B().m()
CP
oop_expect_err_both "super member tidak ada" "super in class \"B\" has no member 'tidak_ada'" "$OOP_TMP/err_super_missing.cp"
cat > "$OOP_TMP/err_init_arity.cp" << 'CP'
class A {
  fn __init__(self, x) {}
}
A()
CP
oop_expect_err_both "constructor arity" "function expects 2 argument(s), got 1" "$OOP_TMP/err_init_arity.cp"
cat > "$OOP_TMP/err_init_kw.cp" << 'CP'
class A {
  fn __init__(self, x) {}
}
A(y = 1)
CP
oop_expect_err_both "constructor keyword tidak dikenal" "unexpected keyword argument 'y'" "$OOP_TMP/err_init_kw.cp"
cat > "$OOP_TMP/err_unhashable_inst.cp" << 'CP'
class A {}
let s = set([A()])
CP
oop_expect_err_both "instance unhashable" "set() elements must be hashable, got A" "$OOP_TMP/err_unhashable_inst.cp"
cat > "$OOP_TMP/err_unhashable_cls.cp" << 'CP'
class A {}
let s = set([A])
CP
oop_expect_err_both "class unhashable" "set() elements must be hashable, got class" "$OOP_TMP/err_unhashable_cls.cp"
cat > "$OOP_TMP/err_len_missing.cp" << 'CP'
class A {}
len(A())
CP
oop_expect_err_both "len tanpa hook" 'instance of "A" has no __len__ method' "$OOP_TMP/err_len_missing.cp"
cat > "$OOP_TMP/err_len_bad.cp" << 'CP'
class A {
  fn __len__(self) { return "x" }
}
len(A())
CP
oop_expect_err_both "len hook bukan number" "__len__() must return a number" "$OOP_TMP/err_len_bad.cp"
cat > "$OOP_TMP/err_idx_missing.cp" << 'CP'
class A {}
A()[0]
CP
oop_expect_err_both "index tanpa hook" 'instance of "A" has no __getindex__ method' "$OOP_TMP/err_idx_missing.cp"
cat > "$OOP_TMP/err_setidx_missing.cp" << 'CP'
class A {}
let a = A()
a[0] = 1
CP
oop_expect_err_both "setindex tanpa hook" 'instance of "A" has no __setindex__ method' "$OOP_TMP/err_setidx_missing.cp"
cat > "$OOP_TMP/err_with_enter.cp" << 'CP'
class A {
  fn __exit__(self, e) {}
}
with A() as x {}
CP
oop_expect_err_both "with tanpa __enter__" 'instance of "A" has no __enter__ method' "$OOP_TMP/err_with_enter.cp"
cat > "$OOP_TMP/err_with_exit.cp" << 'CP'
class A {
  fn __enter__(self) { return 1 }
}
with A() as x {}
CP
oop_expect_err_both "with tanpa __exit__" 'instance of "A" has no __exit__ method' "$OOP_TMP/err_with_exit.cp"
cat > "$OOP_TMP/err_raw.cp" << 'CP'
raw_setattr(1, "x", 2)
CP
oop_expect_err_both "raw_setattr non-instance" "raw_setattr() requires an instance as first argument, got number" "$OOP_TMP/err_raw.cp"
cat > "$OOP_TMP/err_json.cp" << 'CP'
import "json"
class A {}
json.write("/tmp/cplus-oop-json.json", A())
CP
oop_expect_err_both "JSON menolak instance" "json.write() cannot serialize value of type instance" "$OOP_TMP/err_json.cp"
cat > "$OOP_TMP/err_marshal.cp" << 'CP'
import "multiprocessing"
class A {}
let q = multiprocessing.Queue()
q.put(A())
CP
oop_expect_err_both "multiprocessing menolak instance" "cannot marshal value of type instance" "$OOP_TMP/err_marshal.cp"

cat > "$OOP_TMP/callback_native.cp" << 'CP'
import "threading"
import "argparse"
class Worker {
  fn __init__(self, n) { self.n = n }
  async fn work(self, delta) { self.n = self.n + delta }
  fn formatter(self, p) { return "HELP-" + str(self.n) }
}
let w = Worker(2)
let t = threading.thread_new(w.work, [5])
threading.thread_start(t)
print(threading.thread_join(t, 1000), threading.thread_error(t), w.n)
let p = argparse.create()
argparse.set_help(p, w.formatter)
argparse.usage(p)
CP
oop_expect_both "bound method callback threading/argparse" "$(printf 'true nil 7\nHELP-7')" "$OOP_TMP/callback_native.cp"
cat > "$OOP_TMP/err_marshal_class.cp" << 'CP'
import "multiprocessing"
class A { fn m(self) {} }
let q = multiprocessing.Queue()
q.put(A)
CP
oop_expect_err_both "multiprocessing menolak class" "cannot marshal value of type class" "$OOP_TMP/err_marshal_class.cp"
cat > "$OOP_TMP/err_marshal_bound.cp" << 'CP'
import "multiprocessing"
class A { fn m(self) {} }
let q = multiprocessing.Queue()
q.put(A().m)
CP
oop_expect_err_both "multiprocessing menolak bound method" "cannot marshal value of type bound method" "$OOP_TMP/err_marshal_bound.cp"

rm -rf "$OOP_TMP" /tmp/cplus-oop-json.json

# ---------- registry requires_cplus / dependencies ----------
echo "== registry requires/dependencies =="
REG_TMP=$(mktemp -d)
mkdir -p "$REG_TMP/modules/fake" "$REG_TMP/modules/depmod" \
         "$REG_TMP/modules/withmods" "$REG_TMP/modules/topmod"
cat > "$REG_TMP/modules/fake/fake.cp" << 'CP'
fn hello() { return "ok" }
CP
cat > "$REG_TMP/modules/depmod/depmod.cp" << 'CP'
fn dep() { return "dep" }
CP
cat > "$REG_TMP/modules/withmods/withmods.cp" << 'CP'
fn parent() { return "parent" }
CP
cat > "$REG_TMP/modules/topmod/topmod.cp" << 'CP'
fn top() { return "top" }
CP
git -C "$REG_TMP" init -q
git -C "$REG_TMP" config user.email test@example.com
git -C "$REG_TMP" config user.name Test
git -C "$REG_TMP" add modules
git -C "$REG_TMP" commit -qm init
REG_COMMIT=$(git -C "$REG_TMP" rev-parse HEAD)
cat > "$REG_TMP/index.json" << JSON
{
  "schema_version": 2,
  "modules": {
    "neednew": {
      "git": "https://github.com/test/fake.git",
      "version": "1.0.0",
      "commit": "$REG_COMMIT",
      "entry": "modules/fake/fake.cp",
      "requires_cplus": ">=99.0.0"
    },
    "needold": {
      "git": "https://github.com/test/fake.git",
      "version": "1.0.0",
      "commit": "$REG_COMMIT",
      "entry": "modules/fake/fake.cp",
      "requires_cplus": ">=2.0.0"
    },
    "needdep": {
      "git": "https://github.com/test/fake.git",
      "version": "1.0.0",
      "commit": "$REG_COMMIT",
      "entry": "modules/fake/fake.cp",
      "dependencies": {"somedep": ">=1.0.0"}
    },
    "badrange": {
      "git": "https://github.com/test/fake.git",
      "version": "1.0.0",
      "commit": "$REG_COMMIT",
      "entry": "modules/fake/fake.cp",
      "requires_cplus": ">=2.0.0 <1.0.0"
    },
    "depmod": {
      "git": "https://github.com/test/fake.git",
      "version": "0.2.0",
      "commit": "$REG_COMMIT",
      "entry": "modules/depmod/depmod.cp",
      "description": "Modul dependency"
    },
    "withmods": {
      "git": "https://github.com/test/fake.git",
      "version": "1.0.0",
      "commit": "$REG_COMMIT",
      "entry": "modules/withmods/withmods.cp",
      "requires_cplus": ">=2.1.0",
      "dependencies": {"depmod": ">=0.2.0"},
      "description": "Modul dengan dependency"
    },
    "topmod": {
      "git": "https://github.com/test/fake.git",
      "version": "1.0.0",
      "commit": "$REG_COMMIT",
      "entry": "modules/topmod/topmod.cp",
      "dependencies": {"withmods": ">=1.0.0"}
    },
    "needhigh": {
      "git": "https://github.com/test/fake.git",
      "version": "1.0.0",
      "commit": "$REG_COMMIT",
      "entry": "modules/fake/fake.cp",
      "dependencies": {"depmod": ">=9.0.0"}
    },
    "cyclea": {
      "git": "https://github.com/test/fake.git",
      "version": "1.0.0",
      "commit": "$REG_COMMIT",
      "entry": "modules/fake/fake.cp",
      "dependencies": {"cycleb": ">=1.0.0"}
    },
    "cycleb": {
      "git": "https://github.com/test/fake.git",
      "version": "1.0.0",
      "commit": "$REG_COMMIT",
      "entry": "modules/fake/fake.cp",
      "dependencies": {"cyclea": ">=1.0.0"}
    },
    "badparent": {
      "git": "https://github.com/test/fake.git",
      "version": "1.0.0",
      "commit": "$REG_COMMIT",
      "entry": "modules/missing/missing.cp",
      "dependencies": {"depmod": ">=0.2.0"}
    }
  }
}
JSON
git -C "$REG_TMP" add index.json
git -C "$REG_TMP" commit -qm index

REG_HOME=$(mktemp -d)
mkdir -p "$REG_HOME/.local/share/cplus/modules"
# manifest kosong
# no manifest file

expect_err "install requires_cplus too new" "requires C+ >=99.0.0" 1 \
    env HOME="$REG_HOME" CPLUS_REGISTRY_URL="file://$REG_TMP" "$CPLUS" install neednew

expect_err "install --no-deps missing dependency" "requires dependency 'somedep' >=1.0.0, but it is not installed" 1 \
    env HOME="$REG_HOME" CPLUS_REGISTRY_URL="file://$REG_TMP" "$CPLUS" install --no-deps needdep
expect_err "install missing dependency tidak ada di registry" \
    "requires dependency 'somedep', but the registry has no valid entry for it" 1 \
    env HOME="$REG_HOME" CPLUS_REGISTRY_URL="file://$REG_TMP" "$CPLUS" install needdep

expect_err "install requires_cplus unsatisfied range" "requires C+ >=2.0.0 <1.0.0" 1 \
    env HOME="$REG_HOME" CPLUS_REGISTRY_URL="file://$REG_TMP" "$CPLUS" install badrange

# dependency terpasang tapi versi tidak cocok
cat > "$REG_HOME/.local/share/cplus/modules/somedep.cp" << 'CP'
fn x() { return 1 }
CP
printf 'CPLUS-MODULES\t1\nsomedep\t0.1.0\t%s\t0000000000000000\n' "$REG_COMMIT" > "$REG_HOME/.local/share/cplus/modules/.cplus-manifest"
mismatch_out=$(env HOME="$REG_HOME" CPLUS_REGISTRY_URL="file://$REG_TMP" "$CPLUS" install needdep 2>&1); mismatch_code=$?
case "$mismatch_out" in
    *"requires dependency 'somedep' >=1.0.0, but installed version is 0.1.0"*"Run 'cplus update somedep' to update it."*)
        if [ "$mismatch_code" -eq 1 ]; then
            ok "install dependency version mismatch + saran update"
        else
            bad "install dependency version mismatch + saran update" "exit $mismatch_code"
        fi ;;
    *) bad "install dependency version mismatch + saran update" "$mismatch_out" ;;
esac

# dependency terpasang dan cocok: check lolos, lalu gagal di fetch (URL modul palsu)
printf 'CPLUS-MODULES\t1\nsomedep\t1.2.0\t%s\t0000000000000000\n' "$REG_COMMIT" > "$REG_HOME/.local/share/cplus/modules/.cplus-manifest"
dep_ok_out=$(env HOME="$REG_HOME" CPLUS_REGISTRY_URL="file://$REG_TMP" "$CPLUS" install needdep 2>&1 || true)
case "$dep_ok_out" in
    *"requires dependency"*) bad "install dependency satisfied passes requires check" "$dep_ok_out" ;;
    *"could not clone repository for module 'needdep'"*) ok "install dependency satisfied passes requires check" ;;
    *) bad "install dependency satisfied passes requires check" "$dep_ok_out" ;;
esac

# requires_cplus satisfied (current >=2.0.0): check lolos, lalu gagal di fetch
REG_HOME2=$(mktemp -d)
mkdir -p "$REG_HOME2/.local/share/cplus/modules"
# no manifest file (missing is ok)
req_ok_out=$(env HOME="$REG_HOME2" CPLUS_REGISTRY_URL="file://$REG_TMP" "$CPLUS" install needold 2>&1 || true)
case "$req_ok_out" in
    *"requires C+"*) bad "install requires_cplus satisfied passes requires check" "$req_ok_out" ;;
    *"could not clone repository for module 'needold'"*) ok "install requires_cplus satisfied passes requires check" ;;
    *) bad "install requires_cplus satisfied passes requires check" "$req_ok_out" ;;
esac

# Auto-install dependency transitif dari registry lokal + show metadata v4.
REG_AUTO_HOME=$(mktemp -d)
git config --file "$REG_AUTO_HOME/.gitconfig" \
    url."file://$REG_TMP".insteadOf "https://github.com/test/fake.git"
auto_out=$(env HOME="$REG_AUTO_HOME" CPLUS_REGISTRY_URL="file://$REG_TMP" \
    "$CPLUS" install topmod 2>&1); auto_code=$?
case "$auto_out" in
    *"Installing dependency withmods (required by topmod@1.0.0)"*"Installing dependency depmod (required by withmods@1.0.0)"*"Installed depmod@0.2.0"*"Installed withmods@1.0.0"*"Installed topmod@1.0.0"*)
        if [ "$auto_code" -eq 0 ] &&
           [ -f "$REG_AUTO_HOME/.local/share/cplus/modules/depmod.cp" ] &&
           [ -f "$REG_AUTO_HOME/.local/share/cplus/modules/withmods.cp" ] &&
           [ -f "$REG_AUTO_HOME/.local/share/cplus/modules/topmod.cp" ]; then
            ok "install auto-install dependency transitif"
        else
            bad "install auto-install dependency transitif" "exit $auto_code files kurang: $auto_out"
        fi ;;
    *) bad "install auto-install dependency transitif" "$auto_out" ;;
esac
expect_eq "manifest v4 setelah install requires/dependencies" "CPLUS-MODULES	4" \
    "$(head -1 "$REG_AUTO_HOME/.local/share/cplus/modules/.cplus-manifest")"
auto_show=$(env -i HOME="$REG_AUTO_HOME" PATH=/nonexistent "$CPLUS" show withmods)
case "$auto_show" in
    *"Requires-Cplus: >=2.1.0"*"Dependencies: depmod >=0.2.0"*)
        ok "show menampilkan requires_cplus dan dependencies" ;;
    *) bad "show menampilkan requires_cplus dan dependencies" "$auto_show" ;;
esac

# --no-deps menolak dependency yang belum terpasang.
REG_NODEPS_HOME=$(mktemp -d)
expect_err "install --no-deps menolak dependency hilang" \
    "requires dependency 'depmod' >=0.2.0, but it is not installed" 1 \
    env HOME="$REG_NODEPS_HOME" CPLUS_REGISTRY_URL="file://$REG_TMP" \
        "$CPLUS" install --no-deps withmods
if [ ! -e "$REG_NODEPS_HOME/.local/share/cplus/modules/withmods.cp" ] &&
   [ ! -e "$REG_NODEPS_HOME/.local/share/cplus/modules/depmod.cp" ]; then
    ok "install --no-deps tidak memasang modul/dependency"
else
    bad "install --no-deps tidak memasang modul/dependency" "file terpasang"
fi

# Versi dependency dari registry tidak memenuhi constraint parent.
REG_MISMATCH_HOME=$(mktemp -d)
expect_err "install auto dependency versi registry tidak cocok" \
    "requires dependency 'depmod' >=9.0.0, but the registry provides version 0.2.0" 1 \
    env HOME="$REG_MISMATCH_HOME" CPLUS_REGISTRY_URL="file://$REG_TMP" \
        "$CPLUS" install needhigh
if [ ! -e "$REG_MISMATCH_HOME/.local/share/cplus/modules/depmod.cp" ]; then
    ok "auto dependency mismatch tidak memasang apa pun"
else
    bad "auto dependency mismatch tidak memasang apa pun" "depmod terpasang"
fi

# Siklus dependency ditolak dengan pesan jelas.
REG_CYCLE_HOME=$(mktemp -d)
expect_err "install mendeteksi dependency cycle" "dependency cycle detected" 1 \
    env HOME="$REG_CYCLE_HOME" CPLUS_REGISTRY_URL="file://$REG_TMP" \
        "$CPLUS" install cyclea
if [ ! -e "$REG_CYCLE_HOME/.local/share/cplus/modules/cyclea.cp" ] &&
   [ ! -e "$REG_CYCLE_HOME/.local/share/cplus/modules/cycleb.cp" ]; then
    ok "dependency cycle tidak memasang modul"
else
    bad "dependency cycle tidak memasang modul" "modul cycle terpasang"
fi

# Dependency berhasil dipasang tetapi parent gagal: parent tidak boleh tertinggal.
REG_PARENT_FAIL_HOME=$(mktemp -d)
git config --file "$REG_PARENT_FAIL_HOME/.gitconfig" \
    url."file://$REG_TMP".insteadOf "https://github.com/test/fake.git"
expect_err "install gagal setelah dependency terpasang" \
    "module entry 'modules/missing/missing.cp' is not a regular file" 1 \
    env HOME="$REG_PARENT_FAIL_HOME" CPLUS_REGISTRY_URL="file://$REG_TMP" \
        "$CPLUS" install badparent
if [ -f "$REG_PARENT_FAIL_HOME/.local/share/cplus/modules/depmod.cp" ] &&
   [ ! -e "$REG_PARENT_FAIL_HOME/.local/share/cplus/modules/badparent.cp" ] &&
   ! grep -q '^badparent' "$REG_PARENT_FAIL_HOME/.local/share/cplus/modules/.cplus-manifest"; then
    ok "parent gagal tidak tertinggal di manifest"
else
    bad "parent gagal tidak tertinggal di manifest" "$(cat "$REG_PARENT_FAIL_HOME/.local/share/cplus/modules/.cplus-manifest" 2>/dev/null)"
fi

rm -rf "$REG_TMP" "$REG_HOME" "$REG_HOME2" "$REG_AUTO_HOME" \
       "$REG_NODEPS_HOME" "$REG_MISMATCH_HOME" "$REG_CYCLE_HOME" \
       "$REG_PARENT_FAIL_HOME"

# ---------- paket external cptorch (mock/fault worker, tanpa PyTorch) ----------
echo "== modul cptorch (external) =="
if ! command -v python3 >/dev/null 2>&1; then
    echo "  skip  cptorch (python3 tidak ada)"
else
    CPT_TMP=$(mktemp -d)
    mkdir -p "$CPT_TMP/repo/pkg/cptorch"
    cp tests/fixtures/cptorch/package/__init__.cp "$CPT_TMP/repo/pkg/cptorch/__init__.cp"
    cp tests/fixtures/cptorch/package/worker.py "$CPT_TMP/repo/pkg/cptorch/worker.py"
    cp tests/fixtures/cptorch/package/README.md "$CPT_TMP/repo/pkg/cptorch/README.md"
    git -C "$CPT_TMP/repo" init -q
    git -C "$CPT_TMP/repo" config user.email test@example.com
    git -C "$CPT_TMP/repo" config user.name Test
    git -C "$CPT_TMP/repo" add pkg/cptorch
    git -C "$CPT_TMP/repo" commit -qm pkg
    CPT_SHA=$(git -C "$CPT_TMP/repo" rev-parse HEAD)
    cat > "$CPT_TMP/repo/index.json" << JSON
{
  "schema_version": 2,
  "modules": {
    "cptorch": {
      "git": "https://github.com/RydzzKen/cplus-registry.git",
      "version": "0.1.0",
      "commit": "$CPT_SHA",
      "entry": "pkg/cptorch/__init__.cp",
      "files": ["__init__.cp", "worker.py", "README.md"],
      "requires_cplus": ">=2.1.0",
      "description": "Tensor dan inference lewat worker eksternal"
    }
  }
}
JSON
    git -C "$CPT_TMP/repo" add index.json
    git -C "$CPT_TMP/repo" commit -qm index

    CPT_HOME=$(mktemp -d)
    env HOME="$CPT_HOME" git config --global \
        url."file://$CPT_TMP/repo".insteadOf "https://github.com/RydzzKen/cplus-registry.git"
    cpt_install_out=$(env HOME="$CPT_HOME" CPLUS_REGISTRY_URL="file://$CPT_TMP/repo" \
        "$CPLUS" install cptorch 2>&1)
    case "$cpt_install_out" in
        *"Installed cptorch@0.1.0"*) ok "cptorch install dari registry" ;;
        *) bad "cptorch install dari registry" "output=[$cpt_install_out]" ;;
    esac
    if [ -f "$CPT_HOME/.local/share/cplus/modules/cptorch/__init__.cp" ] &&
       [ -f "$CPT_HOME/.local/share/cplus/modules/cptorch/worker.py" ] &&
       [ -f "$CPT_HOME/.local/share/cplus/modules/cptorch/README.md" ]; then
        ok "cptorch memasang file paket"
    else
        bad "cptorch memasang file paket" "file paket tidak lengkap"
    fi

    MOCK="$PWD/tests/fixtures/cptorch/mock_worker.py"
    FAULT="$PWD/tests/fixtures/cptorch/fault_worker.py"
    cat > "$CPT_TMP/tensor.cp" << CP
import "cptorch"
let opts = {"worker": "$MOCK", "handshake_timeout_ms": 5000, "request_timeout_ms": 5000, "shutdown_timeout_ms": 2000}
print("version", cptorch.version())
print("start", cptorch.start(opts))
let d = cptorch.doctor()
print("doctor", d["backend"], d["available"], d["torch"], d["cuda"], type(d["message"]) == "string")
let x = cptorch.tensor([[1.0, 2.0], [3.0, 4.0]], {"dtype": "float32"})
print("meta", type(x) == "dictionary", x["kind"], cptorch.shape(x), cptorch.dtype(x), cptorch.device(x))
let row = cptorch.tolist(x)
print("tolist", row[0][0], row[0][1], row[1][0], row[1][1])
let y = cptorch.tensor([[10.0, 20.0], [30.0, 40.0]])
let s = cptorch.add(x, y)
let dif = cptorch.sub(x, y)
let prod = cptorch.mul(x, y)
print("arith", cptorch.tolist(s)[0][0], cptorch.tolist(dif)[1][1], cptorch.tolist(prod)[0][1])
let mm = cptorch.matmul(x, y)
print("matmul", cptorch.tolist(mm)[0][0], cptorch.tolist(mm)[0][1], cptorch.tolist(mm)[1][0], cptorch.tolist(mm)[1][1])
let neg = cptorch.tensor([-2.0, 0.0, 3.0])
let rl = cptorch.relu(neg)
print("relu", cptorch.tolist(rl)[0], cptorch.tolist(rl)[1], cptorch.tolist(rl)[2])
let sm = cptorch.softmax(cptorch.tensor([1.0, 1.0]))
let smd = cptorch.softmax(cptorch.tensor([1.0, 1.0]), {"dim": 0})
print("softmax", cptorch.tolist(sm)[0], cptorch.tolist(smd)[1])
let rs = cptorch.reshape(x, [4])
print("reshape", cptorch.shape(rs)[0], cptorch.tolist(rs)[3])
let ones = cptorch.ones([2, 2], {"dtype": "float64"})
let zeros = cptorch.zeros([2, 2], {"dtype": "float64"})
print("ones", cptorch.dtype(ones), cptorch.tolist(ones)[1][1], cptorch.tolist(zeros)[0][0])
let ib = cptorch.tensor([1, 2], {"dtype": "int64"})
let bl = cptorch.tensor([true, false], {"dtype": "bool"})
print("types", cptorch.dtype(ib), cptorch.tolist(ib)[1], cptorch.dtype(bl), cptorch.tolist(bl)[1])
let model = cptorch.load_model("model.mock", {"format": "mock"})
let md_out = cptorch.forward(model, x)
print("model", model["kind"], len(cptorch.shape(model)), cptorch.dtype(model), cptorch.device(model), cptorch.tolist(md_out)[0][1])
let a = cptorch.tensor([1.0, 2.0])
let b = cptorch.tensor([1.0])
let mismatch = ""
try { cptorch.add(a, b) } catch e { mismatch = str(e) }
print("shape_error", "ShapeMismatch" in mismatch)
let bad_dtype = ""
try { cptorch.tensor([1.0], {"dtype": "float16"}) } catch e { bad_dtype = str(e) }
print("dtype_error", "UnsupportedDtype" in bad_dtype)
let notfound = ""
try { cptorch.load_model("notfound.mock", {"format": "mock"}) } catch e { notfound = str(e) }
print("model_notfound", "ModelNotFound" in notfound)
let unsafe = ""
try { cptorch.load_model("model.pkl") } catch e { unsafe = str(e) }
print("model_unsafe", "UnsafeModelFormat" in unsafe)
print("close", cptorch.close(model), cptorch.close(x))
let stale = ""
try { cptorch.tolist(x) } catch e { stale = str(e) }
print("stale_error", "UnknownHandle" in stale)
print("shutdown", cptorch.shutdown())
print("shutdown_again", cptorch.shutdown())
print("restart", cptorch.start(opts))
print("restart_shutdown", cptorch.shutdown())
CP
    cpt_expected='version 0.1.0
start true
doctor mock true nil false true
meta true tensor [2, 2] float32 cpu
tolist 1 2 3 4
arith 11 -36 40
matmul 70 100 150 220
relu 0 0 3
softmax 0.5 0.5
reshape 4 4
ones float64 1 0
types int64 2 bool false
model model 0 model cpu 2
shape_error true
dtype_error true
model_notfound true
model_unsafe true
close true true
stale_error true
shutdown true
shutdown_again true
restart true
restart_shutdown true'
    cpt_vm=$(env HOME="$CPT_HOME" "$CPLUS" "$CPT_TMP/tensor.cp" 2>&1)
    expect_eq "cptorch tensor dasar VM" "$cpt_expected" "$cpt_vm"
    cpt_ast=$(env HOME="$CPT_HOME" "$CPLUS" --ast "$CPT_TMP/tensor.cp" 2>&1)
    expect_eq "cptorch tensor dasar AST" "$cpt_expected" "$cpt_ast"

    cat > "$CPT_TMP/real.cp" << 'CP'
import "cptorch"
let d = cptorch.doctor()
print("doctor_fields", type(d["python"]) == "string", type(d["torch"]) == "string" or d["torch"] == nil, type(d["cuda"]) == "boolean", type(d["message"]) == "string", len(d["message"]) > 0)
print("available_kind", type(d["available"]) == "boolean")
let ok = true
if d["available"] {
  let t = cptorch.tensor([1.0, 2.0])
  if cptorch.tolist(t)[0] != 1.0 { ok = false }
  cptorch.close(t)
} else {
  let caught = ""
  try { cptorch.tensor([1.0, 2.0]) } catch e { caught = str(e) }
  if not ("BackendUnavailable" in caught) { ok = false }
}
print("behavior", ok)
print("shutdown", cptorch.shutdown())
CP
    cpt_real_expected='doctor_fields true true true true true
available_kind true
behavior true
shutdown true'
    cpt_real=$(env HOME="$CPT_HOME" "$CPLUS" "$CPT_TMP/real.cp" 2>&1)
    expect_eq "cptorch worker asli doctor/tanpa torch" "$cpt_real_expected" "$cpt_real"

    cat > "$CPT_TMP/fault.cp" << 'CP'
import "cptorch"
let mode = arg(0)
let worker = arg(1)
let opts = {"worker": worker, "handshake_timeout_ms": 350, "request_timeout_ms": 250, "shutdown_timeout_ms": 250}
let err = ""
if mode == "ok" {
  cptorch.start(opts)
  print("started")
} else if mode == "crash_start" or mode == "hang_start" {
  try { cptorch.start(opts) } catch e { err = str(e) }
  print(err)
} else if mode == "hang_shutdown" {
  cptorch.start(opts)
  try { cptorch.shutdown() } catch e { err = str(e) }
  print(err)
  print(cptorch.shutdown())
} else {
  cptorch.start(opts)
  try { cptorch.tensor([1.0]) } catch e { err = str(e) }
  print(err)
}
CP

    check_cpt_fault() {
        f_name=$1; f_mode=$2; f_pattern=$3
        f_pidfile="$CPT_TMP/pid_$f_mode"
        rm -f "$f_pidfile"
        f_out=$(env HOME="$CPT_HOME" CPTORCH_TEST_MODE="$f_mode" CPTORCH_TEST_PIDFILE="$f_pidfile" \
            "$CPLUS" "$CPT_TMP/fault.cp" "$f_mode" "$FAULT" 2>&1)
        f_rc=$?
        case "$f_out" in
            *"$f_pattern"*) f_err_ok=1 ;;
            *) f_err_ok=0 ;;
        esac
        if [ "$f_rc" -eq 0 ] && [ "$f_err_ok" -eq 1 ]; then
            ok "cptorch fault $f_name error"
        else
            bad "cptorch fault $f_name error" "rc=$f_rc output=[$f_out]"
        fi
        if [ -s "$f_pidfile" ]; then
            f_pid=$(cat "$f_pidfile")
            if kill -0 "$f_pid" 2>/dev/null; then
                bad "cptorch fault $f_name reaped" "worker $f_pid masih hidup/zombie"
            else
                ok "cptorch fault $f_name reaped"
            fi
        else
            bad "cptorch fault $f_name reaped" "pidfile kosong"
        fi
    }
    check_cpt_fault "startup-crash" "crash_start" "exited before ready"
    check_cpt_fault "startup-timeout" "hang_start" "did not announce a ready port within 350 ms"
    check_cpt_fault "request-timeout" "hang_request" "timed out during 'tensor_create' after 250 ms"
    check_cpt_fault "request-crash" "crash_request" "closed the connection during 'tensor_create'"
    check_cpt_fault "shutdown-timeout" "hang_shutdown" "timed out during 'shutdown' after 250 ms"
    check_cpt_fault "protocol-id" "wrong_id" "protocol error: response id mismatch"
    check_cpt_fault "protocol-json" "bad_json" "protocol error: invalid response header"
    check_cpt_fault "exit-cleanup" "ok" "started"
    rm -rf "$CPT_TMP" "$CPT_HOME"
fi

echo
echo "$pass lulus, $fail gagal"
[ "$fail" -eq 0 ]
