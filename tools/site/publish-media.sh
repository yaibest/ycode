#!/usr/bin/env bash
# Publishes the website's media (tools/site/media.py --publish: tmp/site-media/web) as one file, media.tar, on the
# website repository's GitHub release "media" (made the first time, the file replaced after). The website's build
# (ycode-site's .github/workflows/site.yml) downloads it and deploys the pictures and videos with the pages, so no
# separate storage is needed.
#
#   tools/site/publish-media.sh [--repo owner/ycode-site] [--dry-run]
#
# Needs gh, logged in with access to that repository. Then run the website's workflow (or wait for its daily build).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WEB="$ROOT/tmp/site-media/web"
REPO=${SITE_REPO:-yaibest/ycode-site}
DRY=0
while [ $# -gt 0 ]; do
    case $1 in --repo) REPO=$2; shift 2 ;; --dry-run) DRY=1; shift ;; *) echo "publish-media: unknown argument $1" >&2; exit 2 ;; esac
done
[ -f "$WEB/media.json" ] || { echo "publish-media: no $WEB/media.json (tools/site/media.py, then --publish)" >&2; exit 1; }
OUT=$(mktemp -d "${TMPDIR:-/tmp}/ycode-media.XXXXXX")
trap 'rm -rf "$OUT"' EXIT
# the files are compressed already (AVIF, AV1, H.264): a plain tar
COPYFILE_DISABLE=1 tar -C "$WEB" -cf "$OUT/media.tar" .
REV=$(git -C "$ROOT" rev-parse --short HEAD)
echo "publish-media: media.tar $(du -h "$OUT/media.tar" | cut -f1) (ycode $REV) -> $REPO, release media"
[ $DRY = 1 ] && exit 0
command -v gh >/dev/null || { echo "publish-media: needs gh (brew install gh)" >&2; exit 1; }
if ! gh release view media -R "$REPO" >/dev/null 2>&1; then
    gh release create media -R "$REPO" --title "Website media" --prerelease \
        --notes "The website's screenshots and videos (ycode's tools/site/media.py). Replaced, not versioned: the site's build takes the newest."
fi
gh release upload media "$OUT/media.tar" -R "$REPO" --clobber
gh release edit media -R "$REPO" --notes "The website's screenshots and videos, from ycode $REV. The site's build takes media.tar from here."
echo "publish-media: done. Build the site: gh workflow run site.yml -R $REPO"
