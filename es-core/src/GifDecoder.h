//  SPDX-License-Identifier: MIT
//
//  Bounded, indexed GIF decoding. Pixel buffers are top-down straight BGRA.
//

#ifndef ES_CORE_GIF_DECODER_H
#define ES_CORE_GIF_DECODER_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class GifDecoder
{
public:
    GifDecoder();
    ~GifDecoder();
    GifDecoder(const GifDecoder&) = delete;
    GifDecoder& operator=(const GifDecoder&) = delete;

    bool open(const unsigned char* data, size_t size, std::string& error);
    bool openFile(const std::string& path, std::string& error);
    bool frame(size_t index, std::vector<unsigned char>& pixels, std::string& error,
               bool reverse = false);
    size_t cachedFrames() const;
    size_t cachedBytes() const;
    bool lastFrameWasCacheHit() const;
    size_t width() const;
    size_t height() const;
    size_t frameCount() const;
    uint32_t delayCentiseconds(size_t index) const;

private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
    bool decodeFrame(size_t index, std::vector<unsigned char>& pixels, std::string& error);
};

#endif
