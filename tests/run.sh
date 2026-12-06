#!/bin/sh
# Test sederhana untuk C+.   Pemakaian: sh tests/run.sh [./cplus]
# - contoh di examples/ dibandingkan dengan tests/expected/NAMA.out
#   (kalau ada tests/expected/NAMA.in, itu dipakai sebagai stdin)
# - sisanya: flag, argumen, kalkulator mode CLI, dan pesan error

CPLUS=${1:-./cplus}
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

echo "== contoh di examples/"
for exp in tests/expected/*.out; do
    name=$(basename "$exp" .out)
    in=tests/expected/$name.in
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
expect_eq "install.sh help" "Usage: sh install.sh [--prefix PATH]" "$(sh install.sh --help | head -1)"
expect_eq "--version"  "C+ v0.2" "$("$CPLUS" --version)"
expect_eq "-v"         "C+ v0.2" "$("$CPLUS" -v)"
expect_eq "-e"         "3"       "$("$CPLUS" -e 'print(1 + 2)')"
expect_eq "--help"     "C+ v0.2" "$("$CPLUS" --help | head -1)"
expect_err "opsi tidak dikenal" "unknown option" 2 "$CPLUS" --nope
expect_err "-e tanpa kode"      "requires code"  2 "$CPLUS" -e
expect_err "install tanpa nama" "usage: cplus install MODULE" 2 "$CPLUS" install
expect_err "nama install invalid" "invalid module name" 2 "$CPLUS" install "../invalid"
expect_err "file tidak ada"     "cannot open"    1 "$CPLUS" tidak_ada.cp

echo "== syntax check"
expect_eq "check file tanpa eval" "" "$("$CPLUS" --check examples/hello.cp 2>&1)"
expect_eq "check stdin tanpa eval" "" "$(printf 'print(1 / 0)\n' | "$CPLUS" --check-stdin '<stdin>' 2>&1)"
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
expect_eq "2 ^ 31"    "Error: hasil terlalu besar (maks 32-bit)." "$("$CPLUS" $K 2 ^ 31)"
expect_eq "5 / 0"     "Error: tidak bisa dibagi nol." "$("$CPLUS" $K 5 / 0)"
expect_eq "gcd"       "FPB(48, 18) = 6"         "$("$CPLUS" $K 48 gcd 18)"
expect_eq "lcm"       "KPK(4, 6) = 12"          "$("$CPLUS" $K 4 lcm 6)"
expect_eq "sqrt 50"   "akar(50) = 7"            "$("$CPLUS" $K sqrt 50)"
expect_eq "fact 5"    "5! = 120"                "$("$CPLUS" $K fact 5)"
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
expect_eq "let ganda menimpa" "2" "$("$CPLUS" -e 'let x = 1
let x = 2
print(x)')"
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
rm -f "$error_file"
expect_err "lokasi error di modul" "error_module.cp:2" 1 "$CPLUS" tests/fixtures/error_main.cp
expect_err "cuplikan error di modul" "return 1 / 0" 1 "$CPLUS" tests/fixtures/error_main.cp
expect_err "pembagian nol"   "division by zero"        1 "$CPLUS" -e 'print(1 / 0)'
expect_err "modulo nol"      "modulo by zero"          1 "$CPLUS" -e 'print(1 % 0)'
expect_err "variabel hilang" "unknown variable 'zzz'"  1 "$CPLUS" -e 'print(zzz)'
expect_err "assign tanpa let" "is not defined"         1 "$CPLUS" -e 'x = 3'
expect_err "jumlah argumen"  "expects 1 argument"      1 "$CPLUS" -e 'fn f(a) { return a }
f(1, 2)'
expect_err "modul tidak ada" "not found"               1 "$CPLUS" -e 'import "tidak_ada"'
expect_err "step nol"        "step cannot be 0"        1 "$CPLUS" -e 'for i in range(0, 5, 0) { }'
expect_err "for tanpa range" "requires range"          1 "$CPLUS" -e 'for i in list(3) { }'
expect_err "string tak tertutup" "unclosed"            1 "$CPLUS" -e 'print("${1")'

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
expect_err "try tanpa catch"  "must be followed by catch" 1 "$CPLUS" -e 'try { print(1) }'
expect_err "catch tanpa nama" "catch requires a variable name" 1 "$CPLUS" -e 'try { print(1) } catch { }'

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
    expect_eq "http + json"      "Hello, World! 200 Budi dua" "$("$CPLUS" -e "import \"http\"
import \"json\"
let res = http.get(\"$U/json\")
print(json.get(res.text, \"message\"), json.get(res.text, \"status\"), json.get(res.text, \"user.name\"), json.get(res.text, \"items.1.title\"))")"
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

echo "== modul json"
# C+ belum punya escape untuk tanda kutip di literal string, jadi JSON dibaca lewat input()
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
rm -f "$out"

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

echo "== modul time / datetime (TZ=UTC)"
TZ=UTC; export TZ
expect_eq "time.now()"       "true" "$("$CPLUS" -e 'import "time"
print(time.now() > 1700000000)')"
expect_eq "time.clock+sleep" "true" "$("$CPLUS" -e 'import "time"
let a = time.clock()
time.sleep_ms(120)
print(time.clock() - a >= 100)')"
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
expect_eq "now() 19 karakter" "19" "$("$CPLUS" -e 'import "datetime"
print(len(datetime.now()))')"
expect_err "sleep negatif"   "non-negative"        1 "$CPLUS" -e 'import "time"
time.sleep(-1)'
expect_err "time: tak ada"   "has no function 'nope'" 1 "$CPLUS" -e 'import "time"
time.nope()'
expect_err "datetime: tipe"  "to be a number"      1 "$CPLUS" -e 'import "datetime"
datetime.year("x")'
unset TZ

echo
echo "$pass lulus, $fail gagal"
[ "$fail" -eq 0 ]
