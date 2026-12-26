#!/usr/bin/env bash
set -euo pipefail

# ==============================================================================
# IMUS Installer (install.sh)
# ==============================================================================
# End-to-end setup workflow:
#   1. Inspect environment (scripts/doctor.sh)
#   2. Report missing dependencies
#   3. Ask explicit permission before installing system dependencies
#   4. Configure build prefix (--local | --user | --system | --prefix <DIR>)
#   5. Compile IMUS libraries & CLI
#   6. Run verification tests
#   7. Install binaries, headers, libraries, and runtime graph-ui assets
#   8. Verify the installed imus executable runs end-to-end
# ==============================================================================

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

PREFIX=""
INSTALL_MODE="user"
CHECK_ONLY=0
AUTO_YES=0
NO_DEPS=0
SKIP_TESTS=0
WITH_TREESITTER=1

while [[ $# -gt 0 ]]; do
    case "$1" in
        --local)
            INSTALL_MODE="local"
            PREFIX="$REPO_ROOT/.local"
            ;;
        --user)
            INSTALL_MODE="user"
            PREFIX="${HOME}/.local"
            ;;
        --system)
            INSTALL_MODE="system"
            PREFIX="/usr/local"
            ;;
        --prefix=*)
            INSTALL_MODE="custom"
            PREFIX="${1#--prefix=}"
            ;;
        --prefix)
            shift
            INSTALL_MODE="custom"
            PREFIX="${1:-}"
            ;;
        --check)
            CHECK_ONLY=1
            ;;
        -y|--yes)
            AUTO_YES=1
            ;;
        --no-deps|--no-install-deps)
            NO_DEPS=1
            ;;
        --skip-tests)
            SKIP_TESTS=1
            ;;
        --without-treesitter)
            WITH_TREESITTER=0
            ;;
        -h|--help)
            cat <<'EOF'
Usage: ./install.sh [OPTIONS]

Install Modes:
  --user                  Install to ~/.local (default for non-root users)
  --local                 Install inside repository ./.local (no system writes)
  --system                Install system-wide to /usr/local (may require sudo)
  --prefix <DIR>          Install to a custom prefix directory

Workflow Options:
  --check                 Inspect environment & dependencies only (no changes)
  -y, --yes               Authorize installing missing dependencies without prompting
  --no-deps               Skip dependency bootstrap step
  --skip-tests            Skip running 'make test_all' before installation
  --without-treesitter    Build Clang-only without optional Tree-sitter fallback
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

if [[ -z "$PREFIX" ]]; then
    if [[ "$(id -u)" -eq 0 ]]; then
        INSTALL_MODE="system"
        PREFIX="/usr/local"
    else
        INSTALL_MODE="user"
        PREFIX="${HOME}/.local"
    fi
fi

echo "================================================================================"
echo "IMUS Build & Installation System"
echo "Mode: $INSTALL_MODE | Target Prefix: $PREFIX"
echo "================================================================================"

# Step 1 & 2: Inspect environment
echo ""
echo "[1/6] Inspecting environment..."
DOCTOR_RC=0
bash "$REPO_ROOT/scripts/doctor.sh" || DOCTOR_RC=$?

if [[ "$CHECK_ONLY" -eq 1 ]]; then
    echo ""
    echo "[Check-only] Inspecting bootstrap plan..."
    TS_FLAG="--with-treesitter"
    [[ "$WITH_TREESITTER" -eq 0 ]] && TS_FLAG="--without-treesitter"
    bash "$REPO_ROOT/scripts/bootstrap.sh" --check "$TS_FLAG" || true
    exit "$DOCTOR_RC"
fi

# Step 3: Install missing dependencies ONLY if authorized
if [[ "$DOCTOR_RC" -ne 0 ]]; then
    if [[ "$NO_DEPS" -eq 1 ]]; then
        echo "Error: mandatory dependencies are missing and --no-deps was set." >&2
        exit 1
    fi
    echo ""
    echo "[2/6] Missing mandatory dependencies detected — invoking bootstrap..."
    BOOTSTRAP_ARGS=()
    [[ "$AUTO_YES" -eq 1 ]] && BOOTSTRAP_ARGS+=("--yes")
    [[ "$WITH_TREESITTER" -eq 0 ]] && BOOTSTRAP_ARGS+=("--without-treesitter")
    bash "$REPO_ROOT/scripts/bootstrap.sh" ${BOOTSTRAP_ARGS[@]+"${BOOTSTRAP_ARGS[@]}"}

    echo ""
    echo "Re-checking environment after bootstrap..."
    bash "$REPO_ROOT/scripts/doctor.sh"
else
    echo ""
    echo "[2/6] Mandatory dependencies satisfied."
fi

# Step 4 & 5: Configure & Compile
echo ""
echo "[3/6] Compiling IMUS libraries and CLI..."
MAKE_FLAGS=()
[[ "$WITH_TREESITTER" -eq 0 ]] && MAKE_FLAGS+=("HAS_TREESITTER=0")
make -C "$REPO_ROOT" ${MAKE_FLAGS[@]+"${MAKE_FLAGS[@]}"} all imus

# Step 6: Verification Tests
if [[ "$SKIP_TESTS" -eq 0 ]]; then
    echo ""
    echo "[4/6] Running verification tests..."
    make -C "$REPO_ROOT" ${MAKE_FLAGS[@]+"${MAKE_FLAGS[@]}"} test_all
else
    echo ""
    echo "[4/6] Skipping test suite (--skip-tests)."
fi

# Step 7: Install
echo ""
echo "[5/6] Installing IMUS to $PREFIX..."
NEED_SUDO=0
if [[ -e "$PREFIX" ]]; then
    [[ ! -w "$PREFIX" ]] && NEED_SUDO=1
else
    PARENT_DIR="$(dirname "$PREFIX")"
    while [[ ! -e "$PARENT_DIR" && "$PARENT_DIR" != "/" ]]; do
        PARENT_DIR="$(dirname "$PARENT_DIR")"
    done
    [[ ! -w "$PARENT_DIR" ]] && NEED_SUDO=1
fi

if [[ "$NEED_SUDO" -eq 1 ]]; then
    if [[ "$AUTO_YES" -eq 0 && -t 0 ]]; then
        printf "Installing to '%s' requires elevated privileges (sudo). Continue? [y/N] " "$PREFIX"
        read -r reply
        if [[ "$reply" != "y" && "$reply" != "Y" && "$reply" != "yes" && "$reply" != "YES" ]]; then
            echo "Installation aborted by user." >&2
            exit 1
        fi
    elif [[ "$AUTO_YES" -eq 0 ]]; then
        echo "Error: '$PREFIX' is not writable and --yes was not specified." >&2
        exit 1
    fi
    sudo make -C "$REPO_ROOT" ${MAKE_FLAGS[@]+"${MAKE_FLAGS[@]}"} install PREFIX="$PREFIX"
else
    make -C "$REPO_ROOT" ${MAKE_FLAGS[@]+"${MAKE_FLAGS[@]}"} install PREFIX="$PREFIX"
fi

# Step 8: Post-Install Verification (execute installed binary from outside repo)
echo ""
echo "[6/6] Verifying installed IMUS binary..."
INSTALLED_BIN="$PREFIX/bin/imus"
if [[ ! -x "$INSTALLED_BIN" ]]; then
    echo "Error: installed binary not found at $INSTALLED_BIN" >&2
    exit 1
fi

VERIFY_TMP="$(mktemp -d)"
trap 'rm -rf "$VERIFY_TMP"' EXIT

"$INSTALLED_BIN" --version
"$INSTALLED_BIN" analyse -d "$REPO_ROOT/tests/fixtures/multifile_calls" -o "$VERIFY_TMP/out" -q
if [[ ! -f "$VERIFY_TMP/out/project.analysis.json" ]]; then
    echo "Error: installed imus failed to generate project.analysis.json" >&2
    exit 1
fi
"$INSTALLED_BIN" visualize --help >/dev/null
bash "$REPO_ROOT/scripts/doctor.sh" --prefix "$PREFIX" >/dev/null

echo ""
echo "================================================================================"
echo "IMUS installation verified successfully!"
echo "  Binary:   $INSTALLED_BIN"
echo "  Graph UI: $PREFIX/share/imus/graph-ui"
echo "  Uninstall: ./uninstall.sh --prefix \"$PREFIX\""
case ":$PATH:" in
    *":$PREFIX/bin:"*) ;;
    *)
        echo ""
        echo "Note: '$PREFIX/bin' is not currently in your PATH."
        echo "Add it with:  export PATH=\"$PREFIX/bin:\$PATH\""
        ;;
esac
echo "================================================================================"
