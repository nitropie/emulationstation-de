//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  WifiSecretBuffer.cpp
//

#include "wifi/WifiSecretBuffer.h"

#include <atomic>
#include <utility>

namespace WifiSecret
{
    void wipe(void* bytes, const std::size_t size)
    {
        volatile unsigned char* cursor {static_cast<volatile unsigned char*>(bytes)};
        for (std::size_t index {0}; index < size; ++index)
            cursor[index] = 0;
        std::atomic_signal_fence(std::memory_order_seq_cst);
    }

    namespace
    {
        void wipeStorage(std::string& bytes)
        {
            // Wipe the complete allocation, including the inline buffer of a small string and the
            // unused tail of a heap buffer, so no earlier value survives a move or clear.
            if (bytes.capacity() > 0)
                wipe(bytes.data(), bytes.capacity());
            bytes.clear();
        }
    } // namespace

    Buffer::Buffer(const std::string& bytes)
        : mBytes {bytes}
    {
    }

    Buffer::~Buffer()
    {
        wipeSelf();
    }

    Buffer::Buffer(Buffer&& other) noexcept
        : mBytes {std::move(other.mBytes)}
    {
        other.wipeSelf();
    }

    Buffer& Buffer::operator=(Buffer&& other) noexcept
    {
        if (this != &other) {
            wipeSelf();
            mBytes = std::move(other.mBytes);
            other.wipeSelf();
        }
        return *this;
    }

    void Buffer::clear()
    {
        wipeSelf();
    }

    void Buffer::wipeSelf()
    {
        wipeStorage(mBytes);
    }
} // namespace WifiSecret
