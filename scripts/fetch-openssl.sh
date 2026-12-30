#!/usr/bin/env sh
set -eu

project_dir=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
version=4.1.1
name=openssl-$version.tar.gz
archive="$project_dir/.deps/$name"
checksum=cb6a1080edd2f71fd0cf785d57df479fe67998aa166151f407cb50e50db8fc62

verify() {
  actual=$(openssl dgst -sha256 -r "$1" | cut -d ' ' -f 1)
  if [ "$actual" != "$checksum" ]; then
    echo "OpenSSL archive checksum mismatch: $actual" >&2
    exit 1
  fi
}

mkdir -p "$project_dir/.deps"
if [ -f "$archive" ]; then
  verify "$archive"
else
  temporary=$(mktemp "$archive.XXXXXX")
  trap 'rm -f "$temporary"' EXIT HUP INT TERM
  curl -fsSL "https://github.com/openssl/openssl/releases/download/openssl-$version/$name" -o "$temporary"
  verify "$temporary"
  mv "$temporary" "$archive"
fi
