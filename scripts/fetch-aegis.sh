#!/usr/bin/env sh
set -eu

project_dir=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
version=fb173f3ea32e16c1c93c43035804ba6daf3adc59
name=libaegis-$version.tar.gz
archive="$project_dir/.deps/$name"
checksum=6b593142ddcbe412dcfdfa108c2ab3d7d62c550607b39441b4304151f32c85cd

verify() {
  actual=$(openssl dgst -sha256 -r "$1" | cut -d ' ' -f 1)
  if [ "$actual" != "$checksum" ]; then
    echo "libaegis archive checksum mismatch: $actual" >&2
    exit 1
  fi
}

mkdir -p "$project_dir/.deps"
if [ -f "$archive" ]; then
  verify "$archive"
else
  temporary=$(mktemp "$archive.XXXXXX")
  trap 'rm -f "$temporary"' EXIT HUP INT TERM
  curl -fsSL "https://codeload.github.com/aegis-aead/libaegis/tar.gz/$version" -o "$temporary"
  verify "$temporary"
  mv "$temporary" "$archive"
fi
printf "%s\n" "$archive"
