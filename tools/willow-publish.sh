#!/bin/bash
# willow-publish.sh [REMOTE]: the `willow` branch of github.com/PanS4ge/hakios-willow, from this
# repository's two: main (kernel, loader, tools, docs) and willow-userland (userland, image builders,
# checked out next to it as ../willow-hackios-userland). On GitHub they are one tree, so that one
# clone has everything: the two share no path but README.md, LICENSE and .gitignore, and there
# README.md and LICENSE are main's, the userland's LICENSE is LICENSE-userland and .gitignore is
# tools/willow-publish.gitignore. Commit both halves first; this changes neither checkout.
#
# The commit made has the two halves as parents, and the branch's last commit too when that is not
# already one of their ancestors, so the push is never a forced one. WILLOW_PUBLISH_MSG: its message.
set -eu -o pipefail
cd "$(dirname "$0")/.."
REMOTE=${1:-pans4ge}
BRANCH=willow

# the three shared paths are the only ones both halves have
both=$(comm -12 <(git ls-tree -r --name-only main | sort) <(git ls-tree -r --name-only willow-userland | sort) |
	grep -v -x -e README.md -e LICENSE -e .gitignore || true)
if [ -n "$both" ]; then
	echo "willow-publish.sh: both halves have these, one would hide the other:" >&2
	echo "$both" >&2
	exit 1
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export GIT_INDEX_FILE=$tmp/index
git read-tree main
git ls-tree -r -z willow-userland |
	gawk 'BEGIN { RS = "\0"; ORS = "\0" } { split($0, f, "\t"); if (f[2] != "README.md" && f[2] != "LICENSE" && f[2] != ".gitignore") print }' |
	git update-index -z --index-info
git update-index --add --cacheinfo "100644,$(git rev-parse willow-userland:LICENSE),LICENSE-userland"
git update-index --add --cacheinfo "100644,$(git hash-object -w tools/willow-publish.gitignore),.gitignore"
tree=$(git write-tree)
unset GIT_INDEX_FILE

parents=(-p main -p willow-userland)
if git fetch -q "$REMOTE" "$BRANCH" 2>/dev/null; then
	last=$(git rev-parse FETCH_HEAD)
	if [ "$(git rev-parse "$last^{tree}")" = "$tree" ]; then
		echo "willow-publish.sh: $REMOTE/$BRANCH has this tree already"
		exit 0
	fi
	if ! git merge-base --is-ancestor "$last" main && ! git merge-base --is-ancestor "$last" willow-userland; then
		parents=(-p "$last" "${parents[@]}")
	fi
fi
msg=${WILLOW_PUBLISH_MSG:-"willow: main $(git rev-parse --short main) and userland $(git rev-parse --short willow-userland) as one tree"}
commit=$(printf '%s\n' "$msg" | git commit-tree "$tree" "${parents[@]}")
git push "$REMOTE" "$commit:refs/heads/$BRANCH"
echo "willow-publish.sh: $REMOTE/$BRANCH is $commit"
