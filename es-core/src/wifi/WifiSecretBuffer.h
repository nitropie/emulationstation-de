//  SPDX-License-Identifier: MIT

#ifndef ES_CORE_WIFI_SECRET_BUFFER_H
#define ES_CORE_WIFI_SECRET_BUFFER_H

#include <cstddef>
#include <string>

namespace WifiSecret
{
    void wipe(void* bytes, std::size_t size);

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

        void clear();

    private:
        void wipeSelf();

        std::string mBytes;
    };
} // namespace WifiSecret

#endif // ES_CORE_WIFI_SECRET_BUFFER_H
