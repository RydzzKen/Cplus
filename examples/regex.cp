# Modul regex (POSIX ERE): match, search, find_all, replace, dan split.
import "regex"

let m = regex.search("a(b+)c", "xxabbbczz")
print(m.text, m.index)
print(m.groups[0], m.groups[1])

print(regex.match("^[0-9]+$", "123") != nil)
print(regex.match("^[0-9]+$", "12a") != nil)

let angka = regex.find_all("[0-9]+", "a12b345")
print(len(angka), angka[0].text, angka[0].index, angka[1].text)

print(regex.replace("a+", "caaab", "X"))
print(regex.replace("([a-z]+)-([0-9]+)", "abc-42", "$2:$1"))
print(regex.replace("a", "aaa", "$$"))

let bagian = regex.split("[0-9]+", "a12b345c")
print(len(bagian), bagian[0], bagian[1], bagian[2])
print(regex.match("^a", "A", "i") != nil)
