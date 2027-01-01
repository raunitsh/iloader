# iLoader

Signs and installs `.ipa` files on iPhone and iPad from Linux with a (free) Apple ID, like
AltServer or Sideloadly. Native Wayland GUI plus a command-line tool. Written in C++20 without the
C++ standard library; the only dependencies are libc and a vendored mbedTLS.

## Build and install

```sh
git submodule update --init --recursive
cmake --preset dev && cmake --build build          # optimized + debug info, in build/
cmake --preset release && cmake --build build-release
sudo cmake --install build-release                  # iloader, iloader-cli, desktop entry, icon
```

Needs clang, clang-tidy, clang-format, cmake, ninja and python3 to build. At run time:
`usbmuxd` (the system daemon; most distributions start it when a device is plugged in), a
Wayland compositor for the GUI, and a TrueType font (Noto Sans, DejaVu Sans or Liberation Sans).

## Using it

GUI: run `iloader` (or `iloader App.ipa`).
1. **Account** – sign in with your Apple ID. If Apple asks, enter the verification code.
2. Connect the device with a cable, unlock it and tap **Trust**. On iOS 16+ turn on
   Settings > Privacy & Security > **Developer Mode**.
3. **Install** – drop an `.ipa` on the window (or choose one) and press **Install**.
4. **My Apps** – shows when each app expires (7 days with a free account) and refreshes it.
   **Settings > Automatic refresh** re-signs apps every 6 hours in the background.

CLI:

```
iloader-cli devices                  connected devices
iloader-cli info                     device details and Developer Mode state
iloader-cli login [APPLE_ID]         sign in (password and 2FA code are prompted)
iloader-cli sideload App.ipa         sign with your account and install
iloader-cli list                     apps installed by iloader, with expiry
iloader-cli refresh [--all]          re-sign apps that expire within 2 days
iloader-cli timer on|off|status      automatic refresh (systemd user timer)
iloader-cli apps | install | uninstall | sign | anisette   (see iloader-cli with no arguments)
```

Free Apple ID limits (Apple's, not iLoader's): 3 sideloaded apps active per device, 10 new App
IDs per 7 days, and apps stop launching after 7 days unless refreshed. Apps are installed under a
bundle id with your team id appended (`com.example.app.ABCDE12345`), which is what allows a free
account to sign them.

What is stored in `~/.local/share/iloader` (all files mode 0600): the session token (never the
password), the development certificate and its private key, a copy of each installed `.ipa` for
refreshing, and the anisette machine identity.

## How it works

```
src/rt/       runtime: Vec, String, Result, Sort, files, time, base64/hex, epoll loop, C++ ABI stubs
src/fmt/      plist (XML + binary), JSON, zip (ZIP64), inflate/deflate, PNG
src/net/      sockets, TLS (mbedTLS), HTTP/1.1, WebSocket
src/crypto/   SHA-1/256/512, HMAC, PBKDF2, AES-CBC/GCM wrappers
src/device/   usbmuxd, lockdownd (TLS session from the pair record), AFC, installation_proxy
src/sign/     Mach-O signing (code directory, requirements, XML + DER entitlements, CMS),
              CodeResources, inside-out bundle signing, profiles and identities
src/apple/    anisette (v3 provisioning, v1 fallback), GrandSlam SRP-6a sign-in + 2FA,
              app tokens, developer services (teams, devices, certificates, App IDs, groups, profiles)
src/core/     the sideload pipeline, account and app records, the systemd refresh timer
src/ui/       Wayland client, software rasterizer, TrueType rasterizer, XKB keymaps, widgets
src/gui/      the application (pages, worker thread, file browser)
src/cli/      iloader-cli
```

Sideloading one app: register the device with the team, reuse or create the development
certificate (key generated locally, CSR submitted), create App IDs for the app and each extension
(plus app groups the app used), download their provisioning profiles, rewrite bundle ids, sign
every framework, dylib, extension and finally the app (entitlements from the profile), then
upload over AFC and install through installation_proxy.

## Testing

`cmake --build build --target check` runs everything below; the git hooks run the rule checks on
each commit (`git config core.hooksPath tools/hooks`).

- 39 unit tests (`build/iloader-tests`), including plist/zip fixtures written by Python,
  SRP vectors from an independent Python implementation, the compositor's real keymap, and
  glyph rasterization regressions.
- Signing: the fixture app (built with clang/ld64.lld: app, framework, unsigned dylib,
  universal dylib, extension) is signed and checked by `tools/verify_signed_ipa.py`, an
  independent verifier (page hashes, special slots, DER entitlements, CMS via OpenSSL,
  CodeResources).
- UI: `iloader --render DIR [--script FILE]` draws pages headlessly to PNG, replaying scripted
  clicks and typing (`tests/ui/smoke.script`).
- Against real hardware: device info, app listing and the AFC upload + install flow were run on
  an iPhone.

## Code rules

Enforced by `check` and the hooks (see `tools/lint` for the clang-tidy plugin):

| Rule | Enforced by |
|---|---|
| `_clang-format` formatting; every scope's `{` on its own line | `tools/check_format.sh` |
| Variables only at the top of a function | `iloader-decls-at-top` |
| No `auto`, no lambdas, no `goto`, no variables declared by macros | `iloader-no-auto`, `iloader-no-lambda`, `iloader-no-goto`, `iloader-no-macro-decls` |
| Functions/types/constants `CamelCase`; variables/members `lower_snake`; macros `UPPER_SNAKE` | `readability-identifier-naming` |
| No C++ standard library; binaries depend on libc (and libm) only | `tools/check_includes.sh`, `tools/check_deps.sh`, `-nostdlib++ -fno-exceptions -fno-rtti` |
| No global constructors/destructors; warnings are errors | compiler flags |
| No `Co-Authored-By` in commit messages | `tools/hooks/commit-msg`, `tools/check_commits.sh` |

## Notes

- mbedTLS is patched (`third_party/patches`) to accept the empty issuer names in
  libimobiledevice pair records; CMake applies the patch.
- Apple's root CA and WWDR G3 intermediate are embedded (`src/apple/certs.cpp`) because
  `gsa.apple.com` chains to Apple's own root.
- Anisette data comes from a public anisette-v3 server by default (configurable in Settings).
