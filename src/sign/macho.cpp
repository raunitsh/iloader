// Mach-O code signing: builds the embedded signature (code directory, requirements,
// entitlements, CMS) and rewrites the load commands around it.

#include "crypto/digest.h"
#include "rt/log.h"
#include "rt/sort.h"
#include "sign/codesign.h"
#include "sign/der.h"

#include <string.h>

namespace sign
{

static const u32   MhMagic64      = 0xfeedfacf;
static const u32   MhMagic32      = 0xfeedface;
static const u32   FatMagic       = 0xcafebabe;
static const u32   FatMagic64     = 0xcafebabf;
static const u32   MhExecute      = 2;
static const u32   LcSegment64    = 0x19;
static const u32   LcCodeSig      = 0x1d;
static const u32   LcEncryption64 = 0x2c;
static const usize HeaderSize64   = 32;

static const u32 CsMagicCodeDirectory   = 0xfade0c02;
static const u32 CsMagicEmbeddedSig     = 0xfade0cc0;
static const u32 CsMagicRequirements    = 0xfade0c01;
static const u32 CsMagicEntitlements    = 0xfade7171;
static const u32 CsMagicDerEntitlements = 0xfade7172;
static const u32 CsMagicBlobWrapper     = 0xfade0b01;

static const u32 SlotCodeDirectory   = 0;
static const u32 SlotRequirements    = 2;
static const u32 SlotEntitlements    = 5;
static const u32 SlotDerEntitlements = 7;
static const u32 SlotSignature       = 0x10000;

static const u32   CodeDirectoryVersion = 0x20400;
static const usize CodeDirectoryHeader  = 88;
static const u32   PageShift            = 12;
static const usize PageSize             = 1 << PageShift;
static const u8    HashTypeSha256       = 2;
static const u64   ExecSegMainBinary    = 0x1;
static const u64   ExecSegAllowUnsigned = 0x10;
static const u64   LinkeditAlignment    = 0x4000;

static rt::Error
MachError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Parse, what);
}

CodeSignOptions::CodeSignOptions () :
    identifier (), team_id (), info_plist_hash (nullptr), resources_hash (nullptr), entitlements (nullptr), identity (nullptr)
{
}

bool
IsMachO (const u8 * data, usize size)
{
    u32 magic;

    if (size < 8)
    {
        return false;
    }
    magic = rt::ReadU32Le (data);
    if (magic == MhMagic64 || magic == MhMagic32)
    {
        return true;
    }
    // Java class files share 0xcafebabe; a universal binary has only a handful of slices.
    magic = rt::ReadU32Be (data);
    return (magic == FatMagic || magic == FatMagic64) && rt::ReadU32Be (data + 4) > 0 && rt::ReadU32Be (data + 4) < 20;
}

// --- DER entitlements

struct EntitlementEntry
{
    const rt::String * key;
    const fmt::Plist * value;
};

struct EntitlementEntryLess
{
    static bool
    Less (const EntitlementEntry & a, const EntitlementEntry & b)
    {
        usize common;
        int   order;

        common = a.key->Size () < b.key->Size () ? a.key->Size () : b.key->Size ();
        order  = memcmp (a.key->CStr (), b.key->CStr (), common);
        if (order != 0)
        {
            return order < 0;
        }
        return a.key->Size () < b.key->Size ();
    }
};

static void AppendDerValue (rt::Bytes * out, const fmt::Plist & value);

static void
AppendDerDict (rt::Bytes * out, const fmt::Plist & dict)
{
    rt::Vec<EntitlementEntry> entries;
    EntitlementEntry          entry;
    rt::Bytes                 body;
    rt::Bytes                 pair;
    usize                     i;

    for (i = 0; i < dict.keys.Size (); i++)
    {
        entry.key   = &dict.keys[i];
        entry.value = &dict.items[i];
        entries.Push (entry);
    }
    rt::Sort<EntitlementEntry, EntitlementEntryLess> (entries.Data (), entries.Size ());
    for (i = 0; i < entries.Size (); i++)
    {
        pair.Clear ();
        der::AppendUtf8 (&pair, entries[i].key->View ());
        AppendDerValue (&pair, *entries[i].value);
        der::AppendTlv (&body, der::Sequence, pair);
    }
    der::AppendTlv (out, 0xB0, body);
}

static void
AppendDerValue (rt::Bytes * out, const fmt::Plist & value)
{
    rt::Bytes body;
    usize     i;

    switch (value.type)
    {
        case fmt::PlistType::Bool:
            der::AppendBoolean (out, value.boolean);
            break;
        case fmt::PlistType::Integer:
            der::AppendSmallInteger (out, value.integer);
            break;
        case fmt::PlistType::String:
            der::AppendUtf8 (out, value.text.View ());
            break;
        case fmt::PlistType::Array:
            for (i = 0; i < value.items.Size (); i++)
            {
                AppendDerValue (&body, value.items[i]);
            }
            der::AppendTlv (out, der::Sequence, body);
            break;
        case fmt::PlistType::Dict:
            AppendDerDict (out, value);
            break;
        default:
            // Entitlements only use the types above; anything else is written as an empty string.
            der::AppendUtf8 (out, "");
            break;
    }
}

rt::Bytes
EncodeDerEntitlements (const fmt::Plist & entitlements)
{
    rt::Bytes body;
    rt::Bytes out;

    der::AppendSmallInteger (&body, 1);
    AppendDerDict (&body, entitlements);
    der::AppendTlv (&out, 0x70, body);
    return out;
}

// --- Blobs

static rt::Bytes
MakeBlob (u32 magic, const u8 * payload, usize size)
{
    rt::Bytes out;

    rt::PushU32Be (&out, magic);
    rt::PushU32Be (&out, (u32) (8 + size));
    out.Append (payload, size);
    return out;
}

static rt::Bytes
EmptyRequirements ()
{
    rt::Bytes out;

    rt::PushU32Be (&out, CsMagicRequirements);
    rt::PushU32Be (&out, 12);
    rt::PushU32Be (&out, 0);
    return out;
}

// --- Slice parsing

struct Segment
{
    usize command_offset;
    u64   vmaddr;
    u64   vmsize;
    u64   fileoff;
    u64   filesize;
};

struct SliceLayout
{
    u32     filetype;
    u32     ncmds;
    u32     sizeofcmds;
    bool    has_text;
    bool    has_linkedit;
    bool    has_signature;
    Segment text;
    Segment linkedit;
    usize   signature_command;
    u32     signature_offset;
    u32     signature_size;
    u64     first_section_offset;        // Lowest file offset of any section data, bounding the header.
};

static rt::Status
ParseSlice (const u8 * data, usize size, SliceLayout * layout)
{
    usize       offset;
    u32         i;
    u32         command;
    u32         command_size;
    Segment     segment;
    u32         section_count;
    u32         s;
    u64         section_offset;
    rt::StrView name;

    if (size < HeaderSize64 || rt::ReadU32Le (data) != MhMagic64)
    {
        return rt::Status::Fail (MachError ("not a 64-bit Mach-O"));
    }
    layout->filetype             = rt::ReadU32Le (data + 12);
    layout->ncmds                = rt::ReadU32Le (data + 16);
    layout->sizeofcmds           = rt::ReadU32Le (data + 20);
    layout->has_text             = false;
    layout->has_linkedit         = false;
    layout->has_signature        = false;
    layout->first_section_offset = size;
    if (HeaderSize64 + layout->sizeofcmds > size)
    {
        return rt::Status::Fail (MachError ("Mach-O load commands out of bounds"));
    }
    offset = HeaderSize64;
    for (i = 0; i < layout->ncmds; i++)
    {
        if (offset + 8 > HeaderSize64 + layout->sizeofcmds)
        {
            return rt::Status::Fail (MachError ("Mach-O load command out of bounds"));
        }
        command      = rt::ReadU32Le (data + offset);
        command_size = rt::ReadU32Le (data + offset + 4);
        if (command_size < 8 || offset + command_size > HeaderSize64 + layout->sizeofcmds)
        {
            return rt::Status::Fail (MachError ("Mach-O load command has a bad size"));
        }
        if (command == LcSegment64 && command_size >= 72)
        {
            segment.command_offset = offset;
            segment.vmaddr         = rt::ReadU64Le (data + offset + 24);
            segment.vmsize         = rt::ReadU64Le (data + offset + 32);
            segment.fileoff        = rt::ReadU64Le (data + offset + 40);
            segment.filesize       = rt::ReadU64Le (data + offset + 48);
            section_count          = rt::ReadU32Le (data + offset + 64);
            name                   = rt::StrView ((const char *) data + offset + 8, strnlen ((const char *) data + offset + 8, 16));
            if (name.Equals ("__TEXT"))
            {
                layout->text     = segment;
                layout->has_text = true;
            }
            else if (name.Equals ("__LINKEDIT"))
            {
                layout->linkedit     = segment;
                layout->has_linkedit = true;
            }
            for (s = 0; s < section_count && 72 + (usize) (s + 1) * 80 <= command_size; s++)
            {
                section_offset = rt::ReadU32Le (data + offset + 72 + (usize) s * 80 + 48);
                // Zero-fill sections (offset 0) have no file data.
                if (section_offset != 0 && section_offset < layout->first_section_offset)
                {
                    layout->first_section_offset = section_offset;
                }
            }
        }
        else if (command == LcCodeSig && command_size >= 16)
        {
            layout->has_signature     = true;
            layout->signature_command = offset;
            layout->signature_offset  = rt::ReadU32Le (data + offset + 8);
            layout->signature_size    = rt::ReadU32Le (data + offset + 12);
        }
        else if (command == LcEncryption64 && command_size >= 20 && rt::ReadU32Le (data + offset + 16) != 0)
        {
            return rt::Status::Fail (MachError ("the app is encrypted (an App Store build); sign a decrypted copy"));
        }
        offset += command_size;
    }
    if (!layout->has_linkedit)
    {
        return rt::Status::Fail (MachError ("Mach-O has no __LINKEDIT segment"));
    }
    if (layout->has_signature && (layout->signature_offset > size || layout->signature_offset < layout->linkedit.fileoff))
    {
        return rt::Status::Fail (MachError ("Mach-O code signature is out of place"));
    }
    return rt::Status::Ok ();
}

static u64
AlignUp (u64 value, u64 alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

static const fmt::Plist *
EntitlementFlag (const fmt::Plist * entitlements, rt::StrView key)
{
    if (entitlements == nullptr)
    {
        return nullptr;
    }
    return entitlements->Get (key);
}

static rt::Bytes
BuildCodeDirectory (const rt::Bytes & file, u64 code_limit, const SliceLayout & layout, const CodeSignOptions & options, const u8 special[][crypto::Sha256Size], u32 special_count)
{
    rt::Bytes          out;
    u32                code_slots;
    u32                identifier_offset;
    u32                team_offset;
    u32                hash_offset;
    u64                exec_flags;
    u32                i;
    u8                 hash[crypto::Sha256Size];
    u64                page_end;
    const fmt::Plist * allow;

    code_slots        = (u32) ((code_limit + PageSize - 1) / PageSize);
    identifier_offset = (u32) CodeDirectoryHeader;
    team_offset       = identifier_offset + (u32) options.identifier.size + 1;
    hash_offset       = team_offset + (u32) options.team_id.size + 1 + special_count * (u32) crypto::Sha256Size;
    exec_flags        = 0;
    if (layout.filetype == MhExecute)
    {
        exec_flags |= ExecSegMainBinary;
        allow = EntitlementFlag (options.entitlements, "get-task-allow");
        if (allow != nullptr && allow->Is (fmt::PlistType::Bool) && allow->boolean)
        {
            exec_flags |= ExecSegAllowUnsigned;
        }
    }

    rt::PushU32Be (&out, CsMagicCodeDirectory);
    rt::PushU32Be (&out, hash_offset + code_slots * (u32) crypto::Sha256Size);
    rt::PushU32Be (&out, CodeDirectoryVersion);
    rt::PushU32Be (&out, 0);        // Flags.
    rt::PushU32Be (&out, hash_offset);
    rt::PushU32Be (&out, identifier_offset);
    rt::PushU32Be (&out, special_count);
    rt::PushU32Be (&out, code_slots);
    rt::PushU32Be (&out, (u32) code_limit);
    out.Push ((u8) crypto::Sha256Size);
    out.Push (HashTypeSha256);
    out.Push (0);        // Platform.
    out.Push ((u8) PageShift);
    rt::PushU32Be (&out, 0);        // Spare.
    rt::PushU32Be (&out, 0);        // Scatter offset.
    rt::PushU32Be (&out, options.team_id.Empty () ? 0 : team_offset);
    rt::PushU32Be (&out, 0);        // Spare.
    rt::PushU64Be (&out, 0);        // 64-bit code limit (unused below 4 GiB).
    rt::PushU64Be (&out, layout.has_text ? layout.text.fileoff : 0);
    rt::PushU64Be (&out, layout.has_text ? layout.text.filesize : 0);
    rt::PushU64Be (&out, exec_flags);
    RT_ASSERT (out.Size () == CodeDirectoryHeader);

    rt::BytesAppend (&out, options.identifier);
    out.Push (0);
    rt::BytesAppend (&out, options.team_id);
    out.Push (0);
    // Special slots are stored in reverse: slot -N first, slot -1 just before the code slots.
    for (i = special_count; i > 0; i--)
    {
        out.Append (special[i - 1], crypto::Sha256Size);
    }
    for (i = 0; i < code_slots; i++)
    {
        page_end = (u64) (i + 1) * PageSize;
        if (page_end > code_limit)
        {
            page_end = code_limit;
        }
        crypto::Sha256 (file.Data () + (usize) i * PageSize, (usize) (page_end - (u64) i * PageSize), hash);
        out.Append (hash, crypto::Sha256Size);
    }
    return out;
}

static rt::Result<rt::Bytes>
SignSlice (const u8 * data, usize size, const CodeSignOptions & options)
{
    SliceLayout              layout;
    rt::Status               status;
    u64                      code_limit;
    rt::Bytes                requirements;
    rt::Bytes                entitlements;
    rt::Bytes                der_entitlements;
    rt::String               entitlements_xml;
    u8                       special[7][crypto::Sha256Size];
    u32                      special_count;
    u64                      cms_estimate;
    u64                      signature_estimate;
    u64                      reserved;
    rt::Bytes                file;
    usize                    command;
    u64                      linkedit_filesize;
    rt::Bytes                code_directory;
    rt::Result<rt::Bytes>    cms;
    rt::Bytes                superblob;
    u32                      blob_count;
    u32                      blob_offset;
    const mbedtls_x509_crt * cert;
    u64                      header_end;

    status = ParseSlice (data, size, &layout);
    if (status.Failed ())
    {
        return rt::Result<rt::Bytes>::Fail (status.error);
    }
    if (layout.has_signature)
    {
        code_limit = layout.signature_offset;
    }
    else
    {
        code_limit = AlignUp (layout.linkedit.fileoff + layout.linkedit.filesize, 16);
        header_end = HeaderSize64 + layout.sizeofcmds;
        if (header_end + 16 > layout.first_section_offset)
        {
            return rt::Result<rt::Bytes>::Fail (MachError ("no room in the Mach-O header for a code signature command"));
        }
    }

    memset (special, 0, sizeof (special));
    special_count = 0;
    if (options.info_plist_hash != nullptr)
    {
        memcpy (special[0], options.info_plist_hash, crypto::Sha256Size);
        special_count = 1;
    }
    requirements = EmptyRequirements ();
    crypto::Sha256 (requirements.Data (), requirements.Size (), special[1]);
    special_count = 2;
    if (options.resources_hash != nullptr)
    {
        memcpy (special[2], options.resources_hash, crypto::Sha256Size);
        special_count = 3;
    }
    if (options.entitlements != nullptr)
    {
        entitlements_xml = fmt::WritePlistXml (*options.entitlements);
        entitlements     = MakeBlob (CsMagicEntitlements, (const u8 *) entitlements_xml.CStr (), entitlements_xml.Size ());
        der_entitlements = EncodeDerEntitlements (*options.entitlements);
        der_entitlements = MakeBlob (CsMagicDerEntitlements, der_entitlements.Data (), der_entitlements.Size ());
        crypto::Sha256 (entitlements.Data (), entitlements.Size (), special[4]);
        crypto::Sha256 (der_entitlements.Data (), der_entitlements.Size (), special[6]);
        special_count = 7;
    }

    cms_estimate = 4096;
    for (cert = &options.identity->chain; cert != nullptr && cert->raw.len > 0; cert = cert->next)
    {
        cms_estimate += cert->raw.len;
    }
    signature_estimate = 12 + 5 * 8 + CodeDirectoryHeader + options.identifier.size + options.team_id.size + 2 + (7 + (code_limit + PageSize - 1) / PageSize) * crypto::Sha256Size + requirements.Size () + entitlements.Size () + der_entitlements.Size () + cms_estimate;
    reserved           = AlignUp (signature_estimate, 16);

    // Everything before the old signature stays; the old signature (if any) is dropped.
    file = rt::BytesFrom (data, (usize) (code_limit < size ? code_limit : size));
    file.Resize ((usize) code_limit);
    if (!layout.has_signature)
    {
        command = HeaderSize64 + layout.sizeofcmds;
        rt::WriteU32Le (file.Data () + command, LcCodeSig);
        rt::WriteU32Le (file.Data () + command + 4, 16);
        rt::WriteU32Le (file.Data () + 16, layout.ncmds + 1);
        rt::WriteU32Le (file.Data () + 20, layout.sizeofcmds + 16);
        layout.signature_command = command;
    }
    rt::WriteU32Le (file.Data () + layout.signature_command + 8, (u32) code_limit);
    rt::WriteU32Le (file.Data () + layout.signature_command + 12, (u32) reserved);
    linkedit_filesize = code_limit + reserved - layout.linkedit.fileoff;
    rt::WriteU64Le (file.Data () + layout.linkedit.command_offset + 48, linkedit_filesize);
    rt::WriteU64Le (file.Data () + layout.linkedit.command_offset + 32, AlignUp (linkedit_filesize, LinkeditAlignment));

    code_directory = BuildCodeDirectory (file, code_limit, layout, options, special, special_count);
    cms            = BuildCmsSignature (code_directory, *options.identity);
    if (cms.Failed ())
    {
        return cms;
    }

    blob_count  = options.entitlements != nullptr ? 5 : 3;
    blob_offset = 12 + blob_count * 8;
    rt::PushU32Be (&superblob, CsMagicEmbeddedSig);
    rt::PushU32Be (&superblob, 0);        // Length, patched below.
    rt::PushU32Be (&superblob, blob_count);
    rt::PushU32Be (&superblob, SlotCodeDirectory);
    rt::PushU32Be (&superblob, blob_offset);
    blob_offset += (u32) code_directory.Size ();
    rt::PushU32Be (&superblob, SlotRequirements);
    rt::PushU32Be (&superblob, blob_offset);
    blob_offset += (u32) requirements.Size ();
    if (options.entitlements != nullptr)
    {
        rt::PushU32Be (&superblob, SlotEntitlements);
        rt::PushU32Be (&superblob, blob_offset);
        blob_offset += (u32) entitlements.Size ();
        rt::PushU32Be (&superblob, SlotDerEntitlements);
        rt::PushU32Be (&superblob, blob_offset);
        blob_offset += (u32) der_entitlements.Size ();
    }
    rt::PushU32Be (&superblob, SlotSignature);
    rt::PushU32Be (&superblob, blob_offset);
    superblob.Append (code_directory.Data (), code_directory.Size ());
    superblob.Append (requirements.Data (), requirements.Size ());
    superblob.Append (entitlements.Data (), entitlements.Size ());
    superblob.Append (der_entitlements.Data (), der_entitlements.Size ());
    rt::PushU32Be (&superblob, CsMagicBlobWrapper);
    rt::PushU32Be (&superblob, (u32) (8 + cms.value.Size ()));
    superblob.Append (cms.value.Data (), cms.value.Size ());
    rt::WriteU32Be (superblob.Data () + 4, (u32) superblob.Size ());
    if (superblob.Size () > reserved)
    {
        return rt::Result<rt::Bytes>::Fail (MachError ("code signature larger than the space reserved for it"));
    }
    file.Append (superblob.Data (), superblob.Size ());
    file.Resize ((usize) (code_limit + reserved));
    return rt::Result<rt::Bytes>::Ok (rt::Move (file));
}

static fmt::Plist
EntitlementsFromSlice (const u8 * data, usize size)
{
    SliceLayout            layout;
    rt::Status             status;
    const u8 *             blob;
    u32                    count;
    u32                    i;
    u32                    type;
    u32                    offset;
    u32                    length;
    rt::Result<fmt::Plist> parsed;

    status = ParseSlice (data, size, &layout);
    if (status.Failed () || !layout.has_signature || (u64) layout.signature_offset + layout.signature_size > size || layout.signature_size < 12)
    {
        return fmt::Plist::MakeDict ();
    }
    blob = data + layout.signature_offset;
    if (rt::ReadU32Be (blob) != CsMagicEmbeddedSig)
    {
        return fmt::Plist::MakeDict ();
    }
    count = rt::ReadU32Be (blob + 8);
    for (i = 0; i < count && 12 + (usize) (i + 1) * 8 <= layout.signature_size; i++)
    {
        type   = rt::ReadU32Be (blob + 12 + i * 8);
        offset = rt::ReadU32Be (blob + 16 + i * 8);
        if (type != SlotEntitlements || (u64) offset + 8 > layout.signature_size)
        {
            continue;
        }
        length = rt::ReadU32Be (blob + offset + 4);
        if (rt::ReadU32Be (blob + offset) != CsMagicEntitlements || length < 8 || (u64) offset + length > layout.signature_size)
        {
            break;
        }
        parsed = fmt::ParsePlist (blob + offset + 8, length - 8);
        if (!parsed.Failed () && parsed.value.Is (fmt::PlistType::Dict))
        {
            return rt::Move (parsed.value);
        }
        break;
    }
    return fmt::Plist::MakeDict ();
}

rt::Result<fmt::Plist>
ReadEntitlements (const u8 * data, usize size)
{
    u32 count;
    u32 i;
    u64 offset;
    u64 slice_size;

    if (size >= 4 && rt::ReadU32Le (data) == MhMagic64)
    {
        return rt::Result<fmt::Plist>::Ok (EntitlementsFromSlice (data, size));
    }
    if (size < 8 || rt::ReadU32Be (data) != FatMagic)
    {
        return rt::Result<fmt::Plist>::Fail (MachError ("not a supported Mach-O"));
    }
    count = rt::ReadU32Be (data + 4);
    for (i = 0; i < count && 8 + (usize) (i + 1) * 20 <= size; i++)
    {
        offset     = rt::ReadU32Be (data + 8 + i * 20 + 8);
        slice_size = rt::ReadU32Be (data + 8 + i * 20 + 12);
        if (offset + slice_size <= size && slice_size >= 4 && rt::ReadU32Le (data + offset) == MhMagic64)
        {
            return rt::Result<fmt::Plist>::Ok (EntitlementsFromSlice (data + offset, (usize) slice_size));
        }
    }
    return rt::Result<fmt::Plist>::Ok (fmt::Plist::MakeDict ());
}

struct FatSlice
{
    u32       cputype;
    u32       cpusubtype;
    u32       align;
    rt::Bytes data;
};

rt::Result<rt::Bytes>
SignMachO (const u8 * data, usize size, const CodeSignOptions & options)
{
    u32                   magic;
    bool                  wide;
    u32                   count;
    u32                   i;
    usize                 entry;
    u64                   offset;
    u64                   slice_size;
    rt::Vec<FatSlice>     slices;
    FatSlice              slice;
    rt::Result<rt::Bytes> signed_slice;
    rt::Bytes             out;
    u64                   position;

    RT_ASSERT (options.identity != nullptr);
    if (size >= 4 && rt::ReadU32Le (data) == MhMagic64)
    {
        return SignSlice (data, size, options);
    }
    magic = size >= 8 ? rt::ReadU32Be (data) : 0;
    if (magic != FatMagic && magic != FatMagic64)
    {
        return rt::Result<rt::Bytes>::Fail (MachError ("not a supported Mach-O (only 64-bit code is signed)"));
    }
    wide  = magic == FatMagic64;
    count = rt::ReadU32Be (data + 4);
    for (i = 0; i < count; i++)
    {
        entry = 8 + (usize) i * (wide ? 32 : 20);
        if (entry + (wide ? 32 : 20) > size)
        {
            return rt::Result<rt::Bytes>::Fail (MachError ("universal binary header out of bounds"));
        }
        slice.cputype    = rt::ReadU32Be (data + entry);
        slice.cpusubtype = rt::ReadU32Be (data + entry + 4);
        offset           = wide ? rt::ReadU64Be (data + entry + 8) : rt::ReadU32Be (data + entry + 8);
        slice_size       = wide ? rt::ReadU64Be (data + entry + 16) : rt::ReadU32Be (data + entry + 12);
        slice.align      = rt::ReadU32Be (data + entry + (wide ? 24 : 16));
        if (offset + slice_size > size || slice_size < 4)
        {
            return rt::Result<rt::Bytes>::Fail (MachError ("universal binary slice out of bounds"));
        }
        if (rt::ReadU32Le (data + offset) != MhMagic64)
        {
            rt::LogDebug ("dropping 32-bit slice (cputype %u)", slice.cputype);
            continue;
        }
        signed_slice = SignSlice (data + offset, (usize) slice_size, options);
        if (signed_slice.Failed ())
        {
            return signed_slice;
        }
        slice.data = rt::Move (signed_slice.value);
        slices.Push (rt::Move (slice));
    }
    if (slices.Empty ())
    {
        return rt::Result<rt::Bytes>::Fail (MachError ("binary has no 64-bit slices"));
    }

    rt::PushU32Be (&out, FatMagic);
    rt::PushU32Be (&out, (u32) slices.Size ());
    position = 8 + slices.Size () * 20;
    for (i = 0; i < slices.Size (); i++)
    {
        position = AlignUp (position, (u64) 1 << slices[i].align);
        rt::PushU32Be (&out, slices[i].cputype);
        rt::PushU32Be (&out, slices[i].cpusubtype);
        rt::PushU32Be (&out, (u32) position);
        rt::PushU32Be (&out, (u32) slices[i].data.Size ());
        rt::PushU32Be (&out, slices[i].align);
        position += slices[i].data.Size ();
    }
    for (i = 0; i < slices.Size (); i++)
    {
        out.Resize ((usize) AlignUp (out.Size (), (u64) 1 << slices[i].align));
        out.Append (slices[i].data.Data (), slices[i].data.Size ());
    }
    return rt::Result<rt::Bytes>::Ok (rt::Move (out));
}

}        // namespace sign
