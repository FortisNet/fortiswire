#!/bin/sh
# Fast lab build of the two static binaries with the same flags as the release script (-O2),
# against the image's static OpenSSL 3.5.10 and the pinned libaegis. Not a release package.
set -eu
L=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$L/out/labpkg"
sh "$L/run.sh" '
export HOME=/tmp
F="-static -std=c++20 -O2 -pthread -Wall -Wextra -Werror -Iinclude -I/aegis/src/include -DFW_AEGIS_MANAGED"
g++ $F -DFW_KERNEL_GATEWAY src/fortiswired.cpp /out/b/libaegis.a -lssl -lcrypto -o /out/labpkg/fortiswired
g++ $F src/link.cpp /out/b/libaegis.a -lssl -lcrypto -o /out/labpkg/fortis-link
g++ -static -std=c++20 -O2 -Wall -Wextra -Werror bench/lab_load.cpp -o /out/lab_load
g++ -static -std=c++20 -O2 -Wall -Wextra -Werror bench/lab_client.cpp -o /out/lab_client
sha256sum /out/labpkg/fortiswired /out/labpkg/fortis-link | cut -c1-16,65-'
