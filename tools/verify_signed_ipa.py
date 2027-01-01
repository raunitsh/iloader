#!/usr/bin/env python3
"""Independent checker for IPAs signed by iLoader (dev tool; shares no code with the signer).

Usage: verify_signed_ipa.py SIGNED.ipa [--expect-team TEAMID] [--expect-id BUNDLE_ID]

For every bundle and Mach-O it re-derives what the signature must contain and compares:
  - zip integrity (Python's zipfile, CRCs)
  - Mach-O layout: LC_CODE_SIGNATURE at the end of __LINKEDIT, sizes consistent
  - code directory: page hashes over the file, special slots (Info.plist, requirements,
    CodeResources, entitlements, DER entitlements), identifier, team
  - DER entitlements decode to the same values as the XML entitlements
  - CMS: OpenSSL verifies the signature over the code directory; message digest and
    Apple cdhash attributes match
  - _CodeSignature/CodeResources: every files/files2 hash matches the archive contents
"""

import hashlib
import os
import plistlib
import struct
import subprocess
import sys
import tempfile
import zipfile

errors = []


def fail(message):
    errors.append(message)
    print("  FAIL " + message)


def is_macho(data):
    if len(data) < 8:
        return False
    if struct.unpack("<I", data[:4])[0] in (0xFEEDFACF, 0xFEEDFACE):
        return True
    magic, count = struct.unpack(">II", data[:8])
    return magic in (0xCAFEBABE, 0xCAFEBABF) and 0 < count < 20


def slices(data):
    if struct.unpack("<I", data[:4])[0] == 0xFEEDFACF:
        return [(0, len(data))]
    magic, count = struct.unpack(">II", data[:8])
    out = []
    for i in range(count):
        cpu, sub, offset, size, align = struct.unpack(">IIIII", data[8 + 20 * i: 28 + 20 * i])
        if offset % (1 << align):
            fail("fat slice %d is not aligned to 2^%d" % (i, align))
        out.append((offset, size))
    return out


def parse_der(data, pos=0):
    tag = data[pos]
    length = data[pos + 1]
    pos += 2
    if length & 0x80:
        n = length & 0x7F
        length = int.from_bytes(data[pos:pos + n], "big")
        pos += n
    return tag, data[pos:pos + length], pos + length


def der_value(tag, body):
    if tag == 0x01:
        return body != b"\x00"
    if tag == 0x02:
        return int.from_bytes(body, "big", signed=True)
    if tag == 0x0C:
        return body.decode()
    if tag == 0x30:
        items, pos = [], 0
        while pos < len(body):
            t, b, pos = parse_der(body, pos)
            items.append(der_value(t, b))
        return items
    if tag == 0xB0:
        result, pos, last_key = {}, 0, None
        while pos < len(body):
            t, pair, pos = parse_der(body, pos)
            if t != 0x30:
                fail("DER entitlements: dict entry is not a SEQUENCE")
            kt, kb, kpos = parse_der(pair)
            vt, vb, _ = parse_der(pair, kpos)
            key = kb.decode()
            if last_key is not None and key.encode() <= last_key.encode():
                fail("DER entitlements: keys not sorted (%s after %s)" % (key, last_key))
            last_key = key
            result[key] = der_value(vt, vb)
        return result
    fail("DER entitlements: unexpected tag 0x%02x" % tag)
    return None


def check_cms(cms, code_directory, label):
    with tempfile.TemporaryDirectory() as tmp:
        sig_path = os.path.join(tmp, "sig.der")
        cd_path = os.path.join(tmp, "cd.bin")
        open(sig_path, "wb").write(cms)
        open(cd_path, "wb").write(code_directory)
        result = subprocess.run(["openssl", "cms", "-verify", "-binary", "-inform", "DER", "-in", sig_path,
                                 "-content", cd_path, "-noverify", "-purpose", "any", "-out", os.devnull],
                                capture_output=True, text=True)
        if result.returncode != 0:
            fail("%s: OpenSSL rejects the CMS signature: %s" % (label, result.stderr.strip()))
        dump = subprocess.run(["openssl", "cms", "-cmsout", "-print", "-inform", "DER", "-in", sig_path],
                              capture_output=True, text=True).stdout
    full = hashlib.sha256(code_directory).hexdigest()
    flat = dump.replace(" ", "").replace("-", "").replace("\n", "").lower()
    if full not in flat:
        fail("%s: CMS does not carry the code directory's SHA-256 (message digest / cdhashes2)" % label)
    if "1.2.840.113635.100.9.1" not in dump or "1.2.840.113635.100.9.2" not in dump:
        fail("%s: CMS lacks Apple's cdhash attributes" % label)


def check_slice(data, label, expect):
    magic, cputype, subtype, filetype, ncmds, sizeofcmds = struct.unpack("<IiIIII", data[:24])
    if magic != 0xFEEDFACF:
        fail("%s: slice is not 64-bit Mach-O" % label)
        return None
    pos, linkedit, text, sig = 32, None, None, None
    for _ in range(ncmds):
        cmd, size = struct.unpack("<II", data[pos:pos + 8])
        if cmd == 0x19:
            name = data[pos + 8:pos + 24].rstrip(b"\0")
            vmaddr, vmsize, fileoff, filesize = struct.unpack("<QQQQ", data[pos + 24:pos + 56])
            if name == b"__LINKEDIT":
                linkedit = (fileoff, filesize, vmsize)
            if name == b"__TEXT":
                text = (fileoff, filesize)
        if cmd == 0x1D:
            sig = struct.unpack("<II", data[pos + 8:pos + 16])
        pos += size
    if sig is None or linkedit is None:
        fail("%s: no LC_CODE_SIGNATURE / __LINKEDIT" % label)
        return None
    dataoff, datasize = sig
    if dataoff + datasize != len(data):
        fail("%s: signature does not end the slice (%d+%d != %d)" % (label, dataoff, datasize, len(data)))
    if linkedit[0] + linkedit[1] != len(data):
        fail("%s: __LINKEDIT does not cover the signature" % label)
    if linkedit[2] < linkedit[1]:
        fail("%s: __LINKEDIT vmsize smaller than filesize" % label)
    if dataoff % 16:
        fail("%s: signature not 16-byte aligned" % label)

    blob = data[dataoff:dataoff + datasize]
    smagic, slength, count = struct.unpack(">III", blob[:12])
    if smagic != 0xFADE0CC0:
        fail("%s: bad superblob magic" % label)
        return None
    blobs = {}
    for i in range(count):
        btype, boff = struct.unpack(">II", blob[12 + 8 * i:20 + 8 * i])
        bmagic, blen = struct.unpack(">II", blob[boff:boff + 8])
        blobs[btype] = blob[boff:boff + blen]
    cd = blobs.get(0)
    if cd is None:
        fail("%s: no code directory" % label)
        return None
    (cmagic, clen, version, flags, hash_off, ident_off, n_special, n_code, code_limit, hash_size, hash_type,
     platform, page_shift, _, _, team_off) = struct.unpack(">IIIIIIIIIBBBBIII", cd[:52])
    exec_base, exec_limit, exec_flags = struct.unpack(">QQQ", cd[64:88])
    if hash_size != 32 or hash_type != 2:
        fail("%s: code directory is not SHA-256" % label)
    if code_limit != dataoff:
        fail("%s: codeLimit %d != signature offset %d" % (label, code_limit, dataoff))
    page = 1 << page_shift
    if n_code != (code_limit + page - 1) // page:
        fail("%s: wrong number of code slots" % label)
    for i in range(n_code):
        want = hashlib.sha256(data[i * page:min((i + 1) * page, code_limit)]).digest()
        if cd[hash_off + 32 * i:hash_off + 32 * (i + 1)] != want:
            fail("%s: page %d hash mismatch" % (label, i))
            break
    identifier = cd[ident_off:cd.index(b"\0", ident_off)].decode()
    team = cd[team_off:cd.index(b"\0", team_off)].decode() if team_off else ""
    if text and (exec_base, exec_limit) != text:
        fail("%s: exec segment does not match __TEXT" % label)
    if filetype == 2 and not exec_flags & 1:
        fail("%s: main executable lacks CS_EXECSEG_MAIN_BINARY" % label)

    def special(slot):
        if slot > n_special:
            return None
        return cd[hash_off - 32 * slot:hash_off - 32 * (slot - 1)]

    if special(2) != hashlib.sha256(blobs.get(2, b"")).digest():
        fail("%s: requirements slot mismatch" % label)
    entitlements = None
    if 5 in blobs:
        if special(5) != hashlib.sha256(blobs[5]).digest():
            fail("%s: entitlements slot mismatch" % label)
        if special(7) != hashlib.sha256(blobs.get(7, b"")).digest():
            fail("%s: DER entitlements slot mismatch" % label)
        entitlements = plistlib.loads(blobs[5][8:])
        tag, body, _ = parse_der(blobs[7][8:])
        vtag, vbody, vpos = parse_der(body)
        dtag, dbody, _ = parse_der(body, vpos)
        if tag != 0x70 or vbody != b"\x01":
            fail("%s: DER entitlements header wrong" % label)
        if der_value(dtag, dbody) != entitlements:
            fail("%s: DER entitlements differ from XML entitlements" % label)
    if 0x10000 not in blobs:
        fail("%s: no CMS signature" % label)
    else:
        check_cms(blobs[0x10000][8:], cd, label)
    if expect.get("team") and team != expect["team"]:
        fail("%s: team %r, expected %r" % (label, team, expect["team"]))
    return {"identifier": identifier, "team": team, "special": special, "entitlements": entitlements}


def check_code_resources(files, bundle, executable, label):
    raw = files.get(bundle + "/_CodeSignature/CodeResources")
    if raw is None:
        fail("%s: no _CodeSignature/CodeResources" % label)
        return
    resources = plistlib.loads(raw)
    members = {p[len(bundle) + 1:]: d for p, d in files.items() if p.startswith(bundle + "/")}
    expected2 = set(k for k in members if k not in (executable, "_CodeSignature/CodeResources", "Info.plist", "PkgInfo"))
    if set(resources["files2"]) != expected2:
        fail("%s: files2 keys differ: missing %s, extra %s" % (label, sorted(expected2 - set(resources["files2"]))[:5], sorted(set(resources["files2"]) - expected2)[:5]))
    for name, entry in resources["files2"].items():
        data = members.get(name)
        if data is None:
            continue
        if entry["hash2"] != hashlib.sha256(data).digest() or entry["hash"] != hashlib.sha1(data).digest():
            fail("%s: CodeResources hash mismatch for %s" % (label, name))
    for name, entry in resources["files"].items():
        digest = entry["hash"] if isinstance(entry, dict) else entry
        if name in members and digest != hashlib.sha1(members[name]).digest():
            fail("%s: CodeResources v1 hash mismatch for %s" % (label, name))


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 2
    expect = {}
    if "--expect-team" in args:
        expect["team"] = args[args.index("--expect-team") + 1]
    if "--expect-id" in args:
        expect["id"] = args[args.index("--expect-id") + 1]
    archive = zipfile.ZipFile(args[0])
    bad = archive.testzip()
    if bad:
        fail("zip entry %s is corrupt" % bad)
    files = {i.filename: archive.read(i) for i in archive.infolist() if not i.is_dir()}
    bundles = sorted({p.rsplit("/", 1)[0] for p in files if p.endswith("/Info.plist") and p.rsplit("/", 1)[0].endswith((".app", ".appex", ".framework"))})
    if any("/Watch/" in p for p in files):
        fail("Watch directory was not removed")
    checked = 0
    for bundle in bundles:
        info_raw = files[bundle + "/Info.plist"]
        info = plistlib.loads(info_raw)
        executable = info["CFBundleExecutable"]
        label = bundle.split("/")[-1]
        print("bundle %s (%s)" % (label, info["CFBundleIdentifier"]))
        check_code_resources(files, bundle, executable, label)
        data = files.get(bundle + "/" + executable)
        if data is None:
            fail("%s: executable missing" % label)
            continue
        for offset, size in slices(data):
            result = check_slice(data[offset:offset + size], label + "/" + executable, expect)
            checked += 1
            if result is None:
                continue
            if result["identifier"] != info["CFBundleIdentifier"]:
                fail("%s: identifier %s != CFBundleIdentifier %s" % (label, result["identifier"], info["CFBundleIdentifier"]))
            if result["special"](1) != hashlib.sha256(info_raw).digest():
                fail("%s: Info.plist slot mismatch" % label)
            if result["special"](3) != hashlib.sha256(files[bundle + "/_CodeSignature/CodeResources"]).digest():
                fail("%s: CodeResources slot mismatch" % label)
            if not bundle.endswith(".framework"):
                if result["entitlements"] is None:
                    fail("%s: no entitlements" % label)
                elif result["entitlements"].get("application-identifier") != result["team"] + "." + info["CFBundleIdentifier"]:
                    fail("%s: application-identifier %s does not match team and bundle id" % (label, result["entitlements"].get("application-identifier")))
                if bundle + "/embedded.mobileprovision" not in files:
                    fail("%s: no embedded.mobileprovision" % label)
        if bundle.count("/") == 1 and expect.get("id") and info["CFBundleIdentifier"] != expect["id"]:
            fail("app bundle id %s, expected %s" % (info["CFBundleIdentifier"], expect["id"]))
    for path, data in files.items():
        inside_bundle_exe = any(path == b + "/" + plistlib.loads(files[b + "/Info.plist"])["CFBundleExecutable"] for b in bundles)
        if is_macho(data) and not inside_bundle_exe:
            for offset, size in slices(data):
                check_slice(data[offset:offset + size], path.split("/")[-1], expect)
                checked += 1
    print("%d Mach-O slices checked, %d problems" % (checked, len(errors)))
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
