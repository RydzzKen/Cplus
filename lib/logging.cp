# logging: structured logging in pure C+.
#
#   import "logging"
#
#   let log = logging.get_logger("app")
#   log.info("server started", {"port": 8080})
#   log.set_level("warning")
#   log.debug("tidak akan tampil")
#
# Setiap logger punya level sendiri dan daftar handler. Handler bawaan menulis
# ke stderr; tambahkan file handler atau handler fungsi sendiri bila perlu.
# Modul ini memakai primitif yang sudah ada (process, fs, datetime, time),
# jadi tidak butuh driver native.

import "time"
import "datetime"
import "fs"
import "process"
import "text"

let LEVELS = {
  "DEBUG": 10,
  "INFO": 20,
  "WARNING": 30,
  "ERROR": 40,
  "CRITICAL": 50
}

# Level default untuk logger baru; diubah lewat logging.basic_config().
let config = {"level": 20}

fn upper(s) {
  let out = ""
  for ch in text.chars(s) {
    let c = ord(ch)
    if c >= 97 and c <= 122 {
      out = out + chr(c - 32)
    } else {
      out = out + ch
    }
  }
  return out
}

fn normalize_level(level) {
  if type(level) == "number" {
    if level < 10 or level > 50 {
      error("logging: level number must be 10..50")
    }
    return level
  }
  if type(level) != "string" {
    error("logging: level must be a name or a number")
  }
  let name = upper(level)
  let value = LEVELS[name]
  if value == nil {
    error("logging: unknown level '" + level + "'")
  }
  return value
}

fn level_name(n) {
  if n >= 50 { return "CRITICAL" }
  if n >= 40 { return "ERROR" }
  if n >= 30 { return "WARNING" }
  if n >= 20 { return "INFO" }
  return "DEBUG"
}

fn field_text(value) {
  if type(value) != "string" {
    return str(value)
  }
  let needs_quotes = text.contains(value, " ") or text.contains(value, "\t") or text.contains(value, "\"") or text.contains(value, "=")
  if needs_quotes {
    return "\"" + text.replace(value, "\"", "\\\"") + "\""
  }
  return value
}

fn format_event(event) {
  let line = event["time"] + " [" + event["level_name"] + "]"
  if event["logger"] != "" {
    line = line + " " + event["logger"]
  }
  line = line + ": " + event["message"]
  let fields = event["fields"]
  if fields != nil {
    for key in fields {
      line = line + " " + key + "=" + field_text(fields[key])
    }
  }
  return line
}

fn console_handler(event) {
  process.write_err(format_event(event) + "\n")
}

fn file_handler(path) {
  fn handler(event) {
    fs.append(path, format_event(event) + "\n")
  }
  return handler
}

# logging.get_logger([name[, opts]])
#   opts: {"console": false} untuk mematikan handler stderr,
#         {"level": "DEBUG"} untuk level awal selain config.
fn get_logger(name = "", opts = nil) {
  if type(name) != "string" {
    error("logging: logger name must be a string")
  }
  if opts != nil and type(opts) != "dictionary" {
    error("logging: options must be a dictionary")
  }

  let initial = config["level"]
  if opts != nil and opts["level"] != nil {
    initial = normalize_level(opts["level"])
  }

  let state = {"name": name, "level": initial, "handlers": []}
  let show_console = true
  if opts != nil and opts["console"] == false {
    show_console = false
  }
  if show_console {
    push(state["handlers"], console_handler)
  }

  let logger = {}
  logger["name"] = name

  fn set_level(level) {
    state["level"] = normalize_level(level)
  }
  fn get_level() {
    return state["level"]
  }
  fn is_enabled(level) {
    return normalize_level(level) >= state["level"]
  }
  fn add_handler(handler) {
    if type(handler) != "function" {
      error("logging: handler must be a function")
    }
    push(state["handlers"], handler)
  }
  fn add_file(path) {
    if type(path) != "string" {
      error("logging: file path must be a string")
    }
    push(state["handlers"], file_handler(path))
  }
  fn log(level, message, fields = nil) {
    let n = normalize_level(level)
    if n < state["level"] {
      return nil
    }
    if fields != nil and type(fields) != "dictionary" {
      error("logging: fields must be a dictionary")
    }
    let event = {
      "time": datetime.format(time.now(), "%Y-%m-%d %H:%M:%S"),
      "level": n,
      "level_name": level_name(n),
      "logger": state["name"],
      "message": str(message),
      "fields": fields
    }
    for handler in state["handlers"] {
      handler(event)
    }
    return nil
  }
  fn debug(message, fields = nil) { return log(10, message, fields) }
  fn info(message, fields = nil) { return log(20, message, fields) }
  fn warning(message, fields = nil) { return log(30, message, fields) }
  fn error_(message, fields = nil) { return log(40, message, fields) }
  fn critical(message, fields = nil) { return log(50, message, fields) }

  logger["set_level"] = set_level
  logger["get_level"] = get_level
  logger["is_enabled"] = is_enabled
  logger["add_handler"] = add_handler
  logger["add_file"] = add_file
  logger["log"] = log
  logger["debug"] = debug
  logger["info"] = info
  logger["warning"] = warning
  logger["error"] = error_
  logger["critical"] = critical
  return logger
}

# logging.basic_config([level]) mengatur level default logger baru dan
# mengembalikan root logger.
fn basic_config(level = "INFO") {
  config["level"] = normalize_level(level)
  return get_logger("")
}

fn level(name) {
  return normalize_level(name)
}
