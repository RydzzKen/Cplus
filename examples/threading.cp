import "threading"

print("cpu >= 1: ${threading.cpu_count() >= 1}")

let main_id = threading.thread_id()
async fn worker_id() { return threading.thread_id() }
let t = worker_id()
print("thread berbeda: ${main_id != await t}")

let done = false
async fn tandai() { done = true }
let job = tandai()
threading.yield()
print("yield menjalankan coroutine lain: ${done}")
await job

threading.sleep(1)
print("sleep selesai: true")
