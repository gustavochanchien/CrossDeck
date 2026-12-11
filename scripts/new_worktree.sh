#!/usr/bin/env bash
# Create an isolated git worktree + branch for an AI agent or feature task
# and initialize the nested freeink-sdk submodule using the main checkout as
# an object reference (fast, low disk overhead).
#
# Usage:
#   ./scripts/new_worktree.sh <owner> <type> <short-topic> [base-ref]
#
# Example:
#   ./scripts/new_worktree.sh scott fix wifi-reconnect
#   -> creates ../CrossDeck-wt/wifi-reconnect on branch scott/fix-wifi-reconnect

set -euo pipefail

if [ "$#" -lt 3 ] || [ "$#" -gt 4 ]; then
  echo "Usage: $0 <owner> <type> <short-topic> [base-ref]" >&2
  echo "  types: feat | fix | docs | refactor | test | perf | security | chore" >&2
  echo "  example: $0 scott fix wifi-reconnect" >&2
  exit 1
fi

OWNER="$1"
TYPE="$2"
TOPIC="$3"
BASE_REF="${4:-origin/main}"

case "$TYPE" in
  feat|fix|docs|refactor|test|perf|security|chore) ;;
  *)
    echo "Error: invalid type '$TYPE' (expected feat|fix|docs|refactor|test|perf|security|chore)" >&2
    exit 1
    ;;
esac

if ! printf '%s' "$OWNER" | grep -Eq '^[a-z0-9][a-z0-9_-]*$'; then
  echo "Error: owner must be lowercase alphanumeric/hyphen/underscore (got '$OWNER')" >&2
  exit 1
fi
if ! printf '%s' "$TOPIC" | grep -Eq '^[a-z0-9][a-z0-9._-]*$'; then
  echo "Error: topic must be lowercase alphanumeric/hyphen/underscore/dot (got '$TOPIC')" >&2
  exit 1
fi

REPO_ROOT="$(git rev-parse --show-toplevel)"
PARENT_DIR="$(dirname "$REPO_ROOT")"
WT_BASE="${PARENT_DIR}/CrossDeck-wt"
WT_DIR="${WT_BASE}/${TOPIC}"
BRANCH="${OWNER}/${TYPE}-${TOPIC}"

if [ -e "$WT_DIR" ]; then
  echo "Error: worktree path already exists: $WT_DIR" >&2
  exit 1
fi

echo "Fetching latest refs from origin..."
git -C "$REPO_ROOT" fetch origin --prune || echo "Warning: git fetch skipped (offline?); using local ref '$BASE_REF'."

mkdir -p "$WT_BASE"
echo "Creating worktree '$WT_DIR' on branch '$BRANCH' from '$BASE_REF'..."
git -C "$REPO_ROOT" worktree add -b "$BRANCH" "$WT_DIR" "$BASE_REF"

if [ -d "${REPO_ROOT}/freeink-sdk/.git" ] || [ -f "${REPO_ROOT}/freeink-sdk/.git" ]; then
  echo "Initializing freeink-sdk submodule (reusing local objects)..."
  git -C "$WT_DIR" submodule update --init --recursive --reference "${REPO_ROOT}/freeink-sdk" -- freeink-sdk
else
  echo "Initializing freeink-sdk submodule..."
  git -C "$WT_DIR" submodule update --init --recursive -- freeink-sdk
fi

cat <<EOF

Worktree ready!
  Path:   ${WT_DIR}
  Branch: ${BRANCH}

Next steps:
  1. Point your agent or editor at: ${WT_DIR}
  2. Open a Draft PR early so collaborators see active ownership:
       gh pr create --draft --fill
  3. After squash-merging the PR, clean up to reclaim .pio/ disk space:
       git -C "${REPO_ROOT}" worktree remove "${WT_DIR}"
       git -C "${REPO_ROOT}" worktree prune
EOF
