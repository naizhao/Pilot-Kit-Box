#!/bin/bash
set -euo pipefail
source_url="$1"
destination="$2"
partial="$destination.partial"
expected_size="$3"
checksum="$(curl -fsS --retry 3 --location "$source_url.md5" | awk 'NR == 1 {print $1}')"
[[ "$checksum" =~ ^[[:xdigit:]]{32}$ ]]
if [ -f "$destination" ]; then
    file="$destination"
else
    file="$partial"
    if [ ! -f "$file" ] || [ "$(wc -c < "$file")" -ne "$expected_size" ]; then
        curl --fail --show-error --location --retry 12 --retry-delay 15 \
            --continue-at - --output "$file" "$source_url"
    fi
fi
[ "$(wc -c < "$file")" -eq "$expected_size" ]
actual="$(md5 -q "$file")"
[ "$actual" = "$checksum" ]
if [ "$file" = "$partial" ]; then
    mv "$partial" "$destination"
fi
printf 'Verified %s bytes, MD5 %s\n' "$expected_size" "$checksum"
