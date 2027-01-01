#!/usr/bin/env bash
# Signs the fixture app with the test identity and checks the result with the independent verifier.
# Usage: tools/check_signing.sh <build-dir>
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "$1" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
data="$root/tests/data"

"$build/iloader-cli" sign "$data/demo.ipa" "$out/signed.ipa" --cert "$data/test_identity_cert.pem" \
    --key "$data/test_identity_key.pem" --profile "$data/test.mobileprovision" --bundle-id dev.iloader.check 2> /dev/null
python3 -I "$root/tools/verify_signed_ipa.py" "$out/signed.ipa" --expect-team TESTTEAM01 --expect-id dev.iloader.check
