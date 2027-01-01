#pragma once

#include "rt/bytes.h"
#include "rt/result.h"
#include "rt/str.h"
#include "rt/vec.h"

namespace rt
{

Result<Bytes> ReadFile (StrView path);
// Writes to a temporary file next to path and renames it over path, so readers never see a partial file.
Status WriteFileAtomic (StrView path, const void * data, usize size, u32 mode);
Status WriteFile (StrView path, const void * data, usize size);
// Like WriteFileAtomic but without waiting for the disk (no fsync): for unimportant state such as
// preferences, where a lost write after a crash is harmless and UI latency matters.
Status ReplaceFile (StrView path, const void * data, usize size, u32 mode);

bool                PathExists (StrView path);
bool                IsDirectory (StrView path);
Status              MakeDirs (StrView path, u32 mode);
Status              RemovePath (StrView path);           // File or empty directory; missing is not an error.
Status              RemoveTree (StrView path);           // Recursive; missing is not an error.
Result<Vec<String>> ListDirectory (StrView path);        // Names only, without "." and "..".
Result<u64>         FileSize (StrView path);

String  JoinPath (StrView a, StrView b);
StrView BaseName (StrView path);
StrView DirName (StrView path);

// XDG base directories with an "iloader" component appended, e.g. ~/.local/share/iloader.
String DataDir ();
String ConfigDir ();
String CacheDir ();

// Creates a fresh private directory under $XDG_RUNTIME_DIR or /tmp.
Result<String> MakeTempDir (StrView prefix);

}        // namespace rt
