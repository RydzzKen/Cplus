# Modul process: output mentah tanpa newline, plus float()/ord()/text.chars().
import "process"
import "text"

process.write("tanpa")
process.write(" newline")
process.write("\n")
process.flush()

let huruf = text.chars("🎧🎶~")
print(len(huruf), huruf[0] == "🎧", huruf[1] == "🎶", huruf[2] == "~")

let f = float
print(f("0.5"), f(" 2.5e2 "), f("bukan") == nil, type(f(3)))
print(ord("A"), ord("") == nil, type(ord("é")))
