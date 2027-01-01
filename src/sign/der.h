#pragma once

#include "rt/bytes.h"
#include "rt/str.h"

namespace sign
{

// Minimal DER encoder: each call appends one complete TLV to out.
namespace der
{

static const u8 Boolean     = 0x01;
static const u8 Integer     = 0x02;
static const u8 BitString   = 0x03;
static const u8 OctetString = 0x04;
static const u8 Null        = 0x05;
static const u8 Oid         = 0x06;
static const u8 Utf8String  = 0x0C;
static const u8 UtcTime     = 0x17;
static const u8 Sequence    = 0x30;
static const u8 Set         = 0x31;

void AppendLength (rt::Bytes * out, usize length);
void AppendTlv (rt::Bytes * out, u8 tag, const u8 * value, usize size);
void AppendTlv (rt::Bytes * out, u8 tag, const rt::Bytes & value);
// Dotted text form, e.g. "1.2.840.113549.1.7.2".
void AppendOid (rt::Bytes * out, rt::StrView dotted);
void AppendSmallInteger (rt::Bytes * out, i64 value);
void AppendBoolean (rt::Bytes * out, bool value);
void AppendUtf8 (rt::Bytes * out, rt::StrView text);
// A SET OF: elements (each a complete TLV) sorted by their encodings as DER requires.
void AppendSetOf (rt::Bytes * out, u8 tag, rt::Vec<rt::Bytes> * elements);

}        // namespace der

}        // namespace sign
