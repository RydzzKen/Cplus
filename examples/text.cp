# Modul text: trim, split, dan replace.
import "text"

let bagian = text.split("satu,dua,,tiga", ",")
print(len(bagian), bagian[0], bagian[1], "[" + bagian[2] + "]", bagian[3] == "")

print("[" + text.trim("  halo \t") + "]")
print(text.replace("satu dua satu", "satu", "1"))

let ekor = text.split("a--b--", "--")
print(len(ekor), ekor[2] == "")
