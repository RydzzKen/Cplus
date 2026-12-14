# Modul logging: level, logger instance, handler, dan field terstruktur.
import "logging"

let seen = []
let log = logging.get_logger("demo", {"console": false})
log.add_handler(fn(event) {
  push(seen, event["level_name"] + "|" + event["logger"] + "|" + event["message"] + "|" + str(event["fields"]["port"]))
})

log.info("start", {"port": 9000})
log.set_level("error")
log.info("hidden", {"port": 1})
log.error("stop", {"port": 9001})

print(len(seen))
print(seen[0])
print(seen[1])
print(log.get_level())
print(log.name)
print(logging.level("debug"), logging.level("critical"))
