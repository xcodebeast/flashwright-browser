#!/usr/bin/env bash
# zones.sh OUT_DIR: the time zones for Windows, which has none a page's dates can be worked out with. In the public domain,
# from IANA, pinned by SHA-256. Needs zic, which comes with glibc.
set -euo pipefail
out=$(realpath -m "$1") version=2026f digest=01b4a91cec5167ed48c11e8ab78f2048cead78ce94b0cafcad0ae8c5a3044d3d
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
curl -fsSL --proto '=https' --retry 3 --max-time 120 -o "$work/tz.tar.gz" "https://data.iana.org/time-zones/releases/tzdata$version.tar.gz"
echo "$digest  $work/tz.tar.gz" | sha256sum -c --quiet
mkdir "$work/src"
tar -xzf "$work/tz.tar.gz" -C "$work/src"
rm -rf "$out"
(cd "$work/src" && zic -b fat -d "$out" africa antarctica asia australasia etcetera europe factory northamerica southamerica backward)
echo "$(find "$out" -type f | wc -l) time zones"
