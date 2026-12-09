//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  WifiSecretBuffer.h
//
//  Storage for a Wi-Fi passphrase on its way to the session daemon. Every copy is wiped through a
//  volatile store, so a compiler cannot drop the overwrite, and a compiler fence keeps later
//  copies from being reordered before it.
//

#ifndef ES_CORE_WIFI_SECRET_BUFFER_H
#define ES_CORE_WIFI_SECRET_BUFFER_H

#include <cstddef>
#include <string>

namespace WifiSecret
{
    // Overwrites size bytes at bytes with zeroes.
    void wipe(void* bytes, std::size_t size);

    // Owns one passphrase copy. The buffer is wiped explicitly with clear(), and again when it is
    // destroyed or overwritten by a move.
    class Buffer
    {
    public:
        Buffer() = default;
        explicit Buffer(const std::string& bytes);
        ~Buffer();

        Buffer(const Buffer&) = delete;
        Buffer& operator=(const Buffer&) = delete;
        Buffer(Buffer&& other) noexcept;
        Buffer& operator=(Buffer&& other) noexcept;

        bool empty() const { return mBytes.empty(); }
        const std::string& bytes() const { return mBytes; }

        // Wipes the storage now and leaves the buffer empty.
        void clear();

    private:
        void wipeSelf();

        std::string mBytes;
    };
} // namespace WifiSecret

#endif // ES_CORE_WIFI_SECRET_BUFFER_H
