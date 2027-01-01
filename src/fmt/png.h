#pragma once

#include "rt/bytes.h"

namespace fmt
{

// Encodes premultiplied ARGB8888 pixels (as drawn by ui::Canvas) as an RGBA PNG.
rt::Bytes WritePng (const u32 * pixels, i32 width, i32 height);

}        // namespace fmt
