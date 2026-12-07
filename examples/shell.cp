# Contoh modul shell: jalankan perintah lewat /bin/sh dan tangkap hasilnya
import "shell"

let r = shell.run("printf 'halo dari shell'")
print(r.out)              # stdout
print(r.status, r.ok)     # 0 true

# exit code selain 0 bukan error: periksa status/ok
let gagal = shell.run("printf 'ada masalah' >&2; exit 3")
print(gagal.status, gagal.ok)
print(gagal.err)          # stderr

print(shell.which("sh") != nil)
