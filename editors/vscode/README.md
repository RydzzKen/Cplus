# C+ Language Support for VS Code

Syntax highlighting and basic editing support for C+ (`.cp`) files. This is a declarative VS Code
extension; it does not require the C+ interpreter to be installed.

## Features

- Highlights C+ keywords, built-in functions, numbers, strings, comments, and string interpolation.
- Uses `#` for line comments.
- Matches braces, brackets, and parentheses, and indents blocks.
- Associates `.cp` files with the C+ language mode.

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

This first version provides syntax highlighting and editor basics only. It does not provide
autocomplete, linting, or runtime diagnostics.
