const vscode = require("vscode");
const { spawn } = require("child_process");

const KEYWORDS = [
  "let", "fn", "if", "else", "while", "for", "in", "return", "import",
  "export", "class", "extends", "super", "static", "async", "await",
  "try", "catch", "finally", "break", "continue", "and", "or", "not",
];

const HOOKS = [
  "__init__", "__str__", "__getattr__", "__setattr__", "__len__",
  "__getindex__", "__setindex__", "__enter__", "__exit__",
  "__eq__", "__ne__", "__hash__", "__lt__", "__le__", "__gt__", "__ge__",
  "__add__", "__sub__", "__mul__", "__truediv__", "__mod__",
  "__radd__", "__rsub__", "__rmul__", "__rtruediv__", "__rmod__",
  "__rlt__", "__rle__", "__rgt__", "__rge__", "__iter__",
];

const BUILTINS = [
  { name: "print", params: ["value"], detail: "Print values" },
  { name: "input", params: ["prompt"], detail: "Read one line from stdin" },
  { name: "int", params: ["value"], detail: "Convert to an integer" },
  { name: "str", params: ["value"], detail: "Convert to a string" },
  { name: "type", params: ["value"], detail: "Get the value type" },
  { name: "len", params: ["value"], detail: "Get string/array/dictionary length" },
  { name: "substr", params: ["string", "start", "count"], detail: "Get a substring" },
  { name: "argc", params: [], detail: "Get the script argument count" },
  { name: "arg", params: ["index"], detail: "Get a script argument" },
  { name: "range", params: ["stop"], detail: "Range for a for loop" },
  { name: "exit", params: ["code"], detail: "Stop the program with a status code" },
  { name: "raw_setattr", params: ["object", "name", "value"], detail: "Set an instance field without __setattr__ or property setter" },
  { name: "property", params: ["getter", "setter"], detail: "Create a property descriptor from getter and optional setter" },
  { name: "isinstance", params: ["value", "class"], detail: "Check whether a value is an instance of a class or subclass" },
  { name: "classof", params: ["value"], detail: "Get the class of an instance or a class itself" },
];

const MODULES = {
  math: [
    "abs(x)", "max(a, b)", "min(a, b)", "pow(base, exp)", "factorial(n)",
    "gcd(a, b)", "lcm(a, b)", "sign(x)", "clamp(x, lo, hi)", "is_even(n)",
    "is_odd(n)", "sqrt(n)", "is_prime(n)", "fib(n)",
  ],
  text: [
    "repeat(s, n)", "reverse(s)", "is_palindrome(s)", "pad_left(s, width, ch)",
    "starts_with(s, prefix)", "ends_with(s, suffix)", "index_of(s, sub)",
    "contains(s, sub)", "count(s, sub)",
  ],
  http: ["get(url)", "post(url, data)", "post_json(url, body)", "status()", "error()"],
  json: ["get(text, path)", "quote(text)", "write(path, value)"],
  env: ["load(path)", "try_load(path)"],
  shell: ["run(cmd)", "which(name)"],
  time: ["now()", "clock()", "sleep(seconds)", "sleep_ms(milliseconds)"],
  datetime: [
    "now()", "date([timestamp])", "time([timestamp])", "year([timestamp])",
    "month([timestamp])", "day([timestamp])", "hour([timestamp])",
    "minute([timestamp])", "second([timestamp])", "weekday([timestamp])",
    "yearday([timestamp])", "format(timestamp, format)", "make(y, m, d)",
    "parse(text)",
  ],
};

const SNIPPETS = [
  {
    label: "if block",
    insertText: "if ${1:condition} {\n\t$0\n}",
    detail: "C+ if statement",
  },
  {
    label: "for range",
    insertText: "for ${1:i} in range(${2:count}) {\n\t$0\n}",
    detail: "C+ range loop",
  },
  {
    label: "while block",
    insertText: "while ${1:condition} {\n\t$0\n}",
    detail: "C+ while loop",
  },
  {
    label: "try catch",
    insertText: "try {\n\t$1\n} catch ${2:e} {\n\t$0\n}",
    detail: "C+ error handling",
  },
  {
    label: "class",
    insertText: "class ${1:Name} {\n\tfn __init__(self${2:, value}) {\n\t\tself.${3:value} = ${3:value}\n\t}\n\t$0\n}",
    detail: "C+ class declaration",
  },
  {
    label: "class extends",
    insertText: "class ${1:Name} extends ${2:Base} {\n\t$0\n}",
    detail: "C+ class with inheritance",
  },
  {
    label: "static fn",
    insertText: "static fn ${1:name}(${2:args}) {\n\t$0\n}",
    detail: "C+ static class method",
  },
  {
    label: "property",
    insertText: "${1:name} = property(fn(self) {\n\treturn ${2:self._${1:name}}\n}, fn(self, value) {\n\tself._${1:name} = value\n})",
    detail: "C+ property descriptor",
  },
  {
    label: "try finally",
    insertText: "try {\n\t$1\n} finally {\n\t$0\n}",
    detail: "C+ cleanup block",
  },
];

let diagnostics;
let output;
const pendingChecks = new Map();
const runningChecks = new Map();

function sourcePath(document) {
  if (document.uri.scheme === "file") return document.uri.fsPath;
  return document.uri.path || document.uri.toString();
}

function clearCheck(uri) {
  const key = uri.toString();
  const timer = pendingChecks.get(key);
  if (timer) {
    clearTimeout(timer);
    pendingChecks.delete(key);
  }
  const process = runningChecks.get(key);
  if (process) {
    runningChecks.delete(key);
    process.kill();
  }
}

function scheduleCheck(document, delay = 300) {
  if (document.languageId !== "cplus") return;

  const key = document.uri.toString();
  clearCheck(document.uri);
  const timer = setTimeout(() => {
    pendingChecks.delete(key);
    checkDocument(document);
  }, delay);
  pendingChecks.set(key, timer);
}

function diagnosticRange(document, oneBasedLine) {
  const line = Math.max(0, Math.min(document.lineCount - 1, oneBasedLine - 1));
  return new vscode.Range(line, 0, line, document.lineAt(line).text.length);
}

function addDiagnostic(document, message, severity, code) {
  const diagnostic = new vscode.Diagnostic(
    diagnosticRange(document, 1),
    message,
    severity,
  );
  diagnostic.source = "C+";
  diagnostic.code = code;
  diagnostics.set(document.uri, [diagnostic]);
}

function checkDocument(document) {
  const key = document.uri.toString();
  const version = document.version;
  const executable = vscode.workspace
    .getConfiguration("cplus", document.uri)
    .get("executable", "cplus");
  const fileName = sourcePath(document);
  const workspace = vscode.workspace.getWorkspaceFolder(document.uri);
  const cwd = workspace
    ? workspace.uri.fsPath
    : document.uri.scheme === "file"
      ? require("path").dirname(document.uri.fsPath)
      : undefined;

  let child;
  try {
    child = spawn(executable, ["--check-stdin", fileName], {
      cwd,
      windowsHide: true,
      stdio: ["pipe", "ignore", "pipe"],
    });
  } catch (error) {
    addDiagnostic(
      document,
      `Cannot start the C+ checker: ${error.message}. Set cplus.executable to the interpreter path.`,
      vscode.DiagnosticSeverity.Warning,
      "checker-unavailable",
    );
    return;
  }

  runningChecks.set(key, child);
  const isCurrent = () => runningChecks.get(key) === child;
  let stderr = "";
  let spawnError = null;

  child.stderr.setEncoding("utf8");
  child.stderr.on("data", chunk => { stderr += chunk; });
  child.stdin.on("error", () => {});

  child.on("error", error => {
    spawnError = error;
    if (!isCurrent() || document.version !== version) return;
    runningChecks.delete(key);
    output.appendLine(`Could not start "${executable}": ${error.message}`);
    addDiagnostic(
      document,
      `Cannot run the C+ checker: ${error.message}. Set cplus.executable to the interpreter path.`,
      vscode.DiagnosticSeverity.Warning,
      "checker-unavailable",
    );
  });

  child.on("close", code => {
    if (!isCurrent()) return;
    runningChecks.delete(key);
    if (spawnError || document.version !== version) return;

    if (code === 0) {
      diagnostics.set(document.uri, []);
      return;
    }

    const match = stderr.match(/Parse error line\s+(\d+):\s*([^\r\n]*)/);
    const oneBasedLine = match ? Number(match[1]) : 1;
    const message = match
      ? match[2].trim()
      : (stderr.trim().split(/\r?\n/, 1)[0] || `C+ syntax check failed (exit ${code}).`);
    const diagnostic = new vscode.Diagnostic(
      diagnosticRange(document, oneBasedLine),
      message,
      vscode.DiagnosticSeverity.Error,
    );
    diagnostic.source = "C+ parser";
    diagnostic.code = "syntax-error";
    diagnostics.set(document.uri, [diagnostic]);
  });

  child.stdin.end(document.getText());
}

function functionSnippet(name, params) {
  if (params.length === 0) return new vscode.SnippetString(`${name}()$0`);
  const argumentsText = params
    .map((param, index) => `\${${index + 1}:${param}}`)
    .join(", ");
  return new vscode.SnippetString(`${name}(${argumentsText})$0`);
}

function functionCompletion(name, params, detail, label = `${name}(${params.join(", ")})`) {
  const item = new vscode.CompletionItem(label, vscode.CompletionItemKind.Function);
  item.detail = detail;
  item.insertText = functionSnippet(name, params);
  return item;
}

function provideCompletions(document, position) {
  const linePrefix = document.lineAt(position.line).text.slice(0, position.character);

  const importMatch = linePrefix.match(/\bimport\s+"?([A-Za-z_][A-Za-z0-9_]*)?$/);
  if (importMatch) {
    return Object.keys(MODULES).map(name => {
      const item = new vscode.CompletionItem(name, vscode.CompletionItemKind.Module);
      item.detail = "C+ standard module";
      return item;
    });
  }

  const memberMatch = linePrefix.match(/\b([A-Za-z_][A-Za-z0-9_]*)\.([A-Za-z_][A-Za-z0-9_]*)?$/);
  if (memberMatch && MODULES[memberMatch[1]]) {
    return MODULES[memberMatch[1]].map(signature => {
      const open = signature.indexOf("(");
      const name = open < 0 ? signature : signature.slice(0, open);
      const parameters = open < 0
        ? []
        : signature.slice(open + 1, signature.lastIndexOf(")"))
          .split(",")
          .map(param => param.trim())
          .filter(Boolean);
      return functionCompletion(
        name,
        parameters,
        `${memberMatch[1]} standard module`,
        signature,
      );
    });
  }

  const items = KEYWORDS.map(word => {
    const item = new vscode.CompletionItem(word, vscode.CompletionItemKind.Keyword);
    item.detail = "C+ keyword";
    return item;
  });

  for (const literal of ["true", "false", "nil"]) {
    items.push(new vscode.CompletionItem(literal, vscode.CompletionItemKind.Constant));
  }

  for (const builtin of BUILTINS) {
    items.push(functionCompletion(
      builtin.name,
      builtin.params,
      `C+ built-in: ${builtin.detail}`,
    ));
  }

  for (const hook of HOOKS) {
    const item = new vscode.CompletionItem(hook, vscode.CompletionItemKind.Method);
    item.detail = "C+ instance hook";
    items.push(item);
  }

  for (const name of Object.keys(MODULES)) {
    const item = new vscode.CompletionItem(name, vscode.CompletionItemKind.Module);
    item.detail = "C+ standard module";
    items.push(item);
  }

  const functions = /\bfn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(([^)]*)\)/g;
  let match;
  while ((match = functions.exec(document.getText())) !== null) {
    const params = match[2].split(",").map(param => param.trim()).filter(Boolean);
    items.push(functionCompletion(match[1], params, "Function in this file"));
  }

  for (const snippet of SNIPPETS) {
    const item = new vscode.CompletionItem(snippet.label, vscode.CompletionItemKind.Snippet);
    item.detail = snippet.detail;
    item.insertText = new vscode.SnippetString(snippet.insertText);
    items.push(item);
  }

  return items;
}

function activate(context) {
  diagnostics = vscode.languages.createDiagnosticCollection("cplus");
  output = vscode.window.createOutputChannel("C+");
  context.subscriptions.push(diagnostics, output);

  context.subscriptions.push(
    vscode.languages.registerCompletionItemProvider(
      { language: "cplus" },
      { provideCompletionItems: provideCompletions },
      ".",
    ),
    vscode.workspace.onDidOpenTextDocument(document => scheduleCheck(document, 0)),
    vscode.workspace.onDidChangeTextDocument(event => scheduleCheck(event.document)),
    vscode.workspace.onDidSaveTextDocument(document => scheduleCheck(document, 0)),
    vscode.workspace.onDidCloseTextDocument(document => {
      clearCheck(document.uri);
      diagnostics.delete(document.uri);
    }),
    vscode.workspace.onDidChangeConfiguration(event => {
      if (!event.affectsConfiguration("cplus.executable")) return;
      for (const document of vscode.workspace.textDocuments)
        scheduleCheck(document, 0);
    }),
  );

  for (const document of vscode.workspace.textDocuments)
    scheduleCheck(document, 0);
}

function deactivate() {
  for (const timer of pendingChecks.values()) clearTimeout(timer);
  for (const process of runningChecks.values()) process.kill();
  pendingChecks.clear();
  runningChecks.clear();
}

module.exports = { activate, deactivate };
