#!/bin/sh
# ci_annotate.sh <title> <log> [<level> [<pattern>]]: the lines of a build log that name what went wrong, as one GitHub annotation. An annotation can be read without signing
# in to GitHub, the log cannot. <level>: error (the default), warning or notice. <pattern>: an extended regular expression in place of the usual one. Nothing found: nothing is
# printed for a warning or a notice, the log's end for an error
title=$1; log=$2; level=${3:-error}; pat=${4:-'error:|undefined (symbol|reference)|^FAILED:|What went wrong|^e: |Error: |No such file'}
lines=$(grep -E "$pat" "$log" | sed 's/\x1b\[[0-9;]*m//g' | awk '!seen[$0]++' | cut -c1-400 | head -80)
if [ -z "$lines" ]; then [ "$level" = error ] || exit 0; lines=$(tail -30 "$log" | cut -c1-400); fi
printf '::%s title=%s::' "$level" "$title"
printf '%s\n' "$lines" | sed 's/%/%25/g' | awk '{printf "%s%%0A", $0}'
echo
