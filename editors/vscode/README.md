# C+ Language Support for VS Code

Editor support for C+ (`.cp`) files.

## Features

- Highlights C+ keywords, built-in functions, numbers, strings, comments, and string interpolation.
- Uses `#` for line comments.
- Matches braces, brackets, and parentheses, and indents blocks.
- Associates `.cp` files with the C+ language mode.
- Checks syntax while editing and reports parser errors in the Problems panel.
- Completes C+ keywords, built-ins, standard modules, and functions declared in the current file.
- Suggests common block snippets such as `if`, `for range`, `try/catch`, and `try/finally`.

Syntax highlighting works by itself. Diagnostics require a C+ interpreter with `--check-stdin` in
`PATH`. To use a custom path, set `cplus.executable` in VS Code settings, for example:

```json
{
  "cplus.executable": "/home/user/Cplus/cplus"
}
```

Diagnostics run the parser only; the extension never executes the open script. They catch syntax
errors, not runtime errors, unknown variables, or missing imported modules. The current lexer also
ignores some unknown characters, so those may not be reported yet.

## Try it from this repository

1. Open this `editors/vscode` folder in VS Code.
2. Press `F5` to open an Extension Development Host.
3. Open a `.cp` file in that new window.

## Install from a VSIX

Install the packaging tool if needed, then package and install the extension:

```sh
npm install --global @vscode/vsce
cd editors/vscode
vsce package
code --install-extension ./*.vsix
```

Alternatively, in VS Code run **Extensions: Install from VSIX...** from the Command Palette and
select the generated `.vsix` file. To share the extension through the Marketplace, it must be
published separately by a Marketplace publisher.

## Scope

Autocomplete is a lightweight static provider, not a full language server. It suggests functions
declared in the current file but does not resolve project-specific imported module members.
