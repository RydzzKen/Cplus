#!/usr/bin/env python3
"""Uji diferensial Fase 1: AST (default) vs --vm.

Cakupan:
- sintaks & semantik inti: literal, operator, string/bytes/interpolasi,
  koleksi, range, indexing/member, hook protokol dictionary, assignment,
  assignment majemuk, blok/scoping, kontrol alur, fungsi, default/kwargs,
  closure/upvalue, builtin inti, serta jembatan hook AST<->VM.
- diagnostik error baris/kolom/caret harus identik (stdout, stderr, exit).
- fitur Fase 2/3 (try/with/import/async/spawn) harus gagal kompilasi dengan
  pesan jelas di VM.
- uji berpasangan (pairwise) seluruh operator biner x nilai inti.
- uji acak deterministik untuk ekspresi dan kontrol alur.
- harness opsional cplus-vm-bridge-test untuk panggilan dua arah AST<->VM.
"""

import os
import random
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CPLUS = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else str(ROOT / "cplus")
_bridge_env = os.environ.get("CPLUS_VM_BRIDGE")
if _bridge_env:
    _bp = Path(_bridge_env)
    BRIDGE = _bp if _bp.is_absolute() else (ROOT / _bp).resolve()
else:
    BRIDGE = ROOT / "cplus-vm-bridge-test"


# ---------------------------------------------------------------------------
# Kasus kurasi: output (stdout + stderr + exit) harus identik AST vs VM.
# ---------------------------------------------------------------------------

CASES = [
    ("literals_arith", r'''
print(1, -2, 2.5, -0.5, true, false, nil)
print(1 + 2 * 3, (1 + 2) * 3, -1 - -2, 17 % 5, 7 / 2, 7.0 / 2)
print(9223372036854775807, -9223372036854775808)
print(9223372036854775807 - 1, -9223372036854775808 + 1)
print(9007199254740993 == 9007199254740992, 9007199254740993 > 9007199254740992)
'''),
    ("unary_precedence", r'''
print(-5, --5, not false, not nil, not 0, not 1, not "")
print(not [] == false, (not 0) == true)
print(-(1 + 2) * 3, --(2 + 3))
'''),
    ("strings_bytes", r'''
let s = "halo"
let t = s + " dunia"
print(t, len(t), str(123), str(nil), str(true), str([1, 2]))
print("a" + 1, 1 + "b", "x" + nil, "f=" + 2.5)
print("kotak" == 'kotak', "a" == b"a", b"ab" == b"ab")
print(b"A" + b"B", len(b"AB"), b"ab" * 2, len(b"ab" * 2))
print(chr(65), ord("A"), type(b"A"), type("A"))
'''),
    ("interpolation", r'''
let n = 4
print("nilai=${n}, dua=${n * 2}, neg=${-n}")
print('petik satu ${n + 1}')
print("bersarang ${len("a${n}b")} ${"katak"}")
let d = {"x": 9}
print("member ${d.x} idx ${d["x"]}")
'''),
    ("truthiness_types", r'''
fn show(v) {
  if v { print("T") } else { print("F") }
}
show(nil); show(false); show(true); show(0); show(1)
show(0.0); show(0.5); show(""); show("a"); show(b""); show(b"a")
show([]); show([0]); show(()); show((0,)); show({}); show({"a": 1})
show(set()); show(set([1])); show(range(0)); show(range(1))
show(range(0, 9223372036854775807, 2))
'''),
    ("binary_matrix_valid", r'''
print(1 == 1.0, 1 == "1", 1 != 2, true == true, true == 1)
print(1 < 2, 1 <= 1, 2 > 1, 2 >= 2, "a" < "b", "a" <= "a")
print(1 and 2, nil and 2, 0 or 5, false or "x")
print("ab" in "xaby", b"a" in b"cat", 2 in (1, 2), 2 in [1, 2])
print("a" in {"a": 1}, "b" not in {"a": 1}, 2 in set([1, 2]))
print(3 in range(0, 10, 3), 4 not in range(0, 10, 3))
'''),
    ("short_circuit_order", r'''
let hits = 0
fn side(v) {
  hits = hits + 1
  return v
}
print(side(false) and side(true))
print(side(true) or side(false))
print(hits)
print(side(true) and side(false))
print(side(false) or side(true))
print(hits)
'''),
    ("collections_core", r'''
let a = [3, 1, 4]
push(a, 1)
print(a, len(a), a[0], a[-1], a[2] == 4)
let tup = (1, "x", b"y")
print(tup, len(tup), tup[0], tup[-1], tuple([4, 5]))
print(("a",) + ("b",) == ("a", "b"), (1, 2) * 2 == (1, 2, 1, 2))
let d = {"b": 2, "a": 1}
print(d, d["a"], d.b, d["z"], len(d), keys(d))
let d2 = {b"k": 7, "k": 8, b"x": 9}
print(d2[b"k"], d2["k"], d2[b"x"])
push(d, 3)
let s = set([1, 2, 2, 3])
print(type(s), len(s), 2 in s, 4 not in s, s == set([3, 2, 1]))
add(s, 5); remove(s, 1); discard(s, 99); set_add(s, 6)
print(contains(s, 5), set_contains(s, 6), len(s))
'''),
    ("bytes_tuple_set_builtins", r'''
print(bytes(3) == b"\0\0\0", bytes([65, 66]) == b"AB")
print(bytes(range(3)) == b"\0\1\2", bytes("x") == b"x")
print(tuple(range(3)) == (0, 1, 2), tuple("ab") == ("a", "b"))
print(set([65]).contains(65), len(set([1, 1, 2])))
print(int("42"), int("x"), int(2.9), int(true), int("9223372036854775808"))
print(float("2.5"), float("x"), float(3), str(1.25))
print(type(1), type(1.5), type("a"), type(b"a"), type(true), type(nil))
print(type([]), type(()), type({}), type(set()), type(range(1)), type(fn() {}))
'''),
    ("range_core", r'''
let r = range(0, 10, 2)
print(len(r), r[0], r[-1], r[5])
let t = 0
for v in range(10, 0, -3) { t = t * 10 + v }
print(t)
let u = 0
for v in range(5) { u = u + v }
print(u)
print(range(0) and "T" or "F", range(1) and "T" or "F")
'''),
    ("substr_push_keys", r'''
print(substr("halo dunia", 5, 5), substr("abc", 1, 99), substr("abc", 99, 2))
print(substr("abcdef", -2, 2), substr("abcdef", 1, -1))
let a = []
push(a, 1); push(a, [2, 3])
print(a, len(a), keys({"b": 1, "a": 2}))
'''),
    ("scoping_blocks", r'''
let x = 1
{
  let x = 2
  print(x)
  {
    let x = 3
    print(x)
  }
  print(x)
}
print(x)
fn f() {
  let y = 1
  {
    let y = 2
    print(y)
  }
  print(y)
  let z = y
  let z = z + 5
  return z
}
print(f())
fn overwrite() {
  let a = 1
  let a = a + 1
  let a = a * 10
  return a
}
print(overwrite())
'''),
    ("add_block_shadow", r'''
let a = [1]
let d = {"a": 1}
if true {
  let a = [2]
  let d = {"a": 2}
  print(a, d)
}
print(a, d)
while true {
  let b = 5
  print(b)
  break
}
'''),
    ("control_if_while", r'''
let x = 85
if x >= 90 { print("A") }
else if x >= 80 { print("B") }
else { print("C") }
let n = 0
while n < 5 {
  n = n + 1
  if n == 2 { continue }
  if n == 4 { break }
  print(n)
}
print("selesai", n)
'''),
    ("for_all_iterables", r'''
let s = ""
for c in "abc" { s = s + c }
for v in [10, 20, 30] { s = s + ":" + str(v) }
for v in (1, 2) { s = s + "," + str(v) }
for v in b"AB" { s = s + "." + str(v) }
for v in range(3) { s = s + "-" + str(v) }
for k in {"x": 1, "y": 2} {
  if k == "y" { break }
  s = s + ";" + k
}
for v in set([7, 8]) { s = s + "=" + str(v) }
print(s)
'''),
    ("for_nested_break_return", r'''
fn find(a) {
  let found = -1
  for i in range(a) {
    for j in range(a) {
      if i * 10 + j == 23 { found = 23 }
      if found >= 0 { break }
    }
    if found >= 0 { break }
  }
  return found
}
print(find(5), find(1))
let count = 0
for i in range(3) {
  for j in range(3) {
    if j == 1 { continue }
    count = count + 1
  }
}
print(count)
'''),
    ("for_snapshot_live", r'''
let d = {"a": 1}
let seen = []
for k in d {
  d["b"] = 2
  push(seen, k)
}
print(seen, len(d))
let s = set([1, 2])
let out = []
for v in s {
  add(s, 3)
  push(out, v)
}
print(len(out), len(s))
let arr = [1, 2]
let got = []
for v in arr {
  push(arr, 3)
  if len(got) >= 4 { break }
  push(got, v)
}
print(got)
'''),
    ("for_fresh_binding", r'''
let fns = []
for item in [10, 20, 30] {
  push(fns, fn() { return item })
}
print(fns[0](), fns[1](), fns[2]())
let gs = []
for k in {"a": 1, "b": 2} {
  push(gs, fn() { return k })
}
print(gs[0](), gs[1]())
let hs = []
for c in "xy" {
  push(hs, fn() { return c })
}
print(hs[0](), hs[1]())
'''),
    ("functions_core", r'''
fn add(a, b) { return a + b }
fn fact(n) {
  if n <= 1 { return 1 }
  return n * fact(n - 1)
}
fn fib(n) {
  if n < 2 { return n }
  return fib(n - 1) + fib(n - 2)
}
fn no_return(x) { let y = x + 1 }
print(add(2, 3), fact(10), fib(10), no_return(4))
fn is_even(n) {
  if n == 0 { return true }
  return is_odd(n - 1)
}
fn is_odd(n) {
  if n == 0 { return false }
  return is_even(n - 1)
}
print(is_even(10), is_odd(9), is_even(7))
'''),
    ("functions_forward_local", r'''
let x = 99
fn main1() {
  let f = fn() { return x }
  print(f())
  let x = 42
  print(f())
}
main1()
let gx = 7
fn main2() {
  let f = fn(v) { gx = v; return gx }
  print(f(7), gx)
  let gx = 99
  print(f(7), gx)
}
main2()
fn main3() {
  let even = fn(n) { if n == 0 { return true } return odd(n - 1) }
  let odd = fn(n) { if n == 0 { return false } return even(n - 1) }
  print(even(8), odd(7))
}
main3()
'''),
    ("closures_counter", r'''
fn make_counter(start) {
  let n = start
  return fn() {
    n = n + 1
    return n
  }
}
let c = make_counter(10)
print(c(), c(), c())
let d = make_counter(100)
print(d(), d())
fn sibling() {
  let n = 0
  let inc = fn() { n = n + 1; return n }
  let dec = fn() { n = n - 1; return n }
  return [inc, dec]
}
let pair = sibling()
print(pair[0](), pair[0](), pair[1](), pair[0]())
'''),
    ("nested_closures", r'''
fn outer(a) {
  let b = 2
  return fn(c) {
    return fn(d) { return a + b + c + d }
  }
}
let f = outer(1)(3)
print(f(4), f(10))
fn local_rec() {
  let f = fn(n) {
    if n <= 0 { return 0 }
    return f(n - 1) + 1
  }
  return f(6)
}
print(local_rec())
'''),
    ("func_values_builtins", r'''
fn apply(f, x) { return f(x) }
fn twice(x) { return x * 2 }
let g = twice
print(apply(twice, 5), apply(g, 7), type(twice), type(print))
let a = [len, str]
let d = {}
d["f"] = len
print(a[0]("hello"), a[1](99), d["f"]("hello"))
print(apply(len, "hello"), apply(int, "42"), apply(str, 7))
print(len == len, len == print)
let len2 = fn(x) { return 99 }
print(len2("abc"))
'''),
    ("kwargs_defaults", r'''
fn f(a, b = 2, c = 3) { return a * 100 + b * 10 + c }
fn g(a, b = 2) { return a + b }
let d = {"g": g}
print(f(1), f(1, c = 9), f(c = 8, a = 7), f(1, 2, c = 4))
print(f(1, b = 5), d.g(a = 5), d.g(5, b = 6))
fn next(n, result = n + 1) { return result }
print(next(4), next(4, 9))
fn side(v) { push(order, v); return v }
let order = []
fn both(a, b = 2, c = 3) { return a + b + c }
print(both(side(1), c = side(4), b = side(5)), order)
'''),
    ("call_eval_order", r'''
let log = []
fn mark(tag, value) { push(log, tag); return value }
fn sum3(a, b, c) { return a * 100 + b * 10 + c }
print(sum3(mark("a", 1), mark("b", 2), mark("c", 3)), log)
push([], mark("x", 1))
let arr = []
push(arr, mark("y", 2)); push(arr, mark("z", 3))
print(arr, log)
'''),
    ("compound_assign", r'''
let x = 10
x += 5; x -= 3; x *= 2; x /= 4; x %= 4
print(x)
let s = "a"
s += "b"; s += "c"
print(s)
let a = [1, 2, 3]
a[1] += 10
a[-1] *= 4
let d = {"n": 5}
d["n"] *= 3
d.n -= 5
print(a, d)
'''),
    ("compound_eval_once", r'''
let log = []
fn idx() { push(log, "idx"); return 0 }
fn rhs() { push(log, "rhs"); return 5 }
let a = [10]
a[idx()] += rhs()
print(a, log)
let d = {"x": 1}
fn key() { push(log, "key"); return "x" }
d[key()] += rhs()
print(d, log)
fn obj() { push(log, "obj"); return d }
obj().x += rhs()
print(d, log)
'''),
    ("dict_hooks", r'''
let trace = []
let obj = {
  "__getindex__": fn(k) { push(trace, "idx:" + str(k)); return 100 },
  "__setindex__": fn(k, v) { push(trace, "setidx:" + str(k) + "=" + str(v)) },
  "__getattr__": fn(n) { push(trace, "getattr:" + n); return 200 },
  "__setattr__": fn(n, v) { push(trace, "setattr:" + n + "=" + str(v)) },
  "__len__": fn() { push(trace, "len"); return 7 },
  "__push__": fn(v) { push(trace, "push:" + str(v)) }
}
print(obj["x"], obj.missing, len(obj))
obj["y"] = 5
obj.z = 6
push(obj, 9)
print(trace)
obj["x"] += 5
print(trace)
'''),
    ("dict_hooks_selective", r'''
let d = {"known": 1, "__getattr__": fn(n) { return "attr:" + n }}
print(d.known, d.other, d["known"], d["other"])
let m = {"__setattr__": fn(n, v) { d["last"] = n + "=" + str(v) }}
m.a = 5
print(d["last"], m.a)
let g = {"a": 10, "__getindex__": fn(k) { return "hook" }}
print(g["a"], g.b)
let h = {"a": 10, "__getindex__": fn(k) { return 20 }}
h["a"] += 5
print(h["a"])
'''),
    ("member_missing_nil", r'''
let d = {}
print(d.x, d["x"])
let e = {"a": 1}
e.b = 2
e.c = [3]
print(e.a, e.b, e.c, len(e))
'''),
    ("generated_multiple_locals", r'''
fn big() {
  let a1 = 1; let a2 = 2; let a3 = 3; let a4 = 4; let a5 = 5
  let a6 = 6; let a7 = 7; let a8 = 8; let a9 = 9; let a10 = 10
  let b = fn() { return a1 + a5 + a10 }
  let c = fn() { return b() + a2 + a9 }
  return c()
}
print(big())
'''),
    ("while_closure_scope", r'''
let f = nil
let j = 0
while j < 4 {
  let k = j
  if j == 2 { f = fn() { return k } }
  j = j + 1
}
print(f())
let g = nil
for i in range(5) {
  if i == 3 { g = fn() { return i } }
}
print(g())
'''),
    ("empty_bodies", r'''
fn empty() {}
fn only_let() { let x = 1 }
fn returns_nil() { return nil }
print(empty(), only_let(), returns_nil())
if false { print("x") } else { }
while false { print("y") }
for i in range(0) { print("z") }
print("done")
'''),
    ("exit_status", r'''
print("sebelum")
exit(7)
print("tidak dicetak")
'''),
    ("exit_default", r'''
print("ok")
exit()
'''),
    ("escapes_and_quotes", r'''
print("a\tb", "a\nb", "dia bilang \"halo\"", "a\\b", "\\")
print("C:\dir", "\x41\x42", len("\x41"), len("\u00e9"), "\u00e9", "\u2192")
print("\033[92mgreen\033[0m")
let x = 1
print("\${x} \$")
let n = "Budi"
print("Halo, \"${n}\"!", 'halo ${n}', 'dia "hebat"', 'it\'s')
print(len("a\"b\\c"))
print('baris1
baris2')
print(1); print(2)
'''),
    ("bytes_tuple_range_core", r'''
let b = b"A\x00b"
print(type(b), len(b), b[0], b[1], b[2], b[-1])
print(b == b"ab", b == "ab", b"ab" + b"cd" == b"abcd", b"ab" * 2 == b"abab")
print(2 * b"a" == b"aa", substr(b, 1, 1) == b"b", ord(b"A"))
print(65 in b"ABC", b"BC" in b"ABC", 0 in b"A", 0 in b"\0")
let out = []
for x in b"AB" { push(out, x) }
print(out)
print(bytes(3) == b"\0\0\0", bytes([65, 66]) == b"AB", bytes(range(3)) == b"\0\1\2")
print(bytes("x") == b"x", bytes(set([65])) == b"A", len(set([65])))
let t = (1, "x", b"y")
let u = tuple([1, "x", b"y"])
print(type(t), len(t), t[0], t[1], t[-1], t == u, t == (1, "x", b"y"))
print(tuple(), len((1,)), (1, 2) + (3,) == (1, 2, 3), (1, 2) * 2 == (1, 2, 1, 2))
let tout = []
for v in (2, 3) { push(tout, v) }
print(tout, 3 in (2, 3), 4 not in (2, 3), (2, 3)[5], tuple(range(3)) == (0, 1, 2))
let r = range(1, 10, 2)
print(type(r), len(r), r[0], r[1], r[4], r[-1], r[9], 5 in r, 6 in r)
print(range(5), range(1, 5), range(5, 0, -2), range(1, 10, 2) == range(1, 10, 2), range(1, 10, 2) == range(1, 10, 3), len(range(1, 0)), len(range(0, 0)))
let rout = []
for x in range(5, 0, -2) { push(rout, x) }
print(rout, 1 in range(5, 0, -2), 4 in range(5, 0, -2))
'''),
    ("set_methods_core", r'''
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
print(contains(m, 7))
let a = set([1])
let b2 = a
a.add(2)
print(len(b2), (1, 2) in set([(1, 2), b"a", "a"]), b"a" in set([(1, 2), b"a", "a"]), "a" in set([(1, 2), b"a", "a"]), len(set([(1, 2), b"a", "a"])))
let n = 0
for v in set([1, 2, 3]) { n += v }
print(n, len(set([1, 1])), set([1, 2]) == set([2, 1]))
'''),
    ("builtin_values_core", r'''
let p = print
let f = len
p("halo", f("abc"))
fn apply(fn2, x) { return fn2(x) }
print(apply(len, "hello"), apply(str, 42), apply(int, "7"))
print(type(len), len == len, len == print, "${len}", "${p}")
let d = {b"a": 1, "a": 2}
d[b"b"] = 3
let ks = keys(d)
d[b"a"] += 10
print(d[b"a"], d["a"], len(d), b"a" in d, "a" in d, type(ks[0]), type(ks[1]), d[b"a"])
'''),
    ("closure_loop_break_continue", r'''
fn make_list() {
  let fns = []
  for i in range(5) {
    if i == 1 { continue }
    let v = i * 10
    push(fns, fn() { return v + i })
    if i == 3 { break }
  }
  return fns
}
let fns = make_list()
print(fns[0](), fns[1](), fns[2]())
let g = nil
for x in [1, 2, 3] {
  let y = x + 1
  g = fn() { return y }
  break
}
print(g())
let h = nil
let count = 0
while count < 3 {
  let z = count
  if count == 1 { h = fn() { return z } }
  if count == 2 { break }
  count = count + 1
}
print(h(), count)
'''),
]


# ---------------------------------------------------------------------------
# Kasus error/diagnostik: stdout, stderr, exit code harus identik.
# ---------------------------------------------------------------------------

ERROR_CASES = [
    ("unknown_variable", "print(zzz)\n"),
    ("unknown_variable_in_function", "fn f() {\n  return nope + 1\n}\nf()\n"),
    ("assign_undefined", "x = 3\n"),
    ("assign_undefined_call_rhs", "fn f() {\n  return 1\n}\nx = f()\n"),
    ("assign_undefined_multiline_rhs", "x =\n  1\n"),
    ("compound_undefined", "x += 1\n"),
    ("compound_undefined_call_rhs", "fn f() {\n  return 1\n}\nx += f()\n"),
    ("compound_missing_target", "let x = 1\nx + 1 += 2\n"),
    ("div_zero", "print(1 / 0)\n"),
    ("mod_zero", "print(1 % 0)\n"),
    ("int_min_div", "print(-9223372036854775808 / -1)\n"),
    ("int_min_mod", "print(-9223372036854775808 % -1)\n"),
    ("add_overflow", "print(9223372036854775807 + 1)\n"),
    ("sub_overflow", "print(-9223372036854775808 - 1)\n"),
    ("mul_overflow", "print(9223372036854775807 * 2)\n"),
    ("neg_min_overflow", "print(-(-9223372036854775808))\n"),
    ("binary_add_string_number_minus", "print(\"a\" - 1)\n"),
    ("binary_add_nil", "print(1 + nil)\n"),
    ("binary_mul_string", "print(\"ab\" * \"c\")\n"),
    ("binary_div_string", "print(\"ab\" / 2)\n"),
    ("binary_compare_mixed", "print(1 < \"a\")\n"),
    ("binary_compare_nil", "print(nil < nil)\n"),
    ("binary_in_rhs", "print(1 in 2)\n"),
    ("bytes_concat_overflow_like", "print(b\"a\" - b\"b\")\n"),
    ("module_member_nonmodule", "let x = 1\nprint(x.y)\n"),
    ("member_get_string", "print(\"abc\".len)\n"),
    ("member_set_number", "let x = 1\nx.y = 2\n"),
    ("member_set_array_idx_syntax", "let a = [1]\na.x = 2\n"),
    ("compound_member_nonmodule", "let x = 1\nx.y += 2\n"),
    ("compound_member_set_number", "let x = 1\nx.y = 2\n"),
    ("index_invalid_number", "let x = 1\nprint(x[0])\n"),
    ("index_invalid_key", "let d = {\"a\": 1}\nprint(d[0])\n"),
    ("index_array_wrong_key", "let a = [1]\nprint(a[\"0\"])\n"),
    ("index_get_string", "print(\"abc\"[0])\n"),
    ("index_set_array_oob", "let a = [1]\na[5] = 2\n"),
    ("index_set_array_negative_oob", "let a = [1]\na[-2] = 2\n"),
    ("index_set_immutable_bytes", "let x = b\"ab\"\nx[0] = 1\n"),
    ("index_set_immutable_tuple", "let x = (1, 2)\nx[0] = 3\n"),
    ("index_set_immutable_range", "let x = range(3)\nx[0] = 1\n"),
    ("index_set_dict_bad_key", "let d = {}\nd[1] = 2\n"),
    ("compound_index_bad_obj", "let x = 1\nx[0] += 2\n"),
    ("compound_index_array_oob", "let a = [1]\na[9] += 2\n"),
    ("compound_index_immutable", "let x = b\"ab\"\nx[0] += 1\n"),
    ("compound_index_dict_bad_key", "let d = {}\nd[1] += 2\n"),
    ("unary_neg_string", "let s = \"a\"\nprint(-s)\n"),
    ("unary_neg_call_other_line", "let f = fn() {\n  return \"a\"\n}\nprint(-f())\n"),
    ("unary_neg_binary_error", "print(-(1 + \"a\"))\n"),
    ("for_in_number", "for i in 1 { print(i) }\n"),
    ("for_in_var_number", "let x = 1\nfor i in x { print(i) }\n"),
    ("for_in_expr_number", "for i in 1 + 2 { print(i) }\n"),
    ("for_in_call_other_line", "fn f() { return 1 }\nfor i in f() { print(i) }\n"),
    ("for_in_call_multiline", "fn f() {\n  return 1\n}\nfor i in f() { print(i) }\n"),
    ("for_in_call_oneline", "fn f() { return 1 } for i in f() { print(i) }\n"),
    ("for_in_and_short_circuit", "for i in (false and 1) { print(i) }\n"),
    ("for_in_neg_call", "let f = fn() { return 5 }\nfor i in -f() { print(i) }\n"),
    ("for_in_not_true", "for i in not true { print(i) }\n"),
    ("range_step_zero", "for i in range(0, 5, 0) { print(i) }\n"),
    ("range_step_zero_direct", "print(range(0, 5, 0))\n"),
    ("range_bad_arg", "print(range(\"x\"))\n"),
    ("len_number", "print(len(5))\n"),
    ("binary_add_bool", "print(1 + true)\n"),
    ("range_index_too_large", "let r = range(0, 9223372036854775807, 2)\nprint(r[1])\n"),
    ("len_range_too_large", "let r = range(0, 9223372036854775807, 2)\nprint(len(r))\n"),
    ("dict_key_number", "let d = {1: 2}\n"),
    ("dict_key_multiline", "let d = {\n  1: 2\n}\n"),
    ("dict_key_call", "fn f() { return 1 }\nlet d = { f(): 2 }\n"),
    ("dict_key_call_oneline", "fn f() { return 1 } let d = { f(): 2 }\n"),
    ("dict_key_bytes_ok_but_number", "let d = {b\"a\": 1, 2: 3}\n"),
    ("arity_too_few", "fn f(a) { return a }\nf()\n"),
    ("arity_too_many", "fn f(a) { return a }\nf(1, 2)\n"),
    ("arity_default_too_few", "fn f(a, b = 2) { return a + b }\nf()\n"),
    ("arity_default_too_many", "fn f(a, b = 2) { return a + b }\nf(1, 2, 3)\n"),
    ("kwargs_unexpected", "fn f(a) { return a }\nf(1, c = 2)\n"),
    ("kwargs_multiple", "fn f(a) { return a }\nf(1, a = 2)\n"),
    ("kwargs_missing_required", "fn f(a, b = 2) { return a + b }\nf(b = 3)\n"),
    ("kwargs_duplicate_parse", "fn f(a) { return a }\nf(a = 1, a = 2)\n"),
    ("kwargs_positional_after", "fn f(a, b = 2) { return a + b }\nf(a = 1, 2)\n"),
    ("kwargs_builtin_ident", "print(x = 1)\n"),
    ("kwargs_builtin_member", "let d = {\"f\": print}\nd.f(x = 1)\n"),
    ("builtin_len_arity", "print(len())\n"),
    ("builtin_len_arity_extra", "print(len(\"a\", \"b\"))\n"),
    ("builtin_range_arity", "print(range())\n"),
    ("builtin_range_arity_extra", "print(range(1, 2, 3, 4))\n"),
    ("builtin_input_arity", "print(input(1, 2))\n"),
    ("builtin_exit_arity", "exit(1, 2)\n"),
    ("builtin_bytes_arity", "print(bytes(1, 2))\n"),
    ("builtin_tuple_arity", "print(tuple(1, 2))\n"),
    ("builtin_set_arity", "print(set(1, 2))\n"),
    ("builtin_str_type_arg", "print(str())\n"),
    ("builtin_chr_range", "print(chr(-1))\n"),
    ("builtin_ord_bad", "print(ord(\"ab\"))\n"),
    ("builtin_substr_bad", "print(substr(\"abc\", \"x\"))\n"),
    ("builtin_push_not_array", "push(1, 2)\n"),
    ("builtin_keys_not_dict", "keys([1])\n"),
    ("builtin_bytes_not_iterable", "bytes(1.5)\n"),
    ("builtin_tuple_not_iterable", "tuple(nil)\n"),
    ("builtin_set_not_iterable", "set(42)\n"),
    ("set_element_unhashable", "set([[]])\n"),
    ("set_add_unhashable", "let s = set()\nadd(s, [])\n"),
    ("set_remove_missing", "let s = set([1])\nremove(s, 2)\n"),
    ("set_method_unknown", "let s = set([1])\ns.foo(1)\n"),
    ("set_method_arity", "let s = set([1])\ns.add()\n"),
    ("set_method_kwargs", "let s = set([1])\ns.add(x = 1)\n"),
    ("set_method_contains_arity", "let s = set([1])\nprint(contains(s, 1, 2))\n"),
    ("not_callable_ident", "let x = 1\nx()\n"),
    ("not_callable_member", "let d = {\"f\": 1}\nd.f()\n"),
    ("not_callable_local", "fn f() { let x = 3; return x() }\nf()\n"),
    ("break_outside", "break\n"),
    ("continue_outside", "continue\n"),
    ("break_inside_if", "if true { break }\n"),
    ("break_inside_fn", "fn f() {\n  print(\"pre\")\n  break\n}\nf()\n"),
    ("return_outside", "return 1\n"),
    ("return_outside_bare", "return\n"),
    ("return_outside_call", "fn f() { return 1 }\nreturn f()\n"),
    ("return_outside_side_effect", "fn f() {\n  print(\"side\")\n  return 1\n}\nreturn f()\n"),
    ("return_outside_nested_if", "if true {\n  return 2\n}\n"),
    ("error_builtin", "error(\"meledak\")\n"),
    ("hook_getindex_error", "let d = {\"__getindex__\": fn(k) { return 1 / 0 }}\nprint(d[\"a\"])\n"),
    ("hook_setindex_error", "let d = {\"__setindex__\": fn(k, v) { return 1 / 0 }}\nd[\"a\"] = 1\n"),
    ("hook_getattr_error", "let d = {\"__getattr__\": fn(n) { return 1 / 0 }}\nprint(d.x)\n"),
    ("hook_len_error", "let d = {\"__len__\": fn() { return 1 / 0 }}\nprint(len(d))\n"),
    ("hook_push_error", "let d = {\"__push__\": fn(v) { return 1 / 0 }}\npush(d, 1)\n"),
    ("hook_getindex_arity", "let d = {\"__getindex__\": fn() { return 1 }}\nprint(d[\"a\"])\n"),
    ("compound_hook_get_error", "let d = {\"__getindex__\": fn(k) { return 1 / 0 }, \"__setindex__\": fn(k, v) {}}\nd[\"a\"] += 1\n"),
    ("recursion_limit", "fn r(n) { return r(n + 1) }\nr(0)\n"),
    ("hook_recursion_limit", "let d = {\"__getindex__\": fn(k) { return d[k] }}\nprint(d[\"a\"])\n"),
    ("closure_unknown_var", "fn outer() {\n  let x = 1\n  return fn() { return nope + x }\n}\nprint(outer()())\n"),
    ("closure_binary_error", "let f = fn() {\n  let x = \"a\"\n  return fn() { return x - 1 }\n}\nprint(f()())\n"),
    ("closure_div_zero", "fn make() {\n  let x = 10\n  return fn() { return x / 0 }\n}\nmake()()\n"),
    ("for_closure_error", "for i in range(3) {\n  let f = fn() { return i / 0 }\n  f()\n}\n"),
    ("default_expr_unknown", "fn f(a, b = nope) { return a + b }\nf(1)\n"),
    ("default_expr_div_zero", "fn f(a, b = 10 / 0) { return a + b }\nf(1)\n"),
    ("dict_value_error", "let d = {\"a\": 1 / 0}\n"),
    ("array_literal_error", "let a = [1, 2, 1 / 0]\n"),
    ("call_arg_error", "fn f(a) { return a }\nf(1 / 0)\n"),
    ("multiline_kwargs_unexpected", "fn f(a) { return a }\nf(\n  1,\n  c = 2\n)\n"),
    ("nested_call_error_pos", "fn f() {\n  return 1 / 0\n}\nfn g() {\n  return f()\n}\ng()\n"),
]


# ---------------------------------------------------------------------------
# Fitur di luar Fase 1: VM harus menolak saat kompilasi dengan pesan jelas.
# ---------------------------------------------------------------------------

UNSUPPORTED_VM = [
    ("try_catch", "try { print(1) } catch e { print(e) }\n"),
    ("try_finally", "try { print(1) } finally { print(2) }\n"),
    ("with", "with {\"__enter__\": fn() {}, \"__exit__\": fn(e) {}} as x { print(1) }\n"),
    ("import", "import \"math\"\nprint(1)\n"),
    ("async_fn", "async fn f() { return 1 }\nprint(1)\n"),
    ("await", "fn f() { return 1 }\nprint(await f())\n"),
    ("spawn_direct", "fn f() { return 1 }\nspawn(f)\n"),
    ("unsupported_no_output", "print(\"tidak boleh tercetak\")\ntry { print(1) } catch e { }\n"),
]


# ---------------------------------------------------------------------------
# Utilitas
# ---------------------------------------------------------------------------

# Peringatan interceptor printf ASan menyertakan PID proses, sehingga selalu
# berbeda saat membandingkan dua proses. Hanya baris peringatan ini yang
# dinormalkan; laporan leak/error ASan tetap dibandingkan apa adanya.
_ASAN_PID_WARNING = re.compile(
    r"^==\d+==(AddressSanitizer: WARNING: unexpected format specifier.*)$",
    re.MULTILINE,
)


def _normalize_stderr(text):
    return _ASAN_PID_WARNING.sub(r"\1", text)


def run(extra, code):
    env = os.environ.copy()
    # AST lama punya siklus Env pada closure (di luar jalur VM). Saat uji
    # sanitizer, matikan deteksi leak khusus proses AST bila diminta; proses
    # VM tetap memakai ASAN_OPTIONS dari pemanggil (detect_leaks=1).
    if not extra and env.get("VM_DIFF_AST_NO_LEAK") == "1":
        parts = [
            p for p in env.get("ASAN_OPTIONS", "").split(":")
            if p and not p.startswith("detect_leaks=")
        ]
        parts.append("detect_leaks=0")
        env["ASAN_OPTIONS"] = ":".join(parts)
    return subprocess.run(
        [CPLUS, *extra, "-e", code],
        cwd=ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        stdin=subprocess.DEVNULL,
        env=env,
    )


def same_result(ast, vm):
    return (
        ast.returncode == vm.returncode
        and ast.stdout == vm.stdout
        and _normalize_stderr(ast.stderr) == _normalize_stderr(vm.stderr)
    )


def report_diff(name, ast, vm):
    print(f"GAGAL {name}: exit ast={ast.returncode} vm={vm.returncode}")
    if ast.stdout != vm.stdout:
        print(f"  stdout ast: {ast.stdout!r}")
        print(f"  stdout vm : {vm.stdout!r}")
    if _normalize_stderr(ast.stderr) != _normalize_stderr(vm.stderr):
        print(f"  stderr ast: {ast.stderr!r}")
        print(f"  stderr vm : {vm.stderr!r}")


# ---------------------------------------------------------------------------
# Generator ekspresi acak deterministik
# ---------------------------------------------------------------------------

RANDOM_ATOMS = [
    "0", "1", "2", "-1", "7", "2.5", "0.0", "true", "false", "nil",
    '"ab"', '""', '"xy"', 'b"ab"', "[1, 2, 3]", "(1, 2)",
    '{"a": 1}', "range(3)", "len(\"abc\")",
]
RANDOM_UNARY = ["-", "not "]
RANDOM_BINARY = [
    "+", "-", "*", "/", "%", "==", "!=", "<", "<=", ">", ">=",
    "and", "or", "in", "not in",
]


def random_expr(rng, depth=0):
    if depth >= 3 or rng.random() < 0.30:
        return rng.choice(RANDOM_ATOMS)
    kind = rng.random()
    if kind < 0.20:
        op = rng.choice(RANDOM_UNARY)
        return f"({op}({random_expr(rng, depth + 1)}))"
    if kind < 0.34:
        arr = random_expr(rng, depth + 1)
        idx = rng.choice(["0", "1", "-1", "2", "0 + 1"])
        return f"(({arr})[{idx}])"
    if kind < 0.46:
        val = random_expr(rng, depth + 1)
        func = rng.choice(["str", "type", "len", "int"])
        return f"{func}({val})"
    if kind < 0.54:
        return f"(({random_expr(rng, depth + 1)}).a)"
    op = rng.choice(RANDOM_BINARY)
    return f"(({random_expr(rng, depth + 1)}) {op} ({random_expr(rng, depth + 1)}))"


def random_control_program(rng, idx):
    n_for = rng.randint(0, 5)
    n_while = rng.randint(0, 4)
    step = rng.randint(1, 3)
    start = rng.randint(0, 4)
    branch_cut = rng.randint(1, 6)
    stop_at = rng.randint(1, 4)
    arr = [rng.randint(-3, 5) for _ in range(rng.randint(0, 4))]
    arr_src = "[" + ", ".join(str(x) for x in arr) + "]"
    key_a = rng.choice(["a", "b", "c"])
    key_b = rng.choice(["x", "y", "z"])
    code = f'''
let log = []
fn mix(a, b = 2, c = 3) {{
  let t = a + b * 10 + c * 100
  push(log, t)
  return t
}}
fn make_adder(start) {{
  let total = start
  return fn(v) {{
    total = total + v
    return total
  }}
}}
let total = 0
let arr = {arr_src}
for i in range({n_for}) {{
  if i == {stop_at} {{ continue }}
  total += i + {step}
  if i > {branch_cut} {{ break }}
}}
for v in arr {{
  if v == 0 {{ continue }}
  total += v
}}
for k in {{"{key_a}": 1, "{key_b}": 2}} {{
  log = log
  total += len(k)
}}
let w = 0
while w < {n_while} {{
  w += 1
  if w == {step} and w > {n_while} {{ break }}
  total += w
}}
if total % 2 == 0 {{
  total += mix({start}, c = {branch_cut})
}} else if total % 3 == 0 {{
  total += mix({start}, b = {step})
}} else {{
  total += mix({start})
}}
let add = make_adder({start})
let acc = 0
for j in range(3) {{
  acc = add(j + {step})
}}
let fns = []
for i in range(3) {{
  push(fns, fn() {{ return i + total }})
}}
print(total, w, acc, log, fns[0](), fns[1](), fns[2]())
'''
    return f"random_ctl_{idx}", code


# ---------------------------------------------------------------------------
# Runner
# ---------------------------------------------------------------------------

def check_pair(name, code):
    ast = run([], code)
    vm = run(["--vm"], code)
    if not same_result(ast, vm):
        report_diff(name, ast, vm)
        return 1
    return 0


def main():
    failures = 0

    print("== kurasi inti")
    for name, code in CASES:
        if check_pair(name, code) == 0:
            pass
        else:
            failures += 1
    print(f"  {len(CASES)} kasus kurasi selesai")

    print("== diagnostik error/baris/kolom")
    for name, code in ERROR_CASES:
        if check_pair(name, code) != 0:
            failures += 1
    print(f"  {len(ERROR_CASES)} kasus error selesai")

    print("== fitur Fase 2/3 ditolak VM")
    for name, code in UNSUPPORTED_VM:
        vm = run(["--vm"], code)
        if vm.returncode == 0 or "belum mendukung" not in vm.stderr:
            failures += 1
            print(f"GAGAL {name}: seharusnya error 'belum mendukung', "
                  f"exit={vm.returncode}, stderr={vm.stderr!r}")
        elif "tidak boleh tercetak" in vm.stdout or vm.stdout:
            failures += 1
            print(f"GAGAL {name}: VM mengeksekusi sebagian program sebelum "
                  f"error kompilasi: stdout={vm.stdout!r}")
    print(f"  {len(UNSUPPORTED_VM)} kasus unsupported selesai")

    print("== pairwise operator biner x nilai inti")
    pair_values = [
        "0", "1", "2.5", "true", "nil", '"ab"', 'b"ab"',
        "[1, 2]", '{"a": 1}', "range(3)",
    ]
    pair_ops = [
        "+", "-", "*", "/", "%", "==", "!=", "<", "<=", ">", ">=",
        "and", "or", "in", "not in",
    ]
    pair_count = 0
    for op in pair_ops:
        for l in pair_values:
            for r in pair_values:
                code = f"print(({l}) {op} ({r}))\n"
                pair_count += 1
                if check_pair(f"pair_{op}_{l}_{r}", code) != 0:
                    failures += 1
    print(f"  {pair_count} pasangan selesai")

    print("== acak ekspresi")
    rng = random.Random(20261222)
    expr_count = 180
    for i in range(expr_count):
        expr = random_expr(rng)
        code = f"print({expr})\n"
        if check_pair(f"rand_expr_{i}", code) != 0:
            failures += 1
    print(f"  {expr_count} program ekspresi acak selesai")

    print("== acak kontrol alur")
    ctl_rng = random.Random(424242)
    ctl_count = 80
    for i in range(ctl_count):
        name, code = random_control_program(ctl_rng, i)
        if check_pair(name, code) != 0:
            failures += 1
    print(f"  {ctl_count} program kontrol alur acak selesai")

    if BRIDGE.exists():
        print("== jembatan fungsi AST<->VM (harness C)")
        harness = subprocess.run(
            [str(BRIDGE)],
            cwd=ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        expected = (
            "12 22 6 12\n"
            "12 12 ast:xyz\n"
            "12\n"
            "10 30\n"
            "caught: Error line 2: function expects 1 to 2 argument(s), got 0\n"
            "hook:abc 12\n"
        )
        if harness.returncode != 0 or harness.stdout != expected:
            failures += 1
            print(f"GAGAL bridge: exit={harness.returncode}")
            print(f"  stdout: {harness.stdout!r}")
            print(f"  stderr: {harness.stderr!r}")
        else:
            print("  harness bridge selesai")
    else:
        print("== jembatan AST<->VM: lewati (cplus-vm-bridge-test belum dibangun)")

    if failures:
        print(f"\n{failures} GAGAL")
        return 1
    print("\nSEMUA LULUS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
