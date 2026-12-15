# itertools: operasi urutan, kombinatorika, dan iterator tak hingga.
#
#   import "itertools"
#   print(itertools.chain([1, 2], [3, 4]))
#   print(itertools.combinations([1, 2, 3], 2))
#   let n = itertools.count(10, 5)
#   print(n.next(), n.next(), n.take(3))
#
# Operasi berhingga selalu mengembalikan array. Operasi tak hingga
# (`count`, `cycle`, dan `repeat` tanpa jumlah) mengembalikan objek iterator
# dengan method `next()`, `take(n)`, `to_array(limit)`, dan `done()`.

# Nilai penanda akhir iterator. Dibandingkan berdasarkan identitas koleksi,
# jadi nilai nil yang sah tetap bisa dikembalikan oleh next().
let _END = {"__itertools_end": true}

# ---------- validasi ----------

fn _need_array(name, value) {
  if type(value) != "array" {
    error("itertools." + name + "() requires an array, got " + type(value))
  }
}

fn _need_number(name, value) {
  let kind = type(value)
  if kind != "number" and kind != "float" {
    error("itertools." + name + "() requires a number, got " + kind)
  }
}

fn _need_count(name, value) {
  if type(value) != "number" or value < 0 {
    error("itertools." + name + "() requires a non-negative integer")
  }
}

fn _need_positive(name, value) {
  if type(value) != "number" or value <= 0 {
    error("itertools." + name + "() requires a positive integer")
  }
}

fn _need_function(name, value) {
  if type(value) != "function" {
    error("itertools." + name + "() requires a function, got " + type(value))
  }
}

fn _copy_array(items) {
  let out = []
  let i = 0
  while i < len(items) {
    push(out, items[i])
    i = i + 1
  }
  return out
}

# ---------- iterator tak hingga ----------

fn _iter_next(state) {
  if state["done"] { return _END }
  let kind = state["kind"]
  if kind == "count" {
    let value = state["next"]
    state["next"] = value + state["step"]
    return value
  }
  if kind == "cycle" {
    let items = state["items"]
    if len(items) == 0 {
      state["done"] = true
      return _END
    }
    let index = state["index"]
    let value = items[index]
    state["index"] = (index + 1) % len(items)
    return value
  }
  if kind == "repeat" {
    let left = state["left"]
    if left == 0 {
      state["done"] = true
      return _END
    }
    if left > 0 { state["left"] = left - 1 }
    return state["value"]
  }
  state["done"] = true
  return _END
}

fn _iter_take(state, count) {
  let out = []
  let i = 0
  while i < count {
    let value = _iter_next(state)
    if value == _END { break }
    push(out, value)
    i = i + 1
  }
  return out
}

# Objek iterator dibuat dari literal tanpa variabel lokal yang menampung
# dirinya sendiri, sehingga closure method tidak membentuk siklus scope.
fn _iterator(state) {
  return {
    "kind": "iterator",
    "next": fn() {
      let value = _iter_next(state)
      if value == _END { return nil }
      return value
    },
    "take": fn(count) {
      _need_count("take", count)
      return _iter_take(state, count)
    },
    "to_array": fn(limit) {
      _need_count("to_array", limit)
      return _iter_take(state, limit)
    },
    "done": fn() {
      return state["done"]
    }
  }
}

fn count(start = 0, step = 1) {
  if start == nil { start = 0 }
  if step == nil { step = 1 }
  _need_number("count", start)
  _need_number("count", step)
  return _iterator({
    "kind": "count",
    "next": start,
    "step": step,
    "done": false
  })
}

fn cycle(items) {
  _need_array("cycle", items)
  return _iterator({
    "kind": "cycle",
    "items": items,
    "index": 0,
    "done": false
  })
}

fn repeat(value, times = nil) {
  if times == nil {
    return _iterator({
      "kind": "repeat",
      "value": value,
      "left": -1,
      "done": false
    })
  }
  _need_count("repeat", times)
  let out = []
  let i = 0
  while i < times {
    push(out, value)
    i = i + 1
  }
  return out
}

# ---------- operasi berhingga ----------

fn _append_all(out, items) {
  let i = 0
  while i < len(items) {
    push(out, items[i])
    i = i + 1
  }
}

fn chain(a, b = nil, c = nil, d = nil) {
  _need_array("chain", a)
  let out = []
  _append_all(out, a)
  if b != nil {
    _need_array("chain", b)
    _append_all(out, b)
  }
  if c != nil {
    _need_array("chain", c)
    _append_all(out, c)
  }
  if d != nil {
    _need_array("chain", d)
    _append_all(out, d)
  }
  return out
}

fn chain_from_iterable(arrays) {
  _need_array("chain_from_iterable", arrays)
  let out = []
  let i = 0
  while i < len(arrays) {
    _need_array("chain_from_iterable", arrays[i])
    _append_all(out, arrays[i])
    i = i + 1
  }
  return out
}

fn compress(data, selectors) {
  _need_array("compress", data)
  _need_array("compress", selectors)
  let out = []
  let n = len(data)
  if len(selectors) < n { n = len(selectors) }
  let i = 0
  while i < n {
    if selectors[i] { push(out, data[i]) }
    i = i + 1
  }
  return out
}

fn dropwhile(predicate, items) {
  _need_function("dropwhile", predicate)
  _need_array("dropwhile", items)
  let out = []
  let dropping = true
  let i = 0
  while i < len(items) {
    if dropping and predicate(items[i]) {
      i = i + 1
    } else {
      dropping = false
      push(out, items[i])
      i = i + 1
    }
  }
  return out
}

fn takewhile(predicate, items) {
  _need_function("takewhile", predicate)
  _need_array("takewhile", items)
  let out = []
  let i = 0
  while i < len(items) and predicate(items[i]) {
    push(out, items[i])
    i = i + 1
  }
  return out
}

fn filterfalse(predicate, items) {
  _need_function("filterfalse", predicate)
  _need_array("filterfalse", items)
  let out = []
  let i = 0
  while i < len(items) {
    if not predicate(items[i]) { push(out, items[i]) }
    i = i + 1
  }
  return out
}

fn islice(items, start = 0, stop = nil, step = 1) {
  _need_array("islice", items)
  if start == nil { start = 0 }
  if step == nil { step = 1 }
  _need_count("islice", start)
  _need_positive("islice", step)
  let limit = stop
  if limit == nil { limit = len(items) }
  _need_count("islice", limit)
  if limit > len(items) { limit = len(items) }
  let out = []
  let i = start
  while i < limit {
    push(out, items[i])
    i = i + step
  }
  return out
}

fn pairwise(items) {
  _need_array("pairwise", items)
  let out = []
  let i = 1
  while i < len(items) {
    push(out, [items[i - 1], items[i]])
    i = i + 1
  }
  return out
}

fn enumerate(items, start = 0) {
  _need_array("enumerate", items)
  if start == nil { start = 0 }
  _need_number("enumerate", start)
  let out = []
  let i = 0
  while i < len(items) {
    push(out, [start + i, items[i]])
    i = i + 1
  }
  return out
}

fn batched(items, size) {
  _need_array("batched", items)
  _need_positive("batched", size)
  let out = []
  let start = 0
  while start < len(items) {
    let stop = start + size
    if stop > len(items) { stop = len(items) }
    let chunk = []
    let i = start
    while i < stop {
      push(chunk, items[i])
      i = i + 1
    }
    push(out, chunk)
    start = stop
  }
  return out
}

fn starmap(func, rows) {
  _need_function("starmap", func)
  _need_array("starmap", rows)
  let out = []
  let i = 0
  while i < len(rows) {
    let row = rows[i]
    _need_array("starmap", row)
    let arity = len(row)
    if arity == 0 {
      push(out, func())
    } else if arity == 1 {
      push(out, func(row[0]))
    } else if arity == 2 {
      push(out, func(row[0], row[1]))
    } else if arity == 3 {
      push(out, func(row[0], row[1], row[2]))
    } else if arity == 4 {
      push(out, func(row[0], row[1], row[2], row[3]))
    } else {
      error("itertools.starmap() supports rows with at most 4 values")
    }
    i = i + 1
  }
  return out
}

fn accumulate(items, func = nil, initial = nil) {
  _need_array("accumulate", items)
  if func != nil { _need_function("accumulate", func) }
  let out = []
  if len(items) == 0 {
    if initial != nil { push(out, initial) }
    return out
  }
  let acc = initial
  let i = 0
  if acc == nil {
    acc = items[0]
    i = 1
  }
  push(out, acc)
  while i < len(items) {
    if func == nil {
      acc = acc + items[i]
    } else {
      acc = func(acc, items[i])
    }
    push(out, acc)
    i = i + 1
  }
  return out
}

fn groupby(items, keyfn = nil) {
  _need_array("groupby", items)
  if keyfn != nil { _need_function("groupby", keyfn) }
  let groups = []
  let has_last = false
  let last_tag = ""
  let i = 0
  while i < len(items) {
    let key = items[i]
    if keyfn != nil { key = keyfn(items[i]) }
    let tag = type(key) + ":" + str(key)
    if has_last and tag == last_tag {
      push(groups[len(groups) - 1]["items"], items[i])
    } else {
      push(groups, {"key": key, "items": [items[i]]})
      has_last = true
      last_tag = tag
    }
    i = i + 1
  }
  return groups
}

fn _pools(a, b, c, d) {
  let pools = [a]
  if b != nil { push(pools, b) }
  if c != nil { push(pools, c) }
  if d != nil { push(pools, d) }
  return pools
}

fn zip(a, b = nil, c = nil, d = nil) {
  _need_array("zip", a)
  let pools = _pools(a, b, c, d)
  let i = 1
  while i < len(pools) {
    _need_array("zip", pools[i])
    i = i + 1
  }
  let shortest = len(pools[0])
  i = 1
  while i < len(pools) {
    if len(pools[i]) < shortest { shortest = len(pools[i]) }
    i = i + 1
  }
  let out = []
  let row_index = 0
  while row_index < shortest {
    let row = []
    i = 0
    while i < len(pools) {
      push(row, pools[i][row_index])
      i = i + 1
    }
    push(out, row)
    row_index = row_index + 1
  }
  return out
}

fn zip_longest(a, b = nil, c = nil, d = nil, fill = nil) {
  _need_array("zip_longest", a)
  let pools = _pools(a, b, c, d)
  let i = 1
  while i < len(pools) {
    _need_array("zip_longest", pools[i])
    i = i + 1
  }
  let longest = 0
  i = 0
  while i < len(pools) {
    if len(pools[i]) > longest { longest = len(pools[i]) }
    i = i + 1
  }
  let out = []
  let row_index = 0
  while row_index < longest {
    let row = []
    i = 0
    while i < len(pools) {
      if row_index < len(pools[i]) {
        push(row, pools[i][row_index])
      } else {
        push(row, fill)
      }
      i = i + 1
    }
    push(out, row)
    row_index = row_index + 1
  }
  return out
}

# ---------- kombinatorika ----------

fn product(arrays, repeat = 1) {
  _need_array("product", arrays)
  if repeat == nil { repeat = 1 }
  _need_count("product", repeat)
  let i = 0
  while i < len(arrays) {
    _need_array("product", arrays[i])
    i = i + 1
  }
  let pools = []
  let round = 0
  while round < repeat {
    i = 0
    while i < len(arrays) {
      push(pools, arrays[i])
      i = i + 1
    }
    round = round + 1
  }
  let out = []
  _product_build(pools, 0, [], out)
  return out
}

fn _product_build(pools, index, current, out) {
  if index >= len(pools) {
    push(out, _copy_array(current))
    return
  }
  let pool = pools[index]
  let i = 0
  while i < len(pool) {
    let next = _copy_array(current)
    push(next, pool[i])
    _product_build(pools, index + 1, next, out)
    i = i + 1
  }
}

fn _permute_build(items, r, used, current, out) {
  if len(current) == r {
    push(out, _copy_array(current))
    return
  }
  let i = 0
  while i < len(items) {
    if not used[i] {
      used[i] = true
      let next = _copy_array(current)
      push(next, items[i])
      _permute_build(items, r, used, next, out)
      used[i] = false
    }
    i = i + 1
  }
}

fn permutations(items, r = nil) {
  _need_array("permutations", items)
  let count = r
  if count == nil { count = len(items) }
  _need_count("permutations", count)
  if count > len(items) { return [] }
  let used = []
  let i = 0
  while i < len(items) {
    push(used, false)
    i = i + 1
  }
  let out = []
  _permute_build(items, count, used, [], out)
  return out
}

fn _combine_build(items, r, start, current, out) {
  if len(current) == r {
    push(out, _copy_array(current))
    return
  }
  let i = start
  while i < len(items) {
    let next = _copy_array(current)
    push(next, items[i])
    _combine_build(items, r, i + 1, next, out)
    i = i + 1
  }
}

fn combinations(items, r) {
  _need_array("combinations", items)
  _need_count("combinations", r)
  if r > len(items) { return [] }
  let out = []
  _combine_build(items, r, 0, [], out)
  return out
}

fn _combine_rep_build(items, r, start, current, out) {
  if len(current) == r {
    push(out, _copy_array(current))
    return
  }
  let i = start
  while i < len(items) {
    let next = _copy_array(current)
    push(next, items[i])
    _combine_rep_build(items, r, i, next, out)
    i = i + 1
  }
}

fn combinations_with_replacement(items, r) {
  _need_array("combinations_with_replacement", items)
  _need_count("combinations_with_replacement", r)
  let out = []
  _combine_rep_build(items, r, 0, [], out)
  return out
}
