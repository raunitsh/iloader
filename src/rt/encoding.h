#pragma once

#include "rt/bytes.h"
#include "rt/result.h"
#include "rt/str.h"

namespace rt
{

String        Base64Encode (const u8 * data, usize size);
String        Base64UrlEncode (const u8 * data, usize size);        // No padding.
Result<Bytes> Base64Decode (StrView text);                          // Ignores whitespace.

String        HexEncode (const u8 * data, usize size);        // Lowercase.
Result<Bytes> HexDecode (StrView text);

// Appends code point cp as UTF-8.
void AppendUtf8 (String * out, u32 cp);

}        // namespace rt
