//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  PasscodeHash.cpp
//
//  PBKDF2-HMAC-SHA256 passcode storage. Dependency-free on purpose: the same
//  algorithm and the same golden vectors are implemented in nitropie-session,
//  so a dependency update can never silently change the stored format.
//

#include "profiles/PasscodeHash.h"

#include "profiles/RevisionStore.h"

#include <algorithm>
#include <array>
#include <random>

namespace
{
    // HMAC-SHA256 block size.
    constexpr std::size_t sBlockLength {64};

    std::array<unsigned char, 32> sha256(const unsigned char* data, const std::size_t size)
    {
        ProfileRevision::Sha256 hash;
        hash.update(data, size);
        return hash.digest();
    }

    std::array<unsigned char, 32> hmacSha256(const std::string& key,
                                             const unsigned char* message,
                                             const std::size_t size)
    {
        std::array<unsigned char, sBlockLength> block {};
        if (key.size() > sBlockLength) {
            const auto digest {sha256(reinterpret_cast<const unsigned char*>(key.data()),
                                      key.size())};
            std::copy(digest.begin(), digest.end(), block.begin());
        }
        else {
            std::copy(key.begin(), key.end(), block.begin());
        }

        std::array<unsigned char, sBlockLength> inner {};
        std::array<unsigned char, sBlockLength> outer {};
        for (std::size_t index {0}; index < sBlockLength; ++index) {
            inner[index] = block[index] ^ 0x36;
            outer[index] = block[index] ^ 0x5c;
        }

        std::vector<unsigned char> step;
        step.reserve(sBlockLength + size);
        step.insert(step.end(), inner.begin(), inner.end());
        step.insert(step.end(), message, message + size);
        const auto innerDigest {sha256(step.data(), step.size())};

        std::array<unsigned char, sBlockLength + 32> outerInput {};
        std::copy(outer.begin(), outer.end(), outerInput.begin());
        std::copy(innerDigest.begin(), innerDigest.end(), outerInput.begin() + sBlockLength);
        return sha256(outerInput.data(), outerInput.size());
    }

    constexpr char sAlphabet[] {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"};

    int base64Value(const char character)
    {
        if (character >= 'A' && character <= 'Z')
            return character - 'A';
        if (character >= 'a' && character <= 'z')
            return character - 'a' + 26;
        if (character >= '0' && character <= '9')
            return character - '0' + 52;
        if (character == '+')
            return 62;
        if (character == '/')
            return 63;
        return -1;
    }
} // namespace

namespace PasscodeHash
{
    std::string encodeBase64(const std::vector<unsigned char>& data)
    {
        std::string out;
        out.reserve((data.size() + 2) / 3 * 4);
        for (std::size_t index {0}; index < data.size(); index += 3) {
            const std::size_t remaining {data.size() - index};
            const unsigned int first {data[index]};
            const unsigned int second {remaining > 1 ? data[index + 1] : 0};
            const unsigned int third {remaining > 2 ? data[index + 2] : 0};
            const unsigned int triple {(first << 16) | (second << 8) | third};
            out.push_back(sAlphabet[(triple >> 18) & 0x3F]);
            out.push_back(sAlphabet[(triple >> 12) & 0x3F]);
            out.push_back(remaining > 1 ? sAlphabet[(triple >> 6) & 0x3F] : '=');
            out.push_back(remaining > 2 ? sAlphabet[triple & 0x3F] : '=');
        }
        return out;
    }

    bool decodeBase64(const std::string& text,
                      std::vector<unsigned char>& data,
                      std::string& error)
    {
        data.clear();
        error.clear();
        if (text.size() % 4 != 0) {
            error = "base64 length is not a multiple of four";
            return false;
        }

        std::size_t padding {0};
        while (padding < text.size() && text[text.size() - 1 - padding] == '=')
            ++padding;
        if (padding > 2) {
            error = "base64 has more than two padding characters";
            return false;
        }

        for (std::size_t index {0}; index < text.size(); index += 4) {
            const bool last {index + 4 == text.size()};
            std::array<unsigned int, 4> values {};
            for (std::size_t slot {0}; slot < 4; ++slot) {
                const char character {text[index + slot]};
                if (character == '=') {
                    if (!last || slot < 4 - padding) {
                        error = "base64 has a misplaced padding character";
                        return false;
                    }
                    values[slot] = 0;
                    continue;
                }
                const int value {base64Value(character)};
                if (value < 0) {
                    error = std::string {"base64 has an invalid character '"} + character + "'";
                    return false;
                }
                values[slot] = static_cast<unsigned int>(value);
            }
            const unsigned int triple {(values[0] << 18) | (values[1] << 12) | (values[2] << 6) |
                                       values[3]};
            data.push_back(static_cast<unsigned char>(triple >> 16));
            if (!(last && padding >= 2))
                data.push_back(static_cast<unsigned char>(triple >> 8));
            if (!(last && padding >= 1))
                data.push_back(static_cast<unsigned char>(triple));
        }
        return true;
    }

    std::vector<unsigned char> pbkdf2HmacSha256(const std::string& passcode,
                                                const std::vector<unsigned char>& salt,
                                                const std::uint32_t iterations,
                                                const std::size_t derivedKeyLength)
    {
        std::vector<unsigned char> derivedKey;
        if (iterations == 0 || derivedKeyLength == 0)
            return derivedKey;
        derivedKey.reserve(derivedKeyLength);

        for (std::uint32_t block {1}; derivedKey.size() < derivedKeyLength; ++block) {
            std::vector<unsigned char> message;
            message.reserve(salt.size() + 4);
            message.insert(message.end(), salt.begin(), salt.end());
            message.push_back(static_cast<unsigned char>(block >> 24));
            message.push_back(static_cast<unsigned char>(block >> 16));
            message.push_back(static_cast<unsigned char>(block >> 8));
            message.push_back(static_cast<unsigned char>(block));

            std::array<unsigned char, 32> current {
                hmacSha256(passcode, message.data(), message.size())};
            std::array<unsigned char, 32> accumulator {current};
            for (std::uint32_t round {1}; round < iterations; ++round) {
                current = hmacSha256(passcode, current.data(), current.size());
                for (std::size_t index {0}; index < accumulator.size(); ++index)
                    accumulator[index] ^= current[index];
            }

            const std::size_t take {std::min(accumulator.size(),
                                             derivedKeyLength - derivedKey.size())};
            derivedKey.insert(derivedKey.end(), accumulator.begin(), accumulator.begin() + take);
        }
        return derivedKey;
    }

    bool isValidPasscode(const std::string& passcode)
    {
        if (passcode.size() < sMinDigits || passcode.size() > sMaxDigits)
            return false;
        for (const char character : passcode) {
            if (character < '0' || character > '9')
                return false;
        }
        return true;
    }

    std::string formatStored(const std::vector<unsigned char>& salt,
                             const std::vector<unsigned char>& derivedKey)
    {
        return std::string {sAlgorithm} + "$" + std::to_string(sIterations) + "$" +
               encodeBase64(salt) + "$" + encodeBase64(derivedKey);
    }

    bool parseStored(const std::string& stored,
                     std::vector<unsigned char>& salt,
                     std::vector<unsigned char>& derivedKey,
                     std::string& error)
    {
        salt.clear();
        derivedKey.clear();
        error.clear();

        std::vector<std::string> parts;
        std::size_t start {0};
        while (true) {
            const std::size_t separator {stored.find('$', start)};
            if (separator == std::string::npos) {
                parts.push_back(stored.substr(start));
                break;
            }
            parts.push_back(stored.substr(start, separator - start));
            start = separator + 1;
        }
        if (parts.size() != 4) {
            error = "passcode hash must have four $-separated fields";
            return false;
        }
        if (parts[0] != sAlgorithm) {
            error = "unsupported passcode algorithm";
            return false;
        }
        std::uint64_t iterations {0};
        for (const char character : parts[1]) {
            if (character < '0' || character > '9') {
                error = "passcode iteration count is not a number";
                return false;
            }
            iterations = iterations * 10 + static_cast<std::uint64_t>(character - '0');
            if (iterations > 0xFFFFFFFFULL) {
                error = "passcode iteration count is not a number";
                return false;
            }
        }
        if (parts[1].empty()) {
            error = "passcode iteration count is not a number";
            return false;
        }
        if (iterations != sIterations) {
            error = "unsupported passcode iteration count " + std::to_string(iterations) +
                    "; expected " + std::to_string(sIterations);
            return false;
        }

        std::vector<unsigned char> decodedSalt;
        std::string decodeError;
        if (!decodeBase64(parts[2], decodedSalt, decodeError)) {
            error = "passcode salt: " + decodeError;
            return false;
        }
        if (decodedSalt.size() != sSaltLength) {
            error = "passcode salt must be " + std::to_string(sSaltLength) + " bytes, got " +
                    std::to_string(decodedSalt.size());
            return false;
        }
        std::vector<unsigned char> decodedKey;
        if (!decodeBase64(parts[3], decodedKey, decodeError)) {
            error = "passcode key: " + decodeError;
            return false;
        }
        if (decodedKey.size() != sDerivedKeyLength) {
            error = "passcode key must be " + std::to_string(sDerivedKeyLength) + " bytes, got " +
                    std::to_string(decodedKey.size());
            return false;
        }

        salt = std::move(decodedSalt);
        derivedKey = std::move(decodedKey);
        return true;
    }

    bool constantTimeEqual(const std::vector<unsigned char>& left,
                           const std::vector<unsigned char>& right)
    {
        if (left.size() != right.size())
            return false;
        unsigned char difference {0};
        for (std::size_t index {0}; index < left.size(); ++index)
            difference |= static_cast<unsigned char>(left[index] ^ right[index]);
        // Keep the compiler from turning the loop into an early-exit comparison.
        volatile unsigned char observed {difference};
        return observed == 0;
    }

    bool randomSalt(std::vector<unsigned char>& salt, std::string& error)
    {
        error.clear();
        std::random_device source;
        salt.resize(sSaltLength);
        for (std::size_t index {0}; index < sSaltLength; ++index)
            salt[index] = static_cast<unsigned char>(source() & 0xFF);
        return true;
    }

    bool hashWithSalt(const std::string& passcode,
                      const std::vector<unsigned char>& salt,
                      std::string& stored,
                      std::string& error)
    {
        stored.clear();
        error.clear();
        if (!isValidPasscode(passcode)) {
            error = "passcode must be " + std::to_string(sMinDigits) + "..=" +
                    std::to_string(sMaxDigits) + " ASCII digits";
            return false;
        }
        if (salt.size() != sSaltLength) {
            error = "passcode salt must be " + std::to_string(sSaltLength) + " bytes";
            return false;
        }
        const auto derivedKey {pbkdf2HmacSha256(passcode, salt, sIterations, sDerivedKeyLength)};
        stored = formatStored(salt, derivedKey);
        return true;
    }

    bool hash(const std::string& passcode, std::string& stored, std::string& error)
    {
        stored.clear();
        error.clear();
        std::vector<unsigned char> salt;
        if (!randomSalt(salt, error))
            return false;
        return hashWithSalt(passcode, salt, stored, error);
    }

    bool verify(const std::string& stored, const std::string& passcode)
    {
        if (!isValidPasscode(passcode))
            return false;
        std::vector<unsigned char> salt;
        std::vector<unsigned char> expected;
        std::string error;
        if (!parseStored(stored, salt, expected, error))
            return false;
        const auto candidate {pbkdf2HmacSha256(passcode, salt, sIterations, expected.size())};
        return constantTimeEqual(candidate, expected);
    }
} // namespace PasscodeHash
