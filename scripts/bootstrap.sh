#!/usr/bin/env bash
set -euo pipefail

# ==============================================================================
# IMUS Platform-Aware Dependency Bootstrap (scripts/bootstrap.sh)
# ==============================================================================
# Detects OS/architecture/package manager, inspects installed dependencies,
# reports missing packages, and installs them ONLY with explicit user consent.
# Never silently runs sudo or modifies system directories.
# ==============================================================================

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

TS_VERSION="v0.24.7"
TSC_VERSION="v0.23.4"

CHECK_ONLY=0
AUTO_YES=0
WITH_TREESITTER=1
TS_PREFIX=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --check)
            CHECK_ONLY=1
            ;;
        -y|--yes)
            AUTO_YES=1
            ;;
        --without-treesitter)
            WITH_TREESITTER=0
            ;;
        --with-treesitter)
            WITH_TREESITTER=1
            ;;
        --prefix=*)
            TS_PREFIX="${1#--prefix=}"
            ;;
        --prefix)
            shift
            TS_PREFIX="${1:-}"
            ;;
        -h|--help)
            cat <<'EOF'
Usage: scripts/bootstrap.sh [OPTIONS]

Options:
  --check                 Inspect missing dependencies without installing anything
  -y, --yes               Explicitly authorize installing missing dependencies without prompting
  --without-treesitter    Skip optional Tree-sitter & tree-sitter-c installation
  --with-treesitter       Include Tree-sitter & tree-sitter-c (default)
  --prefix <DIR>          Install source-built Tree-sitter libs under <DIR> (default: Homebrew or /usr/local)
  -h, --help              Show this help message
EOF
            exit 0
            ;;
        *)
            echo "Error: unknown option '$1'" >&2
            exit 1
            ;;
    esac
    shift
done

OS_NAME="$(uname -s 2>/dev/null || echo UNKNOWN)"
ARCH_NAME="$(uname -m 2>/dev/null || echo UNKNOWN)"

confirm_action() {
    local prompt="$1"
    if [[ "$AUTO_YES" -eq 1 ]]; then
        return 0
    fi
    if [[ ! -t 0 ]]; then
        echo "Aborted: non-interactive shell and --yes was not passed. Re-run with --yes to authorize installation." >&2
        return 1
    fi
    printf "%s [y/N] " "$prompt"
    local reply=""
    read -r reply
    [[ "$reply" == "y" || "$reply" == "Y" || "$reply" == "yes" || "$reply" == "YES" ]]
}

run_priv() {
    if [[ "$(id -u)" -eq 0 ]]; then
        "$@"
    elif command -v sudo >/dev/null 2>&1; then
        sudo "$@"
    else
        echo "Error: root privileges required to run: $*" >&2
        echo "Re-run as root or install sudo." >&2
        return 1
    fi
}

build_tree_sitter_c_from_source() {
    local target_lib_dir="$1"
    local lib_ext="$2" # dylib or so
    local need_priv="$3"

    if ! command -v git >/dev/null 2>&1; then
        echo "Error: git is required to fetch tree-sitter-c ($TSC_VERSION)." >&2
        return 1
    fi

    local work_dir
    work_dir="$(mktemp -d)"
    trap 'rm -rf "$work_dir"' RETURN

    echo "==> Fetching tree-sitter-c ($TSC_VERSION)..."
    git clone --depth 1 --branch "$TSC_VERSION" https://github.com/tree-sitter/tree-sitter-c.git "$work_dir/tree-sitter-c"

    local out_lib="$work_dir/libtree-sitter-c.$lib_ext"
    if [[ "$lib_ext" == "dylib" ]]; then
        cc -fPIC -dynamiclib -O2 -I"$work_dir/tree-sitter-c/src" \
            -install_name "$target_lib_dir/libtree-sitter-c.dylib" \
            "$work_dir/tree-sitter-c/src/parser.c" -o "$out_lib"
    else
        cc -fPIC -shared -O2 -I"$work_dir/tree-sitter-c/src" \
            "$work_dir/tree-sitter-c/src/parser.c" -o "$out_lib"
    fi

    if [[ "$need_priv" -eq 1 ]]; then
        run_priv install -d "$target_lib_dir"
        run_priv install -m 0755 "$out_lib" "$target_lib_dir/libtree-sitter-c.$lib_ext"
        if [[ "$lib_ext" == "so" ]] && command -v ldconfig >/dev/null 2>&1; then
            run_priv ldconfig
        fi
    else
        install -d "$target_lib_dir"
        install -m 0755 "$out_lib" "$target_lib_dir/libtree-sitter-c.$lib_ext"
    fi
}

bootstrap_macos() {
    if ! command -v brew >/dev/null 2>&1; then
        echo "Error: Homebrew (brew) is not installed on macOS." >&2
        echo "Install Homebrew from https://brew.sh and re-run ./scripts/bootstrap.sh." >&2
        return 1
    fi

    local brew_prefix
    brew_prefix="$(brew --prefix)"
    local missing_brew=()
    local need_tsc=0

    if [[ ! -f "$(brew --prefix llvm 2>/dev/null || echo /nonexistent)/include/clang-c/Index.h" ]]; then
        missing_brew+=("llvm")
    fi
    if ! command -v python3 >/dev/null 2>&1; then
        missing_brew+=("python3")
    fi
    if [[ "$WITH_TREESITTER" -eq 1 ]]; then
        if [[ ! -f "$brew_prefix/include/tree_sitter/api.h" ]]; then
            missing_brew+=("tree-sitter")
        fi
        local tsc_dir="${TS_PREFIX:+$TS_PREFIX/lib}"
        tsc_dir="${tsc_dir:-$brew_prefix/lib}"
        if [[ ! -e "$brew_prefix/lib/libtree-sitter-c.dylib" && ! -e "$tsc_dir/libtree-sitter-c.dylib" ]]; then
            need_tsc=1
        fi
    fi

    if [[ ${#missing_brew[@]} -eq 0 && "$need_tsc" -eq 0 ]]; then
        echo "All macOS dependencies are already installed."
        return 0
    fi

    echo "Planned macOS dependency actions:"
    if [[ ${#missing_brew[@]} -gt 0 ]]; then
        echo "  - brew install ${missing_brew[*]}"
    fi
    if [[ "$need_tsc" -eq 1 ]]; then
        local tsc_dir="${TS_PREFIX:+$TS_PREFIX/lib}"
        tsc_dir="${tsc_dir:-$brew_prefix/lib}"
        echo "  - Build & install tree-sitter-c ($TSC_VERSION) -> $tsc_dir/libtree-sitter-c.dylib"
    fi

    if [[ "$CHECK_ONLY" -eq 1 ]]; then
        echo "(Check-only mode: no changes were made.)"
        return 0
    fi

    if ! confirm_action "Proceed with installing these macOS dependencies?"; then
        echo "Installation declined by user."
        return 1
    fi

    if [[ ${#missing_brew[@]} -gt 0 ]]; then
        brew install "${missing_brew[@]}"
    fi
    if [[ "$need_tsc" -eq 1 ]]; then
        local tsc_dir="${TS_PREFIX:+$TS_PREFIX/lib}"
        tsc_dir="${tsc_dir:-$brew_prefix/lib}"
        build_tree_sitter_c_from_source "$tsc_dir" "dylib" 0
    fi
}

bootstrap_debian() {
    local apt_pkgs=(build-essential clang llvm llvm-dev libclang-dev git ca-certificates curl python3)
    local need_ts=0
    local need_tsc=0
    local target_prefix="${TS_PREFIX:-/usr/local}"

    if [[ "$WITH_TREESITTER" -eq 1 ]]; then
        if [[ ! -f "$target_prefix/include/tree_sitter/api.h" && ! -f /usr/local/include/tree_sitter/api.h ]]; then
            need_ts=1
        fi
        if [[ ! -e "$target_prefix/lib/libtree-sitter-c.so" && ! -e /usr/local/lib/libtree-sitter-c.so ]]; then
            need_tsc=1
        fi
    fi

    echo "Planned Ubuntu/Debian dependency actions:"
    echo "  - apt-get install -y ${apt_pkgs[*]} (requires root/sudo)"
    if [[ "$need_ts" -eq 1 ]]; then
        echo "  - Build & install tree-sitter ($TS_VERSION) -> $target_prefix"
    fi
    if [[ "$need_tsc" -eq 1 ]]; then
        echo "  - Build & install tree-sitter-c ($TSC_VERSION) -> $target_prefix/lib/libtree-sitter-c.so"
    fi

    if [[ "$CHECK_ONLY" -eq 1 ]]; then
        echo "(Check-only mode: no changes were made.)"
        return 0
    fi

    if ! confirm_action "Proceed with installing these Ubuntu/Debian system dependencies?"; then
        echo "Installation declined by user."
        return 1
    fi

    run_priv apt-get update
    run_priv apt-get install -y "${apt_pkgs[@]}"

    local need_priv=0
    [[ ! -w "$target_prefix" ]] && need_priv=1

    if [[ "$need_ts" -eq 1 ]]; then
        local work_dir
        work_dir="$(mktemp -d)"
        git clone --depth 1 --branch "$TS_VERSION" https://github.com/tree-sitter/tree-sitter.git "$work_dir/tree-sitter"
        make -C "$work_dir/tree-sitter" -j
        if [[ "$need_priv" -eq 1 ]]; then
            run_priv make -C "$work_dir/tree-sitter" PREFIX="$target_prefix" install
            command -v ldconfig >/dev/null 2>&1 && run_priv ldconfig
        else
            make -C "$work_dir/tree-sitter" PREFIX="$target_prefix" install
        fi
        rm -rf "$work_dir"
    fi

    if [[ "$need_tsc" -eq 1 ]]; then
        build_tree_sitter_c_from_source "$target_prefix/lib" "so" "$need_priv"
    fi
}

bootstrap_alpine() {
    local apk_pkgs=(build-base clang clang-dev llvm llvm-dev git ca-certificates curl python3)
    if [[ "$WITH_TREESITTER" -eq 1 ]]; then
        apk_pkgs+=(tree-sitter-dev tree-sitter-c)
    fi

    echo "Planned Alpine Linux dependency actions:"
    echo "  - apk add ${apk_pkgs[*]} (requires root/sudo)"
    if [[ "$WITH_TREESITTER" -eq 1 ]]; then
        echo "  - Ensure /usr/lib/libtree-sitter-c.so symlink if /usr/lib/tree-sitter/c.so is used"
    fi

    if [[ "$CHECK_ONLY" -eq 1 ]]; then
        echo "(Check-only mode: no changes were made.)"
        return 0
    fi

    if ! confirm_action "Proceed with installing these Alpine Linux system dependencies?"; then
        echo "Installation declined by user."
        return 1
    fi

    run_priv apk add "${apk_pkgs[@]}"
    if [[ "$WITH_TREESITTER" -eq 1 && ! -e /usr/lib/libtree-sitter-c.so && -e /usr/lib/tree-sitter/c.so ]]; then
        run_priv ln -sf /usr/lib/tree-sitter/c.so /usr/lib/libtree-sitter-c.so
    fi
}

echo "==> Inspecting IMUS environment ($OS_NAME / $ARCH_NAME)..."
"$SCRIPT_DIR/doctor.sh" || true
echo ""

if [[ "$OS_NAME" == "Darwin" ]]; then
    bootstrap_macos
elif [[ "$OS_NAME" == "Linux" ]]; then
    if command -v apt-get >/dev/null 2>&1; then
        bootstrap_debian
    elif command -v apk >/dev/null 2>&1; then
        bootstrap_alpine
    else
        echo "Unsupported Linux distribution/package manager ($OS_NAME / $ARCH_NAME)." >&2
        echo "Please install manually: C11 clang, make, ar, llvm/libclang dev headers, python3, and optionally tree-sitter (>=0.22.0) + tree-sitter-c." >&2
        exit 2
    fi
else
    echo "Unsupported operating system: $OS_NAME ($ARCH_NAME)." >&2
    echo "Supported targets: macOS (Homebrew), Ubuntu/Debian (apt-get), Alpine Linux (apk)." >&2
    exit 2
fi
