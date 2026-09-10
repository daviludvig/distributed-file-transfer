#!/usr/bin/env bash
#
# Pushes docs/backlog/ISSUE-NN.md to GitHub as issues, creating the labels and
# milestones they reference. Idempotent by title: an issue whose title already
# exists in the repository is skipped, so re-running after adding a file only
# creates the new ones.
#
# Requires: gh (authenticated), a git remote pointing at the target repository.
#
# Usage:
#   scripts/create-issues.sh            # create everything
#   scripts/create-issues.sh --dry-run  # print what would be created
#
set -euo pipefail

DRY_RUN=0
[[ "${1:-}" == "--dry-run" ]] && DRY_RUN=1

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BACKLOG="$ROOT/docs/backlog"

command -v gh >/dev/null || { echo "error: gh is not installed" >&2; exit 1; }
gh auth status >/dev/null 2>&1 || { echo "error: gh is not authenticated (run: gh auth login)" >&2; exit 1; }
git -C "$ROOT" remote get-url origin >/dev/null 2>&1 || {
  echo "error: no 'origin' remote (run: gh repo create --source=. --private --push)" >&2; exit 1; }

run() { if (( DRY_RUN )); then echo "  would run: $*"; else "$@"; fi; }

# --- labels ---------------------------------------------------------------
declare -A LABEL_COLORS=(
  [area:build]=ededed   [area:common]=1d76db  [area:sender]=0e8a16
  [area:receiver]=5319e7 [area:web]=d93f0b    [area:tests]=fbca04
  [area:docs]=c5def5     [type:feature]=a2eeef [type:chore]=cfd3d7
  [type:hardening]=e99695
)
echo "==> labels"
existing_labels="$(gh label list --limit 100 --json name --jq '.[].name' 2>/dev/null || true)"
for label in "${!LABEL_COLORS[@]}"; do
  if grep -qxF "$label" <<<"$existing_labels"; then
    echo "  = $label"
  else
    echo "  + $label"
    run gh label create "$label" --color "${LABEL_COLORS[$label]}"
  fi
done

# --- milestones -----------------------------------------------------------
MILESTONES=(
  "M0 — Foundation"
  "M1 — Happy path"
  "M2 — Reliability"
  "M3 — Web server"
  "M4 — Delivery"
)
echo "==> milestones"
repo="$(gh repo view --json nameWithOwner --jq .nameWithOwner)"
existing_ms="$(gh api "repos/$repo/milestones?state=all&per_page=100" --jq '.[].title' 2>/dev/null || true)"
for ms in "${MILESTONES[@]}"; do
  if grep -qxF "$ms" <<<"$existing_ms"; then
    echo "  = $ms"
  else
    echo "  + $ms"
    run gh api "repos/$repo/milestones" -f title="$ms" >/dev/null
  fi
done

# --- issues ---------------------------------------------------------------
echo "==> issues"
existing_issues="$(gh issue list --state all --limit 200 --json title --jq '.[].title' 2>/dev/null || true)"

for file in "$BACKLOG"/ISSUE-*.md; do
  num="$(basename "$file" .md | sed 's/ISSUE-//')"
  title="$(grep -m1 '^# ' "$file" | sed 's/^# //')"
  labels="$(grep -m1 '^<!-- labels:' "$file" | sed 's/^<!-- labels: *//; s/ *-->$//')"
  milestone="$(grep -m1 '^<!-- milestone:' "$file" | sed 's/^<!-- milestone: *//; s/ *-->$//')"
  depends="$(grep -m1 '^<!-- depends:' "$file" | sed 's/^<!-- depends: *//; s/ *-->$//')"

  [[ -n "$title" ]] || { echo "  ! $file has no '# Title' line" >&2; exit 1; }

  if grep -qxF "$title" <<<"$existing_issues"; then
    echo "  = [$num] $title"
    continue
  fi

  # Body: everything after the title line, plus a provenance footer.
  body="$(sed -n '/^# /,$p' "$file" | tail -n +2)"
  body+=$'\n\n---\n\n'"Backlog source: \`docs/backlog/ISSUE-$num.md\` · Spec: \`docs/PROTOCOL.md\`"
  [[ -n "$depends" ]] && body+=$'\n'"Depends on backlog items: $depends"

  echo "  + [$num] $title"
  if (( DRY_RUN )); then
    echo "      labels=$labels milestone=$milestone"
    continue
  fi

  args=(--title "$title" --body "$body")
  [[ -n "$milestone" ]] && args+=(--milestone "$milestone")
  IFS=',' read -ra label_list <<<"$labels"
  for l in "${label_list[@]}"; do
    l="${l// /}"
    [[ -n "$l" ]] && args+=(--label "$l")
  done

  gh issue create "${args[@]}"
done

echo
echo "done. Issue numbers may not match backlog numbers; the footer of each"
echo "issue names its source file."
