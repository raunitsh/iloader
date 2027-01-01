#pragma once

#include "fmt/plist.h"

namespace fmt
{

// JSON values map onto Plist: objects -> Dict, arrays -> Array, strings -> String,
// integral numbers -> Integer, other numbers -> Real, true/false -> Bool, null -> None.
rt::Result<Plist> ParseJson (rt::StrView text);
rt::String        WriteJson (const Plist & value);

}        // namespace fmt
