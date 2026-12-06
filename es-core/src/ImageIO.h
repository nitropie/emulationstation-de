//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ImageIO.h
//
//  Image I/O functions.
//

#ifndef ES_CORE_IMAGE_IO
#define ES_CORE_IMAGE_IO

#include <stdlib.h>
#include <string>
#include <vector>

enum class ImageFormat {
    Unknown,
    PNG,
    JPEG,
    WebP,
    GIF
};

// Tightly packed, top-down, straight-alpha BGRA pixels.
struct ImageBuffer {
    std::vector<unsigned char> pixels;
    size_t width {0};
    size_t height {0};
    ImageFormat format {ImageFormat::Unknown};
    bool animated {false};
};

// Opaque PNG drops alpha while retaining the straight RGB values.
enum class PngAlpha { Preserve, Opaque };

class ImageIO
{
public:
    static bool validDimensions(size_t width, size_t height);
    static ImageFormat detectFormat(const unsigned char* data, size_t size);
    static bool loadFromMemory(const unsigned char* data,
                               size_t size,
                               ImageBuffer& image,
                               std::string& error);
    static bool loadFromFile(const std::string& path,
                             ImageBuffer& image,
                             std::string& error,
                             ImageFormat* detectedFormat = nullptr);
    static bool saveToFile(const std::string& path,
                           const ImageBuffer& image,
                           ImageFormat format,
                           int quality,
                           std::string& error,
                           PngAlpha pngAlpha = PngAlpha::Preserve);
    static bool rescale(const ImageBuffer& image,
                        size_t width,
                        size_t height,
                        ImageBuffer& output,
                        std::string& error);

    // Convert top-down straight BGRA to the renderer's bottom-up premultiplied BGRA.
    static std::vector<unsigned char> toTexturePixels(const ImageBuffer& image);

    // Compatibility with TextureData: bottom-up, premultiplied BGRA.
    static std::vector<unsigned char> loadFromMemoryRGBA32(const unsigned char* data,
                                                           const size_t size,
                                                           size_t& width,
                                                           size_t& height);
    static void flipPixelsVert(unsigned char* imagePx, const size_t& width, const size_t& height);
};

#endif // ES_CORE_IMAGE_IO
