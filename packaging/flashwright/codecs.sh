#!/usr/bin/env bash
# codecs.sh FILE: fails when the program or the archive of its C libraries has a decoder or encoder for H.264 or AAC,
# which are patented and which we may not ship. Names of symbols tell it, and texts that only those codecs have, which
# are there in a stripped program too.
set -euo pipefail
file=$1
export LC_ALL=C
bad=$(grep -aoE 'OpenH264|Number of scalefactor bands in group|sps_id %u out of range|Error decoding AAC frame header' "$file" | sort -u || true)
# VP9's decoder is there, so when its text isn't, this looks at something else than it should.
grep -aq 'Not all references are available' "$file" || { echo "codecs.sh: $file has none of FFmpeg's texts" >&2; exit 1; }
if [[ $file == *.a ]]; then
    nm=nm; ! command -v llvm-nm >/dev/null || nm=llvm-nm
    names=$("$nm" "$file" 2>/dev/null | tr -d '\r' | grep -oE '\b_?(ff_(h264|aac)[a-z_]*_(decoder|parser|demuxer)|ff_h264_(decode|execute|slice|field)_[a-z_]+|ff_aac_decode_[a-z_]+|ff_vp9_decoder|Wels[A-Za-z]+)$' | sort -u || true)
    grep -q ff_vp9_decoder <<<"$names" || { echo "codecs.sh: $nm can't read $file" >&2; exit 1; }
    bad+=$'\n'$(grep -v ff_vp9_decoder <<<"$names" || true)
fi
if [[ -n ${bad//$'\n'/} ]]; then echo "codecs.sh: H.264 or AAC is back in $file:" >&2; echo "$bad" >&2; exit 1; fi
echo "Neither H.264 nor AAC in $(basename "$file")"
