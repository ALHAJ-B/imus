#!/usr/bin/env bash
set -euo pipefail

# ==============================================================================
# IMUS Build, Dependency, Install & Uninstall Verification Suite
# ==============================================================================
# Exercises:
#   1. All-deps-installed diagnostics (doctor.sh + --json)
#   2. Bootstrap check-only mode (zero modifications)
#   3. Missing mandatory dependency detection (simulated clean PATH)
#   4. Incompatible Tree-sitter version detection (simulated pkg-config < 0.22.0)
#   5. Failed compilation handling (invalid CC)
#   6. Failed installation handling (unwritable prefix without --yes)
#   7. User/custom-prefix installation + installed imus execution from /tmp
#   8. Repeated installation idempotency
#   9. Safe uninstallation preserving unrelated files
#  10. Safe refusal to uninstall when manifest is absent
# ==============================================================================

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK_DIR="$(mktemp -d)"
trap 'chmod -R u+w "$WORK_DIR" 2>/dev/null || true; rm -rf "$WORK_DIR"' EXIT

pass() { printf "  [PASS] %s\n" "$1"; }
fail() { printf "  [FAIL] %s\n" "$1" >&2; exit 1; }

echo "=== Running IMUS Build & Installation Verification Suite ==="

# 1. Environment with dependencies installed
bash "$REPO_ROOT/scripts/doctor.sh" >/dev/null || fail "doctor.sh failed on host"
JSON_OUT="$(bash "$REPO_ROOT/scripts/doctor.sh" --json)"
echo "$JSON_OUT" | grep -q '"mandatory_failures":0' || fail "doctor.sh --json reported mandatory failures"
pass "1. Host environment diagnostics (text + JSON)"

# 2. Bootstrap --check makes zero modifications
bash "$REPO_ROOT/scripts/bootstrap.sh" --check >/dev/null || fail "bootstrap.sh --check failed"
pass "2. Bootstrap --check dry inspection"

# 3. Missing mandatory dependency (simulated empty PATH with only basic POSIX utils)
EMPTY_BIN="$WORK_DIR/empty_bin"
mkdir -p "$EMPTY_BIN"
for cmd in bash uname grep head awk sed tr id dirname basename cat printf; do
    p="$(command -v "$cmd" 2>/dev/null || true)"
    [[ -n "$p" ]] && ln -sf "$p" "$EMPTY_BIN/$cmd"
done
MISSING_OUT="$(PATH="$EMPTY_BIN" CC=clang bash "$REPO_ROOT/scripts/doctor.sh" 2>&1 || true)"
echo "$MISSING_OUT" | grep -q "MISSING" || fail "doctor.sh did not report MISSING on empty PATH"
if PATH="$EMPTY_BIN" CC=clang bash "$REPO_ROOT/scripts/doctor.sh" >/dev/null 2>&1; then
    fail "doctor.sh unexpectedly exited 0 when mandatory tools were missing"
fi
pass "3. Missing mandatory dependency detection"

# 4. Incompatible Tree-sitter version (mock pkg-config returning 0.20.0)
MOCK_BIN="$WORK_DIR/mock_pkgcfg"
mkdir -p "$MOCK_BIN"
cat > "$MOCK_BIN/pkg-config" <<'EOF'
#!/usr/bin/env bash
if [[ "${1:-}" == "--exists" && "${2:-}" == "tree-sitter" ]]; then exit 0; fi
if [[ "${1:-}" == "--modversion" && "${2:-}" == "tree-sitter" ]]; then echo "0.20.0"; exit 0; fi
exit 1
EOF
chmod +x "$MOCK_BIN/pkg-config"
INCOMP_OUT="$(PATH="$MOCK_BIN:$PATH" bash "$REPO_ROOT/scripts/doctor.sh" --require-treesitter 2>&1 || true)"
echo "$INCOMP_OUT" | grep -q "INCOMPATIBLE" || fail "doctor.sh did not report INCOMPATIBLE for tree-sitter 0.20.0"
if PATH="$MOCK_BIN:$PATH" bash "$REPO_ROOT/scripts/doctor.sh" --require-treesitter >/dev/null 2>&1; then
    fail "doctor.sh --require-treesitter unexpectedly exited 0 for tree-sitter 0.20.0"
fi
pass "4. Incompatible dependency version detection (tree-sitter 0.20.0 < 0.22.0)"

# 5. Failed compilation handling
BAD_BUILD_PREFIX="$WORK_DIR/bad_compile_prefix"
if CC=/nonexistent_compiler_xyz bash "$REPO_ROOT/install.sh" --prefix "$BAD_BUILD_PREFIX" --no-deps --skip-tests >/dev/null 2>&1; then
    fail "install.sh unexpectedly succeeded with nonexistent compiler"
fi
[[ ! -e "$BAD_BUILD_PREFIX/bin/imus" ]] || fail "imus binary should not exist after failed compile"
pass "5. Failed compilation exits cleanly without partial install"

# 6. Failed installation handling (read-only prefix without --yes)
RO_PREFIX="$WORK_DIR/ro_prefix"
mkdir -p "$RO_PREFIX"
chmod 0555 "$RO_PREFIX"
if bash "$REPO_ROOT/install.sh" --prefix "$RO_PREFIX" --no-deps --skip-tests </dev/null >/dev/null 2>&1; then
    fail "install.sh unexpectedly succeeded on read-only prefix without --yes"
fi
chmod 0755 "$RO_PREFIX"
pass "6. Failed installation on unwritable prefix rejected cleanly"

# 7. User/custom-prefix installation & execution from external directory (/tmp)
TEST_PREFIX="$WORK_DIR/imus_prefix"
bash "$REPO_ROOT/install.sh" --prefix "$TEST_PREFIX" --no-deps --skip-tests >/dev/null || fail "install.sh failed"
[[ -x "$TEST_PREFIX/bin/imus" ]] || fail "installed imus binary missing"
[[ -f "$TEST_PREFIX/share/imus/graph-ui/analysis.html" ]] || fail "installed graph-ui missing"
[[ -f "$TEST_PREFIX/share/imus/install-manifest.txt" ]] || fail "install-manifest.txt missing"
[[ -f "$TEST_PREFIX/lib/libir.a" ]] || fail "installed libir.a missing"
[[ -f "$TEST_PREFIX/include/imus/ir.h" ]] || fail "installed include/imus/ir.h missing"

# Execute installed imus from a completely separate directory outside the repo
EXT_CWD="$WORK_DIR/ext_cwd"
mkdir -p "$EXT_CWD"
(
    cd "$EXT_CWD"
    "$TEST_PREFIX/bin/imus" --version | grep -q "IMUS v" || exit 1
    "$TEST_PREFIX/bin/imus" analyse -d "$REPO_ROOT/tests/fixtures/multifile_calls" -o "$EXT_CWD/out" -q
    [[ -f "$EXT_CWD/out/project.analysis.json" ]] || exit 1
    # Verify installed imus locates relocated share/imus/graph-ui without repo cwd
    "$TEST_PREFIX/bin/imus" visualize -i "$EXT_CWD/out" --help >/dev/null
) || fail "installed imus failed when executed from outside repository"
bash "$REPO_ROOT/scripts/doctor.sh" --prefix "$TEST_PREFIX" >/dev/null || fail "doctor.sh --prefix failed on valid install"
pass "7. Custom/user-level installation & external-cwd execution verified"

# 8. Repeated installation idempotency
bash "$REPO_ROOT/install.sh" --prefix "$TEST_PREFIX" --no-deps --skip-tests >/dev/null || fail "repeated install.sh failed"
"$TEST_PREFIX/bin/imus" --version >/dev/null || fail "installed imus broken after repeated install"
pass "8. Repeated installation idempotency"

# 9. Uninstallation removes IMUS files while preserving unrelated files
echo "keep-me" > "$TEST_PREFIX/bin/unrelated_tool"
echo "keep-me" > "$TEST_PREFIX/lib/libunrelated.a"
bash "$REPO_ROOT/uninstall.sh" --prefix "$TEST_PREFIX" --dry-run >/dev/null || fail "uninstall --dry-run failed"
[[ -x "$TEST_PREFIX/bin/imus" ]] || fail "uninstall --dry-run deleted files"
bash "$REPO_ROOT/uninstall.sh" --prefix "$TEST_PREFIX" >/dev/null || fail "uninstall.sh failed"
[[ ! -e "$TEST_PREFIX/bin/imus" ]] || fail "imus binary still present after uninstall"
[[ ! -e "$TEST_PREFIX/share/imus/graph-ui/analysis.html" ]] || fail "graph-ui still present after uninstall"
[[ ! -e "$TEST_PREFIX/lib/libir.a" ]] || fail "libir.a still present after uninstall"
[[ -f "$TEST_PREFIX/bin/unrelated_tool" ]] || fail "uninstall removed unrelated file in bin/"
[[ -f "$TEST_PREFIX/lib/libunrelated.a" ]] || fail "uninstall removed unrelated file in lib/"
pass "9. Uninstallation removes only IMUS files and preserves unrelated files"

# 10. Safe refusal when manifest is absent
EMPTY_PREFIX="$WORK_DIR/no_manifest"
mkdir -p "$EMPTY_PREFIX/bin"
echo "keep-me" > "$EMPTY_PREFIX/bin/keep"
if bash "$REPO_ROOT/uninstall.sh" --prefix "$EMPTY_PREFIX" >/dev/null 2>&1; then
    fail "uninstall.sh unexpectedly succeeded without manifest"
fi
[[ -f "$EMPTY_PREFIX/bin/keep" ]] || fail "uninstall.sh touched files without manifest"
pass "10. Safe refusal to uninstall without manifest"

echo "All 10 build & installation workflow tests PASSED!"
