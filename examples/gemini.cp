# Chatbot sederhana dengan Gemini API (butuh internet, libcurl, dan API key).
#   ./cplus examples/gemini.cp KUNCI_API
# Ketik "exit" atau tekan Ctrl+D untuk keluar.
import "http"
import "json"

let API_KEY = arg(0)       # atau tulis langsung: let API_KEY = "kunci-kamu"
let MODEL = "gemini-flash-lite-latest"

fn main() {
  if API_KEY == nil {
    print("Pemakaian: cplus examples/gemini.cp KUNCI_API")
    return nil
  }

  let url = "https://generativelanguage.googleapis.com/v1beta/models/${MODEL}:generateContent?key=${API_KEY}"

  while true {
    let user = input("You: ")
    if user == nil or user == "exit" { break }

    # json.quote memberi tanda kutip dan meng-escape teks pengguna
    let teks = json.quote(user)
    let body = "{\"contents\": [{\"parts\": [{\"text\": ${teks}}]}]}"

    try {
      let res = http.post_json(url, body)
      if res.ok {
        print("Gemini:", json.get(res.text, "candidates.0.content.parts.0.text"))
      } else {
        print("Error ${res.status_code}:", json.get(res.text, "error.message"))
      }
    } catch e {
      print("Gagal terhubung:", e)
    }
  }
}

main()
