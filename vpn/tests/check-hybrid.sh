#!/bin/sh
# Run from fortiswire/vpn with matching FortisAuth and account checkouts.
set -eu
root="$PWD"
auth=${FORTISAUTH_DIR:-"$root/../../fortisauth"}
account=${ACCOUNT_PAGE:-"$root/../../account-page"}
export FORTISAUTH_DEVICE_VERIFIER="$auth/build/device/fortisauth-device"
test -x "$FORTISAUTH_DEVICE_VERIFIER"
make OUT=build/hybrid-test FORTISAUTH_DIR="$auth" FORTISAUTH_DEVICE_LIB="$auth/build/device/libfortisauth_device.a" build/hybrid-test/admission build/hybrid-test/fortisauth
build/hybrid-test/fortisauth < tests/fortisauth.fixture
keys=$(mktemp -d)
trap 'rm -r "$keys"' EXIT
cd "$keys"
sh "$root/tests/credentials.sh"
cp ca.pem product-ca.pem
cp ca.key product-ca.key
cp ext client.ext
(cd "$account" && node_modules/.bin/tsx tools/admission-fixture.ts "$keys/client.pem" --dual --hybrid) > ticket
FW_REQUIRE_HYBRID=1 "$root/build/hybrid-test/admission" --dual < ticket
