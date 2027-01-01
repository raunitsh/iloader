#pragma once

#include "fmt/plist.h"
#include "rt/bytes.h"
#include "sign/identity.h"

namespace sign
{

struct CodeSignOptions
{
    rt::StrView             identifier;
    rt::StrView             team_id;
    const u8 *              info_plist_hash;        // SHA-256 of the bundle's Info.plist, or null.
    const u8 *              resources_hash;         // SHA-256 of _CodeSignature/CodeResources, or null.
    const fmt::Plist *      entitlements;           // Dict, or null for none.
    const SigningIdentity * identity;

    CodeSignOptions ();
};

// True if data starts like a Mach-O or universal binary.
bool IsMachO (const u8 * data, usize size);

// Signs every slice of a thin or universal Mach-O and returns the new file. 32-bit slices in a
// universal binary are dropped (iOS 11+ runs only 64-bit code).
rt::Result<rt::Bytes> SignMachO (const u8 * data, usize size, const CodeSignOptions & options);

// The XML entitlements embedded in an existing signature (first 64-bit slice), or an empty dict
// when the binary has none.
rt::Result<fmt::Plist> ReadEntitlements (const u8 * data, usize size);

// Apple's DER entitlements format (blob 0xfade7172), required by iOS 15+.
rt::Bytes EncodeDerEntitlements (const fmt::Plist & entitlements);

// CMS SignedData (detached) over a code directory, with Apple's cdhash attributes.
rt::Result<rt::Bytes> BuildCmsSignature (const rt::Bytes & code_directory, const SigningIdentity & identity);

}        // namespace sign
