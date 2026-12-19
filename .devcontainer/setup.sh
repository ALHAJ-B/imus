#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
REQ_FILE="$REPO_ROOT/requirements.txt"

if [[ ! -f "$REQ_FILE" ]]; then
    echo "Error: requirements.txt not found at $REQ_FILE" >&2
    exit 1
fi

SUDO=""
if [[ "$(id -u)" -ne 0 ]]; then
    SUDO="sudo"
fi

APT_PKGS=()
TS_VERSION="v0.24.7"
TSC_VERSION="v0.23.4"

while IFS= read -r raw_line || [[ -n "$raw_line" ]]; do
    line="${raw_line%%#*}"
    line="${line#"${line%%[![:space:]]*}"}"
    line="${line%"${line##*[![:space:]]}"}"
    [[ -z "$line" ]] && continue

    case "$line" in
        tree-sitter==*)
            TS_VERSION="${line#tree-sitter==}"
            ;;
        tree-sitter-c==*)
            TSC_VERSION="${line#tree-sitter-c==}"
            ;;
        *==*)
            echo "Warning: ignoring unrecognized pinned entry '$line'" >&2
            ;;
        *)
            APT_PKGS+=("$line")
            ;;
    esac
done < "$REQ_FILE"

if command -v apt-get >/dev/null 2>&1; then
    echo "==> Installing Ubuntu/Debian packages from requirements.txt..."
    $SUDO apt-get update
    # Remove Ubuntu's older 0.20.x tree-sitter packages if present so /usr/local wins cleanly
    $SUDO apt-get remove -y libtree-sitter-dev tree-sitter-c-src 2>/dev/null || true
    $SUDO apt-get autoremove -y
    $SUDO apt-get install -y "${APT_PKGS[@]}"

    WORK_DIR="$(mktemp -d)"
    trap 'rm -rf "$WORK_DIR"' EXIT

    echo "==> Building & installing tree-sitter (${TS_VERSION})..."
    git clone --depth 1 --branch "$TS_VERSION" https://github.com/tree-sitter/tree-sitter.git "$WORK_DIR/tree-sitter"
    make -C "$WORK_DIR/tree-sitter" -j
    $SUDO make -C "$WORK_DIR/tree-sitter" install

    echo "==> Building & installing tree-sitter-c (${TSC_VERSION})..."
    git clone --depth 1 --branch "$TSC_VERSION" https://github.com/tree-sitter/tree-sitter-c.git "$WORK_DIR/tree-sitter-c"
    cc -fPIC -shared -O2 -I"$WORK_DIR/tree-sitter-c/src" "$WORK_DIR/tree-sitter-c/src/parser.c" -o "$WORK_DIR/libtree-sitter-c.so"
    $SUDO install -d /usr/local/lib
    $SUDO install -m 0644 "$WORK_DIR/libtree-sitter-c.so" /usr/local/lib/libtree-sitter-c.so
    $SUDO ldconfig

    echo "==> Setup complete! Run: make clean && make test_all"
elif command -v apk >/dev/null 2>&1; then
    echo "==> Installing Alpine Linux packages..."
    $SUDO apk add build-base clang clang-dev llvm llvm-dev \
        tree-sitter-dev tree-sitter-c git ca-certificates curl python3 nodejs
    if [[ ! -e /usr/lib/libtree-sitter-c.so && -e /usr/lib/tree-sitter/c.so ]]; then
        $SUDO ln -sf /usr/lib/tree-sitter/c.so /usr/lib/libtree-sitter-c.so
    fi
    echo "==> Setup complete! Run: make clean && make test_all"
else
    echo "Unsupported package manager (expected apt-get or apk)." >&2
    exit 1
fi
