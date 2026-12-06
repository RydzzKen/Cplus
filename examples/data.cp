# Array, dictionary, float, .env, dan penulisan JSON.
import "env"
import "json"

let config = env.load("examples/sample.env")
let scores = [9.5, 8.75, 10.0]
let student = {
  "name": config["APP_NAME"],
  "scores": scores,
  "passed": true
}

scores[0] = 9.75
student["active"] = true
print(student.name, scores[0], len(scores))
json.write(arg(0) or "data.json", student)
