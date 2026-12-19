# Modul argparse: parser argumen CLI bawaan.
import "argparse"

let p = argparse.create("Demo argparse C+")
argparse.add(p, "--nama", {
  "short": "-n",
  "default": "Anonim",
  "help": "nama pengguna"
})
argparse.add(p, "--umur", {
  "type": "int",
  "help": "umur (tahun)"
})
argparse.add(p, "--verbose", {
  "type": "bool",
  "help": "tampilkan detail"
})

let r = argparse.parse(p)
let v = r["values"]
print("Halo,", v["--nama"] + "!")
if v["--umur"] != nil {
  print("Umur:", str(v["--umur"]))
}
print("Verbose:", v["--verbose"])
print("Argumen lain:", r["args"])
