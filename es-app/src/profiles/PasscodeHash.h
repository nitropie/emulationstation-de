//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  PasscodeHash.h
//
//  PBKDF2-HMAC-SHA256 passcode storage shared with nitropie-session.
//
//  The stored format is shared with nitropied and verified byte-for-byte against the
//  same golden vectors the Rust supervisor uses:
//
//      pbkdf2_sha256$100000$<base64_salt>$<base64_derived_key>
//
//  PBKDF2-HMAC-SHA256, 100 000 iterations, a 16-byte CSPRNG salt and a 32-byte
//  derived key. Verification compares the derived keys in constant time.
//

#ifndef ES_APP_PROFILES_PASSCODE_HASH_H
#define ES_APP_PROFILES_PASSCODE_HASH_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace PasscodeHash
{
    constexpr const char* sAlgorithm {"pbkdf2_sha256"};
    constexpr std::uint32_t sIterations {100000};
    constexpr std::size_t sSaltLength {16};
    constexpr std::size_t sDerivedKeyLength {32};

    // The passcode itself is 6..=64 ASCII digits, mirrored from the supervisor.
    constexpr std::size_t sMinDigits {6};
    constexpr std::size_t sMaxDigits {64};

    std::string encodeBase64(const std::vector<unsigned char>& data);

    // Strict decoder: the length must be a multiple of four, only the last
    // group may be padded, and an unknown character is an error.
    bool decodeBase64(const std::string& text,
                      std::vector<unsigned char>& data,
                      std::string& error);

    std::vector<unsigned char> pbkdf2HmacSha256(const std::string& passcode,
                                                const std::vector<unsigned char>& salt,
                                                std::uint32_t iterations,
                                                std::size_t derivedKeyLength);

    bool isValidPasscode(const std::string& passcode);

    std::string formatStored(const std::vector<unsigned char>& salt,
                             const std::vector<unsigned char>& derivedKey);

    // Accepts only the locked parameter set: algorithm, iteration count, salt
    // and derived-key length. Anything else is refused with a reason.
    bool parseStored(const std::string& stored,
                     std::vector<unsigned char>& salt,
                     std::vector<unsigned char>& derivedKey,
                     std::string& error);

    // Constant-time comparison of two derived keys.
    bool constantTimeEqual(const std::vector<unsigned char>& left,
                           const std::vector<unsigned char>& right);

    bool randomSalt(std::vector<unsigned char>& salt, std::string& error);

    bool hashWithSalt(const std::string& passcode,
                      const std::vector<unsigned char>& salt,
                      std::string& stored,
                      std::string& error);

    bool hash(const std::string& passcode, std::string& stored, std::string& error);

    // False for a malformed stored hash, a malformed passcode or a mismatch.
    bool verify(const std::string& stored, const std::string& passcode);
} // namespace PasscodeHash

#endif // ES_APP_PROFILES_PASSCODE_HASH_H
