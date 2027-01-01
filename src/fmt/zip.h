#pragma once

#include "rt/bytes.h"
#include "rt/result.h"
#include "rt/str.h"
#include "rt/vec.h"

namespace fmt
{

struct ZipEntry
{
    rt::String path;        // Without a trailing slash for directories.
    u16        method;
    u32        crc;
    u64        compressed_size;
    u64        size;
    u64        local_header_offset;
    u32        mode;        // Unix mode when the archive recorded one, else 0.
    bool       is_directory;
    bool       is_symlink;
};

// Reads an archive held in memory (ZIP64 supported). The bytes must outlive the reader.
struct ZipReader
{
    const u8 *        data;
    usize             size;
    rt::Vec<ZipEntry> entries;

    rt::Status            Open (const u8 * bytes, usize length);
    rt::Result<rt::Bytes> Extract (const ZipEntry & entry) const;
};

// Writes an archive to memory.
struct ZipWriter
{
    rt::Bytes out;
    rt::Bytes central;
    u64       count;

    ZipWriter ();

    // compress chooses DEFLATE over storing; incompressible data is stored regardless.
    void AddFile (rt::StrView path, const u8 * data, usize size, u32 mode, bool compress);
    void AddDirectory (rt::StrView path);
    void AddSymlink (rt::StrView path, rt::StrView target);
    // Writes the central directory and returns the archive.
    rt::Bytes Finish ();

    void AddEntry (rt::StrView path, const u8 * stored, usize stored_size, usize size, u32 crc, u16 method, u32 mode);
};

}        // namespace fmt
