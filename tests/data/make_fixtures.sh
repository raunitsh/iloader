#!/usr/bin/env bash
# Regenerates the signing fixtures in tests/data. Needs clang, ld64.lld, llvm-lipo, openssl, python3.
# The outputs are committed; rerun only when the fixtures need to change.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

target=arm64-apple-ios14.0
link () { ld64.lld -arch arm64 -platform_version ios 14.0 14.0 "$@"; }

# Demo app: main executable (ad-hoc signed by the linker), a framework, a loose dylib without any
# signature, an app extension, and a universal (arm64 + arm64e) helper.
cat > main.c << 'EOF'
extern int kit_value (void);
int main (void) { return kit_value (); }
EOF
cat > kit.c << 'EOF'
int kit_value (void) { return 7; }
EOF
cat > extra.c << 'EOF'
int extra_value (void) { return 11; }
EOF
cat > widget.c << 'EOF'
int main (void) { return 3; }
EOF

clang -target $target -c main.c kit.c extra.c widget.c
link -dylib -install_name @rpath/Kit.framework/Kit -o Kit kit.o
link -dylib -no_adhoc_codesign -install_name @rpath/libextra.dylib -o libextra.dylib extra.o
link -e _main -rpath @executable_path/Frameworks -o Demo main.o Kit
link -e _main -o Widget widget.o
link -dylib -install_name @rpath/libuniversal.dylib -o libuniversal_thin.dylib extra.o
# lld does not emit arm64e, so the universal file is assembled by hand: the same arm64 code twice,
# the second slice labelled arm64e. The signer treats each slice independently either way.
python3 -I - << 'PYEOF'
import struct
thin = open("libuniversal_thin.dylib", "rb").read()
arm64e = bytearray(thin)
struct.pack_into("<I", arm64e, 8, 0x80000002)
align = 14
first = 1 << align
second = first + ((len(thin) + (1 << align) - 1) >> align << align)
header = struct.pack(">II", 0xcafebabe, 2)
header += struct.pack(">IIIII", 0x0100000c, 0, first, len(thin), align)
header += struct.pack(">IIIII", 0x0100000c, 0x80000002, second, len(arm64e), align)
out = bytearray(header)
out += b"\0" * (first - len(out)) + thin
out += b"\0" * (second - len(out)) + arm64e
open("libuniversal.dylib", "wb").write(out)
PYEOF

python3 -I - << 'EOF'
import plistlib, zipfile, os
def info(bundle_id, exe, package_type, extra=None):
    d = {"CFBundleIdentifier": bundle_id, "CFBundleExecutable": exe, "CFBundleName": exe,
         "CFBundleShortVersionString": "1.0", "CFBundleVersion": "1", "CFBundlePackageType": package_type,
         "MinimumOSVersion": "14.0", "CFBundleSupportedPlatforms": ["iPhoneOS"]}
    d.update(extra or {})
    return d
app = "Payload/Demo.app/"
files = {
    app + "Demo": open("Demo", "rb").read(),
    app + "Info.plist": plistlib.dumps(info("com.example.demo", "Demo", "APPL", {"CFBundleDisplayName": "Demo"}), fmt=plistlib.FMT_BINARY),
    app + "PkgInfo": b"APPL????",
    app + "Assets.car": bytes((i * 37) % 251 for i in range(50000)),
    app + "en.lproj/Localizable.strings": b'"hello" = "Hello";\n',
    app + "Base.lproj/Main.storyboardc/Info.plist": plistlib.dumps({"k": 1}),
    app + "Frameworks/Kit.framework/Kit": open("Kit", "rb").read(),
    app + "Frameworks/Kit.framework/Info.plist": plistlib.dumps(info("com.example.kit", "Kit", "FMWK"), fmt=plistlib.FMT_XML),
    app + "Frameworks/libextra.dylib": open("libextra.dylib", "rb").read(),
    app + "Frameworks/libuniversal.dylib": open("libuniversal.dylib", "rb").read(),
    app + "PlugIns/Widget.appex/Widget": open("Widget", "rb").read(),
    app + "PlugIns/Widget.appex/Info.plist": plistlib.dumps(info("com.example.demo.widget", "Widget", "XPC!", {"NSExtension": {"NSExtensionPointIdentifier": "com.apple.widgetkit-extension"}}), fmt=plistlib.FMT_BINARY),
    app + "_CodeSignature/CodeResources": b"stale",
    app + "embedded.mobileprovision": b"stale",
    app + "Watch/Old.app/Info.plist": b"removed by the signer",
}
with zipfile.ZipFile(os.path.join(os.environ["HERE"], "demo.ipa"), "w", zipfile.ZIP_DEFLATED) as z:
    for name, data in files.items():
        zi = zipfile.ZipInfo(name)
        zi.compress_type = zipfile.ZIP_DEFLATED
        zi.external_attr = (0o755 if name.endswith(("Demo", "Widget", "Kit")) else 0o644) << 16
        z.writestr(zi, data)
EOF

# A self-signed stand-in for an Apple Development certificate, and a profile signed with it.
openssl req -x509 -newkey rsa:2048 -nodes -days 36500 -subj "/UID=TESTTEAM01/CN=Apple Development: Test Signer (TESTTEAM01)/OU=TESTTEAM01/O=iLoader Tests/C=US" \
    -keyout "$here/test_identity_key.pem" -out "$here/test_identity_cert.pem" 2> /dev/null
python3 -I - << 'EOF'
import plistlib, datetime, os
profile = {
    "AppIDName": "Demo", "ApplicationIdentifierPrefix": ["TESTTEAM01"], "Name": "iLoader Test Profile",
    "TeamIdentifier": ["TESTTEAM01"], "TeamName": "Test", "UUID": "00000000-1111-2222-3333-444444444444",
    "CreationDate": datetime.datetime(2025, 1, 1), "ExpirationDate": datetime.datetime(2099, 1, 1),
    "ProvisionedDevices": ["00008140-0000000000000000"], "Version": 1,
    "Entitlements": {"application-identifier": "TESTTEAM01.com.example.demo", "get-task-allow": True,
                     "com.apple.developer.team-identifier": "TESTTEAM01", "keychain-access-groups": ["TESTTEAM01.*"]},
}
open("profile.plist", "wb").write(plistlib.dumps(profile))
EOF
openssl cms -sign -nodetach -binary -outform DER -in profile.plist -signer "$here/test_identity_cert.pem" -inkey "$here/test_identity_key.pem" -out "$here/test.mobileprovision"
echo "fixtures written to $here"
