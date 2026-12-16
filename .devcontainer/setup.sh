#!/usr/bin/env bash
set -euo pipefail

sudo apt-get update
sudo apt-get install -y libclang-dev libtree-sitter-dev tree-sitter-c-src

parser_source="$(dpkg-query -L tree-sitter-c-src | grep -m1 -E '/parser/src/parser\.c$' || true)"
if [[ -z "$parser_source" ]]; then
    echo "Could not locate Tree-sitter C parser source from tree-sitter-c-src." >&2
    exit 1
fi

library_file="$(mktemp)"
trap 'rm -f "$library_file"' EXIT
cc -fPIC -shared "$parser_source" -o "$library_file"
sudo install -m 0644 "$library_file" /usr/local/lib/libtree-sitter-c.so
sudo ldconfig
