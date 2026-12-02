//  SPDX-License-Identifier: MIT
//
//  Bounded, indexed GIF decoding via libnsgif.
//

#include "GifDecoder.h"

extern "C" {
#include <nsgif.h>
}

#include <cstring>
#include <new>

namespace
{
    constexpr size_t MAX_BYTES {16U * 1024U * 1024U};
    constexpr size_t MAX_SIDE {4096};
    constexpr size_t MAX_PIXELS {4194304};
    constexpr size_t MAX_FRAMES {4096};
    constexpr uint64_t MAX_FRAME_PIXELS {256ULL * 1024ULL * 1024ULL};

    struct Bitmap {
        std::vector<uint32_t> pixels;
    };

    nsgif_bitmap_t* createBitmap(int width, int height)
    {
        if (width <= 0 || height <= 0 || static_cast<size_t>(width) > MAX_SIDE ||
            static_cast<size_t>(height) > MAX_SIDE ||
            static_cast<size_t>(width) * static_cast<size_t>(height) > MAX_PIXELS)
            return nullptr;
        try {
            auto bitmap = std::unique_ptr<Bitmap>(new Bitmap);
            bitmap->pixels.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
            return bitmap.release();
        }
        catch (const std::bad_alloc&) {
            return nullptr;
        }
    }

    void destroyBitmap(nsgif_bitmap_t* bitmap) { delete static_cast<Bitmap*>(bitmap); }
    uint8_t* bitmapBuffer(nsgif_bitmap_t* bitmap)
    {
        return reinterpret_cast<uint8_t*>(static_cast<Bitmap*>(bitmap)->pixels.data());
    }

    const nsgif_bitmap_cb_vt bitmapCallbacks {createBitmap, destroyBitmap, bitmapBuffer, nullptr,
                                              nullptr,      nullptr,       nullptr};

    unsigned int le16(const unsigned char* p) { return p[0] | (p[1] << 8); }

    // Validate descriptor counts and geometry before libnsgif allocates its frame table.
    bool validate(const unsigned char* data, size_t size, std::string& error)
    {
        if (!data || size < 13 ||
            (std::memcmp(data, "GIF87a", 6) && std::memcmp(data, "GIF89a", 6))) {
            error = "Invalid or truncated GIF header";
            return false;
        }
        if (size > MAX_BYTES) {
            error = "GIF encoded byte limit exceeded";
            return false;
        }
        size_t width {le16(data + 6)}, height {le16(data + 8)};
        auto validCanvas = [](size_t w, size_t h) {
            return w && h && w <= MAX_SIDE && h <= MAX_SIDE && w * h <= MAX_PIXELS;
        };
        if (!width || !height || width > MAX_SIDE || height > MAX_SIDE) {
            error = "GIF canvas dimension limit exceeded or zero dimension";
            return false;
        }
        if (width * height > MAX_PIXELS) {
            error = "GIF canvas pixel limit exceeded";
            return false;
        }
        size_t pos {13};
        auto skip = [&](size_t n) {
            if (n > size - pos)
                return false;
            pos += n;
            return true;
        };
        auto blocks = [&]() {
            while (pos < size) {
                size_t n {data[pos++]};
                if (!n)
                    return true;
                if (!skip(n))
                    return false;
            }
            return false;
        };
        if ((data[10] & 0x80) && !skip(3U << ((data[10] & 7) + 1))) {
            error = "Truncated GIF global palette";
            return false;
        }
        size_t count {0};
        uint64_t framePixels {0};
        while (pos < size) {
            const unsigned char marker {data[pos++]};
            if (marker == 0x3b)
                return count != 0 || (error = "GIF has no frames", false);
            if (marker == 0x21) {
                if (!skip(1) || !blocks())
                    break;
                continue;
            }
            if (marker != 0x2c || size - pos < 9)
                break;
            const size_t x {le16(data + pos)}, y {le16(data + pos + 2)};
            const size_t w {le16(data + pos + 4)}, h {le16(data + pos + 6)};
            const unsigned char packed {data[pos + 8]};
            pos += 9;
            if (!w || !h ||
                !validCanvas(x + w > width ? x + w : width, y + h > height ? y + h : height)) {
                error = "GIF frame canvas dimension or pixel limit exceeded";
                return false;
            }
            width = x + w > width ? x + w : width;
            height = y + h > height ? y + h : height;
            framePixels += static_cast<uint64_t>(w) * h;
            if (++count > MAX_FRAMES) {
                error = "GIF frame count limit exceeded";
                return false;
            }
            if (framePixels > MAX_FRAME_PIXELS) {
                error = "GIF frame pixel limit exceeded";
                return false;
            }
            if ((packed & 0x80) && !skip(3U << ((packed & 7) + 1)))
                break;
            if (!skip(1) || !blocks())
                break;
        }
        error = "Invalid or truncated GIF data";
        return false;
    }
} // namespace

struct GifDecoder::Impl {
    nsgif_t* gif {nullptr};
    std::vector<unsigned char> data;
    ~Impl()
    {
        if (gif)
            nsgif_destroy(gif);
    }
};

GifDecoder::GifDecoder()
    : mImpl(new (std::nothrow) Impl)
{
}
GifDecoder::~GifDecoder() = default;

bool GifDecoder::open(const unsigned char* data, size_t size, std::string& error)
{
    error.clear();
    mImpl.reset(new (std::nothrow) Impl);
    if (!mImpl) {
        error = "Cannot allocate GIF decoder state";
        return false;
    }
    if (!validate(data, size, error))
        return false;
    try {
        mImpl->data.assign(data, data + size);
    }
    catch (const std::bad_alloc&) {
        error = "Cannot allocate GIF input buffer";
        return false;
    }
    nsgif_error result {nsgif_create(&bitmapCallbacks, NSGIF_BITMAP_FMT_B8G8R8A8, &mImpl->gif)};
    if (result == NSGIF_OK)
        result = nsgif_data_scan(mImpl->gif, size, mImpl->data.data());
    if (result != NSGIF_OK) {
        error = std::string("Cannot scan GIF: ") + nsgif_strerror(result);
        mImpl.reset();
        return false;
    }
    nsgif_data_complete(mImpl->gif);
    return true;
}

bool GifDecoder::frame(size_t index, std::vector<unsigned char>& pixels, std::string& error)
{
    pixels.clear();
    error.clear();
    if (!mImpl || !mImpl->gif || index >= frameCount()) {
        error = "GIF frame index out of range";
        return false;
    }
    nsgif_bitmap_t* bitmap {nullptr};
    const nsgif_error result {
        nsgif_frame_decode(mImpl->gif, static_cast<uint32_t>(index), &bitmap)};
    if (result != NSGIF_OK || !bitmap) {
        error = std::string("Cannot decode GIF frame: ") + nsgif_strerror(result);
        return false;
    }
    const uint8_t* first {bitmapBuffer(bitmap)};
    try {
        pixels.assign(first, first + width() * height() * 4);
    }
    catch (const std::bad_alloc&) {
        error = "Cannot allocate GIF frame";
        return false;
    }
    return true;
}

size_t GifDecoder::width() const
{
    return mImpl && mImpl->gif ? nsgif_get_info(mImpl->gif)->width : 0;
}
size_t GifDecoder::height() const
{
    return mImpl && mImpl->gif ? nsgif_get_info(mImpl->gif)->height : 0;
}
size_t GifDecoder::frameCount() const
{
    return mImpl && mImpl->gif ? nsgif_get_info(mImpl->gif)->frame_count : 0;
}
uint32_t GifDecoder::delayCentiseconds(size_t index) const
{
    if (!mImpl || !mImpl->gif || index >= frameCount())
        return 0;
    const auto* info {nsgif_get_frame_info(mImpl->gif, static_cast<uint32_t>(index))};
    return info ? info->delay : 0;
}
