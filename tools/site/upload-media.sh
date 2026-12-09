#!/usr/bin/env bash
# Uploads the website's media (tools/site/media.py --publish: tmp/site-media/web) to the Cloudflare R2 bucket the site
# serves them from, under the ycode version (they never change there: cached for a year; media.json for 5 minutes),
# then prints the MEDIA_BASE to set in the website repository's variables. Older versions stay, so the changelog's
# pictures keep working.
#
#   R2_ACCOUNT_ID=... R2_BUCKET=... AWS_ACCESS_KEY_ID=... AWS_SECRET_ACCESS_KEY=... MEDIA_URL=https://media.example.com \
#       tools/site/upload-media.sh [--version 0.2.0] [--dry-run]
#
# Needs the AWS CLI (R2 speaks S3). Nothing is uploaded without the variables.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WEB="$ROOT/tmp/site-media/web"
V=$(sed -n 's/^project(ycode VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")
DRY=""
while [ $# -gt 0 ]; do
    case $1 in --version) V=$2; shift 2 ;; --dry-run) DRY=--dryrun; shift ;; *) echo "upload-media: unknown argument $1" >&2; exit 2 ;; esac
done
: "${R2_ACCOUNT_ID:?set R2_ACCOUNT_ID}" "${R2_BUCKET:?set R2_BUCKET}" "${MEDIA_URL:?set MEDIA_URL (the bucket's public URL)}"
[ -f "$WEB/media.json" ] || { echo "upload-media: no $WEB/media.json (tools/site/media.py, then --publish)" >&2; exit 1; }
command -v aws >/dev/null || { echo "upload-media: needs the AWS CLI (brew install awscli)" >&2; exit 1; }
EP="https://$R2_ACCOUNT_ID.r2.cloudflarestorage.com"
aws s3 sync $DRY "$WEB" "s3://$R2_BUCKET/$V/" --endpoint-url "$EP" --exclude media.json \
    --cache-control "public, max-age=31536000, immutable" --delete
aws s3 cp $DRY "$WEB/media.json" "s3://$R2_BUCKET/$V/media.json" --endpoint-url "$EP" \
    --cache-control "public, max-age=300" --content-type application/json
echo "upload-media: done. In the website repository set MEDIA_BASE = ${MEDIA_URL%/}/$V/"
