#!/usr/bin/env bash
set -euo pipefail

# ==============================================================================
# IMUS Environment Diagnostics (doctor.sh)
# ==============================================================================
# Verifies compiler, mandatory and optional dependencies, build configuration,
# runtime resources, and installed IMUS binaries.
# Distinguishes OK, MISSING, INCOMPATIBLE, UNKNOWN, and NONE explicitly.
# ==============================================================================

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

CHECK_PREFIX=""
JSON_MODE=0
STRICT_TS=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --prefix=*)
            CHECK_PREFIX="${1#--prefix=}"
            ;;
        --prefix)
            shift
            CHECK_PREFIX="${1:-}"
            ;;
        --json)
            JSON_MODE=1
            ;;
        --require-treesitter)
            STRICT_TS=1
            ;;
        -h|--help)
            cat <<'EOF'
Usage: scripts/doctor.sh [OPTIONS]

Options:
  --prefix <DIR>          Also inspect an IMUS installation at <DIR>
  --require-treesitter    Treat missing/incompatible Tree-sitter as an error
  --json                  Emit machine-readable JSON summary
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
DISTRO_ID="NONE"
PKG_MGR="NONE"

if [[ "$OS_NAME" == "Darwin" ]]; then
    DISTRO_ID="macos"
    if command -v brew >/dev/null 2>&1; then
        PKG_MGR="brew"
    fi
elif [[ "$OS_NAME" == "Linux" ]]; then
    if [[ -r /etc/os-release ]]; then
        # shellcheck disable=SC1091
        DISTRO_ID="$(. /etc/os-release && echo "${ID:-UNKNOWN}")"
    else
        DISTRO_ID="UNKNOWN"
    fi
    if command -v apt-get >/dev/null 2>&1; then
        PKG_MGR="apt-get"
    elif command -v apk >/dev/null 2>&1; then
        PKG_MGR="apk"
    elif command -v dnf >/dev/null 2>&1; then
        PKG_MGR="dnf"
    elif command -v pacman >/dev/null 2>&1; then
        PKG_MGR="pacman"
    fi
fi

# Version comparison: returns 0 if $1 >= $2 (numeric dot-separated)
ver_ge() {
    local a="$1" b="$2"
    [[ "$a" == "$b" ]] && return 0
    local IFS=.
    # shellcheck disable=SC2206
    local va=($a) vb=($b)
    local i
    for ((i=0; i<${#vb[@]}; i++)); do
        local na="${va[i]:-0}"
        local nb="${vb[i]:-0}"
        na="${na%%[^0-9]*}"
        nb="${nb%%[^0-9]*}"
        na="${na:-0}"
        nb="${nb:-0}"
        if ((10#$na > 10#$nb)); then return 0; fi
        if ((10#$na < 10#$nb)); then return 1; fi
    done
    return 0
}

MANDATORY_FAILURES=0
OPTIONAL_MISSING=0
JSON_ITEMS=()

record_check() {
    local name="$1" req="$2" status="$3" version="$4" detail="$5" fix="$6"
    if [[ "$req" == "mandatory" && ( "$status" == "MISSING" || "$status" == "INCOMPATIBLE" ) ]]; then
        MANDATORY_FAILURES=$((MANDATORY_FAILURES + 1))
    elif [[ "$req" == "optional" && ( "$status" == "MISSING" || "$status" == "INCOMPATIBLE" ) ]]; then
        OPTIONAL_MISSING=$((OPTIONAL_MISSING + 1))
    fi

    if [[ "$JSON_MODE" -eq 1 ]]; then
        local esc_detail="${detail//\\/\\\\}"
        esc_detail="${esc_detail//\"/\\\"}"
        local esc_fix="${fix//\\/\\\\}"
        esc_fix="${esc_fix//\"/\\\"}"
        JSON_ITEMS+=("{\"name\":\"$name\",\"requirement\":\"$req\",\"status\":\"$status\",\"version\":\"$version\",\"detail\":\"$esc_detail\",\"fix\":\"$esc_fix\"}")
    else
        printf "  %-22s %-10s %-13s %-12s %s\n" "$name" "$req" "$status" "$version" "$detail"
        if [[ -n "$fix" && ( "$status" == "MISSING" || "$status" == "INCOMPATIBLE" ) ]]; then
            printf "    -> Fix: %s\n" "$fix"
        fi
    fi
}

if [[ "$JSON_MODE" -eq 0 ]]; then
    echo "================================================================================"
    echo "IMUS Environment Doctor"
    echo "Platform: $OS_NAME ($DISTRO_ID) / $ARCH_NAME | Package Manager: $PKG_MGR"
    echo "================================================================================"
    printf "  %-22s %-10s %-13s %-12s %s\n" "Component" "Kind" "Status" "Version" "Details"
    printf "  %-22s %-10s %-13s %-12s %s\n" "----------------------" "----------" "-------------" "------------" "----------------------------------"
fi

# 1. C11 Compiler
CC_BIN="${CC:-clang}"
if command -v "$CC_BIN" >/dev/null 2>&1; then
    CC_VER_RAW="$("$CC_BIN" --version 2>/dev/null | head -n 1 || true)"
    CC_VER="$(echo "$CC_VER_RAW" | grep -oE '[0-9]+\.[0-9]+(\.[0-9]+)?' | head -n 1 || true)"
    CC_VER="${CC_VER:-UNKNOWN}"
    record_check "C Compiler ($CC_BIN)" "mandatory" "OK" "$CC_VER" "$(command -v "$CC_BIN")" ""
else
    record_check "C Compiler ($CC_BIN)" "mandatory" "MISSING" "NONE" "No C11 compiler found in PATH" "Install clang (macOS: xcode-select --install / brew install llvm; Debian/Ubuntu: apt install clang; Alpine: apk add clang)"
fi

# 2. GNU Make & ar
if command -v make >/dev/null 2>&1; then
    MAKE_VER="$(make --version 2>/dev/null | head -n 1 | grep -oE '[0-9]+\.[0-9]+(\.[0-9]+)?' | head -n 1 || true)"
    record_check "make" "mandatory" "OK" "${MAKE_VER:-UNKNOWN}" "$(command -v make)" ""
else
    record_check "make" "mandatory" "MISSING" "NONE" "make not found in PATH" "Install make (build-essential / build-base / Xcode CLI tools)"
fi

if command -v ar >/dev/null 2>&1; then
    record_check "ar (archiver)" "mandatory" "OK" "UNKNOWN" "$(command -v ar)" ""
else
    record_check "ar (archiver)" "mandatory" "MISSING" "NONE" "ar not found in PATH" "Install binutils / build-essential / build-base"
fi

# 3. LLVM / libclang
LLVM_INC=""
LLVM_LIB=""
LLVM_VER="UNKNOWN"
CLANG_RES_DIR="NONE"

if [[ "$OS_NAME" == "Darwin" ]]; then
    BREW_LLVM=""
    if command -v brew >/dev/null 2>&1; then
        BREW_LLVM="$(brew --prefix llvm 2>/dev/null || true)"
    fi
    [[ -z "$BREW_LLVM" && -d /opt/homebrew/opt/llvm ]] && BREW_LLVM="/opt/homebrew/opt/llvm"
    [[ -z "$BREW_LLVM" && -d /usr/local/opt/llvm ]] && BREW_LLVM="/usr/local/opt/llvm"
    if [[ -n "$BREW_LLVM" && -f "$BREW_LLVM/include/clang-c/Index.h" ]]; then
        LLVM_INC="$BREW_LLVM/include"
        LLVM_LIB="$BREW_LLVM/lib"
        if [[ -x "$BREW_LLVM/bin/llvm-config" ]]; then
            LLVM_VER="$("$BREW_LLVM/bin/llvm-config" --version 2>/dev/null || echo UNKNOWN)"
        fi
        if [[ -x "$BREW_LLVM/bin/clang" ]]; then
            CLANG_RES_DIR="$("$BREW_LLVM/bin/clang" -print-resource-dir 2>/dev/null || echo NONE)"
        fi
    fi
else
    if command -v llvm-config >/dev/null 2>&1; then
        LLVM_INC="$(llvm-config --includedir 2>/dev/null || true)"
        LLVM_LIB="$(llvm-config --libdir 2>/dev/null || true)"
        LLVM_VER="$(llvm-config --version 2>/dev/null || echo UNKNOWN)"
    fi
    if [[ -z "$LLVM_INC" || ! -f "$LLVM_INC/clang-c/Index.h" ]]; then
        for d in /usr/include /usr/local/include /usr/lib/llvm-*/include; do
            if [[ -f "$d/clang-c/Index.h" ]]; then
                LLVM_INC="$d"
                break
            fi
        done
    fi
    if command -v clang >/dev/null 2>&1; then
        CLANG_RES_DIR="$(clang -print-resource-dir 2>/dev/null || echo NONE)"
    fi
fi

HAS_LIBCLANG_SO=0
if [[ -n "$LLVM_LIB" ]]; then
    for f in "$LLVM_LIB"/libclang.dylib "$LLVM_LIB"/libclang.so "$LLVM_LIB"/libclang.so.* "$LLVM_LIB"/libclang-*.so; do
        if [[ -e "$f" ]]; then HAS_LIBCLANG_SO=1; break; fi
    done
fi
if [[ "$HAS_LIBCLANG_SO" -eq 0 ]]; then
    for d in /usr/lib /usr/local/lib /usr/lib/x86_64-linux-gnu /usr/lib/aarch64-linux-gnu; do
        for f in "$d"/libclang.so "$d"/libclang.so.* "$d"/libclang-*.so; do
            if [[ -e "$f" ]]; then LLVM_LIB="$d"; HAS_LIBCLANG_SO=1; break 2; fi
        done
    done
fi

if [[ -n "$LLVM_INC" && -f "$LLVM_INC/clang-c/Index.h" && "$HAS_LIBCLANG_SO" -eq 1 ]]; then
    record_check "libclang (LLVM)" "mandatory" "OK" "$LLVM_VER" "inc=$LLVM_INC lib=$LLVM_LIB" ""
else
    record_check "libclang (LLVM)" "mandatory" "MISSING" "NONE" "clang-c/Index.h or libclang not found" "Run ./scripts/bootstrap.sh (macOS: brew install llvm; Debian/Ubuntu: apt install libclang-dev llvm-dev; Alpine: apk add clang-dev llvm-dev)"
fi

if [[ "$OS_NAME" == "Darwin" ]]; then
    SDK_PATH="$(xcrun --show-sdk-path 2>/dev/null || true)"
    if [[ -n "$SDK_PATH" && -d "$SDK_PATH" ]]; then
        record_check "macOS SDK (xcrun)" "mandatory" "OK" "UNKNOWN" "$SDK_PATH" ""
    else
        record_check "macOS SDK (xcrun)" "mandatory" "MISSING" "NONE" "Apple SDK sysroot unavailable" "Run: xcode-select --install"
    fi
fi

# 4. Tree-sitter (Optional fallback frontend, min version 0.22.0)
TS_REQ="optional"
[[ "$STRICT_TS" -eq 1 ]] && TS_REQ="mandatory"

TS_INC=""
TS_LIB=""
TS_C_LIB=""
TS_VER="UNKNOWN"

SEARCH_PREFIXES=()
if [[ "$OS_NAME" == "Darwin" ]]; then
    BP=""
    if command -v brew >/dev/null 2>&1; then BP="$(brew --prefix 2>/dev/null || true)"; fi
    [[ -n "$BP" ]] && SEARCH_PREFIXES+=("$BP")
    SEARCH_PREFIXES+=("/opt/homebrew" "/usr/local")
else
    SEARCH_PREFIXES+=("/usr/local" "/usr")
fi
[[ -n "${HOME:-}" ]] && SEARCH_PREFIXES+=("$HOME/.local")
[[ -n "$CHECK_PREFIX" ]] && SEARCH_PREFIXES+=("$CHECK_PREFIX")

for p in "${SEARCH_PREFIXES[@]}"; do
    if [[ -z "$TS_INC" && -f "$p/include/tree_sitter/api.h" ]]; then
        TS_INC="$p/include"
    fi
    if [[ -z "$TS_LIB" ]]; then
        for f in "$p/lib/libtree-sitter.dylib" "$p/lib/libtree-sitter.so" "$p/lib/libtree-sitter.a" "$p/lib/x86_64-linux-gnu/libtree-sitter.so" "$p/lib/aarch64-linux-gnu/libtree-sitter.so"; do
            if [[ -e "$f" ]]; then TS_LIB="$f"; break; fi
        done
    fi
    if [[ -z "$TS_C_LIB" ]]; then
        for f in "$p/lib/libtree-sitter-c.dylib" "$p/lib/libtree-sitter-c.so" "$p/lib/libtree-sitter-c.a" "$p/lib/tree-sitter/c.so"; do
            if [[ -e "$f" ]]; then TS_C_LIB="$f"; break; fi
        done
    fi
done

if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists tree-sitter 2>/dev/null; then
    TS_VER="$(pkg-config --modversion tree-sitter 2>/dev/null || echo UNKNOWN)"
elif [[ "$OS_NAME" == "Darwin" ]] && command -v brew >/dev/null 2>&1; then
    BVER="$(brew list --versions tree-sitter 2>/dev/null | awk '{print $2}' || true)"
    [[ -n "$BVER" ]] && TS_VER="$BVER"
fi

if [[ -n "$TS_INC" && -n "$TS_LIB" ]]; then
    if [[ "$TS_VER" != "UNKNOWN" ]] && ! ver_ge "$TS_VER" "0.22.0"; then
        record_check "libtree-sitter" "$TS_REQ" "INCOMPATIBLE" "$TS_VER" "Requires >= 0.22.0 (found $TS_VER)" "Run ./scripts/bootstrap.sh to install tree-sitter >= 0.22.0"
    else
        record_check "libtree-sitter" "$TS_REQ" "OK" "$TS_VER" "inc=$TS_INC lib=$TS_LIB" ""
    fi
else
    record_check "libtree-sitter" "$TS_REQ" "MISSING" "NONE" "Optional: Clang-only build still works" "Run ./scripts/bootstrap.sh (macOS: brew install tree-sitter; Alpine: apk add tree-sitter-dev)"
fi

if [[ -n "$TS_C_LIB" ]]; then
    record_check "libtree-sitter-c" "$TS_REQ" "OK" "UNKNOWN" "$TS_C_LIB" ""
else
    record_check "libtree-sitter-c" "$TS_REQ" "MISSING" "NONE" "C grammar shared library not found" "Run ./scripts/bootstrap.sh to build/install libtree-sitter-c (v0.23.4)"
fi

# 5. Runtime tools: python3 (imus visualize) and node (visualization benchmark)
if command -v python3 >/dev/null 2>&1; then
    PY_VER="$(python3 --version 2>&1 | grep -oE '[0-9]+\.[0-9]+\.[0-9]+' | head -n 1 || echo UNKNOWN)"
    record_check "python3 (visualize)" "optional" "OK" "$PY_VER" "$(command -v python3)" ""
else
    record_check "python3 (visualize)" "optional" "MISSING" "NONE" "Required for 'imus visualize' local HTTP server" "Install python3"
fi

if command -v node >/dev/null 2>&1; then
    NODE_VER="$(node --version 2>&1 | sed 's/^v//' || echo UNKNOWN)"
    record_check "node (viz bench)" "optional" "OK" "$NODE_VER" "$(command -v node)" ""
else
    record_check "node (viz bench)" "optional" "MISSING" "NONE" "Optional: only needed for ELK layout benchmark" ""
fi

# 6. Runtime UI resources
if [[ -f "$REPO_ROOT/graph-ui/analysis.html" && -f "$REPO_ROOT/graph-ui/analysis.js" ]]; then
    record_check "graph-ui (repo)" "mandatory" "OK" "NONE" "$REPO_ROOT/graph-ui" ""
else
    record_check "graph-ui (repo)" "mandatory" "MISSING" "NONE" "graph-ui/analysis.html missing from repo" "Verify repository checkout is complete"
fi

# 7. Installed IMUS check (if --prefix supplied or in PATH)
if [[ -n "$CHECK_PREFIX" ]]; then
    if [[ -x "$CHECK_PREFIX/bin/imus" ]]; then
        IMUS_VER="$("$CHECK_PREFIX/bin/imus" --version 2>/dev/null | awk '{print $2}' || echo UNKNOWN)"
        record_check "installed imus" "mandatory" "OK" "$IMUS_VER" "$CHECK_PREFIX/bin/imus" ""
    else
        record_check "installed imus" "mandatory" "MISSING" "NONE" "$CHECK_PREFIX/bin/imus not found" "Run: ./install.sh --prefix $CHECK_PREFIX"
    fi
    if [[ -f "$CHECK_PREFIX/share/imus/graph-ui/analysis.html" ]]; then
        record_check "installed graph-ui" "mandatory" "OK" "NONE" "$CHECK_PREFIX/share/imus/graph-ui" ""
    else
        record_check "installed graph-ui" "mandatory" "MISSING" "NONE" "$CHECK_PREFIX/share/imus/graph-ui/analysis.html not found" "Re-run: ./install.sh --prefix $CHECK_PREFIX"
    fi
elif command -v imus >/dev/null 2>&1; then
    IMUS_PATH="$(command -v imus)"
    IMUS_VER="$(imus --version 2>/dev/null | awk '{print $2}' || echo UNKNOWN)"
    record_check "imus (in PATH)" "optional" "OK" "$IMUS_VER" "$IMUS_PATH" ""
else
    record_check "imus (in PATH)" "optional" "NONE" "NONE" "Not installed in PATH (build with 'make imus' or './install.sh')" ""
fi

if [[ "$JSON_MODE" -eq 1 ]]; then
    printf '{"os":"%s","distro":"%s","arch":"%s","package_manager":"%s","mandatory_failures":%d,"optional_missing":%d,"checks":[%s]}\n' \
        "$OS_NAME" "$DISTRO_ID" "$ARCH_NAME" "$PKG_MGR" "$MANDATORY_FAILURES" "$OPTIONAL_MISSING" \
        "$(IFS=,; echo "${JSON_ITEMS[*]}")"
else
    echo "--------------------------------------------------------------------------------"
    if [[ "$MANDATORY_FAILURES" -eq 0 ]]; then
        echo "Doctor summary: READY (0 mandatory failures, $OPTIONAL_MISSING optional missing)"
    else
        echo "Doctor summary: NOT READY ($MANDATORY_FAILURES mandatory failure(s), $OPTIONAL_MISSING optional missing)"
    fi
fi

[[ "$MANDATORY_FAILURES" -eq 0 ]]
