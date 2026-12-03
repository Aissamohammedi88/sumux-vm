cat << 'EOF' > ~/fix_theia.sh
#!/usr/bin/env bash
set -euo pipefail

THEIA_DIR="$HOME/sumuxVM/theia"
EXT_DIR="$THEIA_DIR/sumuxvm-px32"

echo "== 1/3 Création de l'extension PX32 dans Theia =="
mkdir -p "$EXT_DIR/syntaxes"

cat << 'JSON' > "$EXT_DIR/package.json"
{
  "name": "sumuxvm-px32",
  "displayName": "PX32 & SumuxVM Language",
  "version": "1.0.0",
  "publisher": "nexus",
  "engines": {
    "vscode": "^1.60.0"
  },
  "categories": ["Programming Languages"],
  "contributes": {
    "languages": [
      {
        "id": "px32",
        "aliases": ["PX32 Assembly", "px32", "sumux"],
        "extensions": [".px32", ".smx", ".asm"]
      }
    ],
    "grammars": [
      {
        "language": "px32",
        "scopeName": "source.px32",
        "path": "./syntaxes/px32.tmLanguage.json"
      }
    ]
  }
}
JSON

cat << 'JSON' > "$EXT_DIR/syntaxes/px32.tmLanguage.json"
{
  "$schema": "https://raw.githubusercontent.com/martinring/tmlanguage/master/tmlanguage.json",
  "name": "PX32 Assembly",
  "scopeName": "source.px32",
  "patterns": [
    {
      "name": "comment.line.semicolon.px32",
      "match": "(;|//).*$"
    },
    {
      "name": "keyword.control.instruction.px32",
      "match": "\\b(?i)(NOP|HALT|LOAD|STORE|MOV|ADD|SUB|MUL|DIV|AND|OR|XOR|NOT|JMP|JZ|JNZ|CALL|RET|PUSH|POP|IN|OUT|TENSOR|SILICON|JIT)\\b"
    },
    {
      "name": "variable.language.register.px32",
      "match": "\\b(?i)(R[0-9]|R1[0-5]|SP|BP|PC|FLAGS|ACC)\\b"
    },
    {
      "name": "constant.numeric.hex.px32",
      "match": "\\b0x[0-9a-fA-F]+\\b"
    },
    {
      "name": "constant.numeric.dec.px32",
      "match": "\\b[0-9]+\\b"
    }
  ]
}
JSON

echo "== 2/3 Résolution Yarn =="
cd "$THEIA_DIR"
yarn install --network-timeout 600000

echo "== 3/3 Build et Lancement Theia =="
yarn theia build || yarn build
yarn theia start "$HOME/sumuxVM/workspace" --hostname 0.0.0.0 --port 3000
EOF

chmod +x ~/fix_theia.sh && ~/fix_theia.sh
