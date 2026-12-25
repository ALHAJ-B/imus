#!/usr/bin/env bash
set -euo pipefail

# ==============================================================================
# IMUS Uninstaller (uninstall.sh)
# ==============================================================================
# Removes ONLY files recorded in <PREFIX>/share/imus/install-manifest.txt and
# cleans up empty IMUS-owned directories. Never removes unrelated files.
# ==============================================================================

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

PREFIX=""
DRY_RUN=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --local)
            PREFIX="$REPO_ROOT/.local"
            ;;
        --user)
            PREFIX="${HOME}/.local"
            ;;
        --system)
            PREFIX="/usr/local"
            ;;
        --prefix=*)
            PREFIX="${1#--prefix=}"
            ;;
        --prefix)
            shift
            PREFIX="${1:-}"
            ;;
        --dry-run)
            DRY_RUN=1
            ;;
        -h|--help)
            cat <<'EOF'
Usage: ./uninstall.sh [OPTIONS]

Options:
  --user           Uninstall from ~/.local (default for non-root)
  --local          Uninstall from ./.local
  --system         Uninstall from /usr/local
  --prefix <DIR>   Uninstall from a custom prefix directory
  --dry-run        Print files that would be removed without deleting them
  -h, --help       Show this help message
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
        PREFIX="/usr/local"
    else
        PREFIX="${HOME}/.local"
    fi
fi

MANIFEST="$PREFIX/share/imus/install-manifest.txt"
if [[ ! -f "$MANIFEST" ]]; then
    echo "Error: IMUS install manifest not found at '$MANIFEST'." >&2
    echo "Refusing to delete files without a verified manifest." >&2
    exit 1
fi

REMOVED=0
while IFS= read -r rel_path || [[ -n "$rel_path" ]]; do
    [[ -z "$rel_path" ]] && continue
    # Safety: refuse any path traversal outside PREFIX
    case "$rel_path" in
        /*|*..*)
            echo "Warning: skipping unsafe manifest entry '$rel_path'" >&2
            continue
            ;;
    esac
    full_path="$PREFIX/$rel_path"
    if [[ -e "$full_path" || -L "$full_path" ]]; then
        if [[ "$DRY_RUN" -eq 1 ]]; then
            echo "[dry-run] rm -f $full_path"
        else
            rm -f "$full_path"
        fi
        REMOVED=$((REMOVED + 1))
    fi
done < "$MANIFEST"

# Clean up ONLY empty IMUS-owned directories (never rm -rf)
IMUS_DIRS=(
    "$PREFIX/share/imus/graph-ui"
    "$PREFIX/share/imus"
    "$PREFIX/include/imus/cfg"
    "$PREFIX/include/imus/dfg"
    "$PREFIX/include/imus/export"
    "$PREFIX/include/imus/reconciliation"
    "$PREFIX/include/imus/translation"
    "$PREFIX/include/imus"
)
for d in "${IMUS_DIRS[@]}"; do
    if [[ -d "$d" ]]; then
        if [[ "$DRY_RUN" -eq 1 ]]; then
            echo "[dry-run] rmdir $d (if empty)"
        else
            rmdir "$d" 2>/dev/null || true
        fi
    fi
done

if [[ "$DRY_RUN" -eq 1 ]]; then
    echo "Dry-run complete ($REMOVED IMUS file(s) would be removed from $PREFIX)."
else
    echo "Uninstalled IMUS from $PREFIX ($REMOVED file(s) removed; unrelated files preserved)."
fi
