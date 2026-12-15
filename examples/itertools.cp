# Modul itertools: operasi urutan, kombinatorika, dan iterator.
import "itertools"

print(itertools.chain([1, 2], [3, 4]))
print(itertools.chain_from_iterable([[1], [2, 3]]))
print(itertools.compress(["a", "b", "c"], [true, false, true]))
print(itertools.dropwhile(fn(x) { return x < 3 }, [1, 2, 3, 1]))
print(itertools.takewhile(fn(x) { return x < 3 }, [1, 2, 3, 1]))
print(itertools.filterfalse(fn(x) { return x < 3 }, [1, 2, 3, 1]))
print(itertools.islice([0, 1, 2, 3, 4, 5], 1, 5, 2))
print(itertools.pairwise([1, 2, 3]))
print(itertools.enumerate(["a", "b"], 10))
print(itertools.batched([1, 2, 3, 4, 5], 2))
print(itertools.starmap(fn(a, b) { return a * b }, [[2, 3], [4, 5]]))
print(itertools.accumulate([1, 2, 3, 4]))
print(itertools.accumulate([1, 2, 3], fn(a, b) { return a * b }, 2))

let groups = itertools.groupby(["a", "a", "b"])
print(len(groups), groups[0].key, len(groups[0].items), groups[1].key)

print(itertools.zip([1, 2, 3], ["a", "b"]))
print(itertools.zip_longest([1, 2], ["a"], nil, nil, "-"))
print(itertools.product([[1, 2], ["a", "b"]]))
print(itertools.permutations([1, 2, 3], 2))
print(itertools.combinations([1, 2, 3, 4], 2))
print(itertools.combinations_with_replacement([1, 2], 2))

let counter = itertools.count(10, 5)
print(counter.next(), counter.next(), counter.take(3))
let cyc = itertools.cycle(["x", "y"])
print(cyc.take(5))
let rep = itertools.repeat(7)
print(rep.to_array(4), itertools.repeat("z", 3))
