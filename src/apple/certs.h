#pragma once

#include "rt/types.h"

namespace apple
{

// "Apple Root CA" (DER). Anchors gsa.apple.com, which the system CA bundle does not trust.
extern const u8    AppleRootCa[];
extern const usize AppleRootCaSize;

// "Apple Worldwide Developer Relations Certification Authority" G3 (DER), the issuer of free
// Apple Development certificates; included in code signatures so the chain can be built.
extern const u8    AppleWwdrG3[];
extern const usize AppleWwdrG3Size;

}        // namespace apple
