#pragma once

#include "apple/anisette.h"
#include "rt/bytes.h"

namespace apple
{

enum class SecondFactor
{
    TrustedDevice,        // Code shown on the user's other Apple devices.
    Sms                   // Code sent by text message.
};

// Asks the user for a verification code. Returns false if the user cancels.
typedef bool (*CodePrompt) (void * ctx, SecondFactor kind, rt::String * code);

// A signed-in GrandSlam session.
struct GsaSession
{
    rt::String apple_id;
    rt::String adsid;              // Account identifier ("alternate DSID").
    rt::String idms_token;         // GsIdmsToken.
    rt::Bytes  session_key;        // "sk", keys app token requests.
    rt::Bytes  cookie;             // "c" from the decrypted session data.
};

struct AppToken
{
    rt::String token;
    i64        expiry;        // Unix seconds; 0 if unknown.
};

// Signs in with the Apple ID and password, running two-factor verification through prompt when
// Apple asks for it.
rt::Result<GsaSession> GsaLogin (rt::StrView apple_id, rt::StrView password, AnisetteProvider * anisette, CodePrompt prompt, void * ctx);

// Fetches a token for one of Apple's apps, e.g. "com.apple.gs.xcode.auth".
rt::Result<AppToken> GsaAppToken (const GsaSession & session, AnisetteProvider * anisette, rt::StrView app);

// Derives the SRP password key: PBKDF2-SHA256 over SHA-256(password) ("s2k") or its lowercase
// hex form ("s2k_fo").
rt::Result<rt::Bytes> GsaPasswordKey (rt::StrView password, const rt::Bytes & salt, u32 iterations, bool hex_variant);

}        // namespace apple
