//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ImageIO.cpp
//
//  Image I/O functions.
//

#include "ImageIO.h"

#include "GifDecoder.h"
#include "Log.h"

#include <cstdio>
#include <jpeglib.h>
#include <limits>
#include <memory>
#include <new>
#include <png.h>
#include <setjmp.h>
#include <string.h>
#include <utility>
#include <webp/demux.h>
#include <webp/encode.h>
#if defined(_WIN64)
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
extern "C" {
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace
{
    constexpr size_t MAX_ENCODED_BYTES {32U * 1024U * 1024U};
    constexpr size_t MAX_DIMENSION {8192};
    constexpr size_t MAX_PIXELS {16777216};

#if defined(_WIN64)
    bool utf8Path(const std::string& path, std::wstring& result)
    {
        if (path.empty() || path.size() > static_cast<size_t>((std::numeric_limits<int>::max)()))
            return false;
        const int length {MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(),
                                              static_cast<int>(path.size()), nullptr, 0)};
        if (length <= 0)
            return false;
        try {
            result.resize(static_cast<size_t>(length));
        }
        catch (const std::bad_alloc&) {
            return false;
        }
        return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(),
                                   static_cast<int>(path.size()), &result[0], length) == length;
    }
#endif

    bool validDimensions(size_t width, size_t height)
    {
        return width && height && width <= MAX_DIMENSION && height <= MAX_DIMENSION &&
               width <= MAX_PIXELS / height;
    }

    bool encodeJpeg(const ImageBuffer& image,
                    int quality,
                    std::vector<unsigned char>& output,
                    std::string& error);

    struct PngInput {
        const unsigned char* data;
        size_t size;
        size_t pos;
    };

    void pngError(png_structp png, png_const_charp message)
    {
        auto* text {static_cast<char*>(png_get_error_ptr(png))};
        if (text)
            snprintf(text, 160, "%s", message);
        longjmp(png_jmpbuf(png), 1);
    }

    struct JpegError {
        jpeg_error_mgr base;
        jmp_buf jump;
        bool warned;
        char warning[JMSG_LENGTH_MAX];
    };

    void jpegErrorExit(j_common_ptr common)
    {
        auto* error {reinterpret_cast<JpegError*>(common->err)};
        longjmp(error->jump, 1);
    }

    void jpegDecodeMessage(j_common_ptr common, int level)
    {
        auto* error {reinterpret_cast<JpegError*>(common->err)};
        if (level < 0 && !error->warned) {
            error->warned = true;
            (*common->err->format_message)(common, error->warning);
        }
    }

    bool encodeJpeg(const ImageBuffer& image,
                    int quality,
                    std::vector<unsigned char>& output,
                    std::string& error)
    {
        struct State {
            jpeg_compress_struct jpeg;
            JpegError error;
            unsigned char* data;
            unsigned long size;
            bool created;
        };
        auto* state {static_cast<State*>(calloc(1, sizeof(State)))};
        if (!state) {
            error = "Cannot allocate JPEG encoder state";
            return false;
        }
        state->jpeg.err = jpeg_std_error(&state->error.base);
        state->error.base.error_exit = jpegErrorExit;
        if (setjmp(state->error.jump)) {
            if (state->created)
                jpeg_destroy_compress(&state->jpeg);
            free(state->data);
            free(state);
            error = "Cannot encode JPEG";
            return false;
        }
        state->created = true;
        jpeg_create_compress(&state->jpeg);
        jpeg_mem_dest(&state->jpeg, &state->data, &state->size);
        state->jpeg.image_width = static_cast<JDIMENSION>(image.width);
        state->jpeg.image_height = static_cast<JDIMENSION>(image.height);
        state->jpeg.input_components = 4;
        state->jpeg.in_color_space = JCS_EXT_BGRA;
        jpeg_set_defaults(&state->jpeg);
        jpeg_set_quality(&state->jpeg, quality, TRUE);
        state->jpeg.comp_info[0].h_samp_factor = 2;
        state->jpeg.comp_info[0].v_samp_factor = 2;
        state->jpeg.comp_info[1].h_samp_factor = state->jpeg.comp_info[1].v_samp_factor = 1;
        state->jpeg.comp_info[2].h_samp_factor = state->jpeg.comp_info[2].v_samp_factor = 1;
        jpeg_start_compress(&state->jpeg, TRUE);
        while (state->jpeg.next_scanline < image.height) {
            JSAMPROW row {const_cast<JSAMPROW>(image.pixels.data() +
                                               state->jpeg.next_scanline * image.width * 4)};
            jpeg_write_scanlines(&state->jpeg, &row, 1);
        }
        jpeg_finish_compress(&state->jpeg);
        jpeg_destroy_compress(&state->jpeg);
        try {
            output.assign(state->data, state->data + state->size);
        }
        catch (const std::bad_alloc&) {
            free(state->data);
            free(state);
            error = "Cannot allocate JPEG encoded buffer";
            return false;
        }
        free(state->data);
        free(state);
        return true;
    }

    bool decodeJpeg(const unsigned char* data,
                    size_t size,
                    ImageBuffer& image,
                    std::string& error,
                    const std::string& context)
    {
        struct State {
            jpeg_decompress_struct jpeg;
            JpegError error;
            unsigned char* pixels;
            unsigned char* row;
            bool created;
        };
        auto* state {static_cast<State*>(calloc(1, sizeof(State)))};
        if (!state) {
            error = "Cannot allocate JPEG state";
            return false;
        }
        state->jpeg.err = jpeg_std_error(&state->error.base);
        state->error.base.error_exit = jpegErrorExit;
        state->error.base.emit_message = jpegDecodeMessage;
        if (setjmp(state->error.jump)) {
            if (state->created)
                jpeg_destroy_decompress(&state->jpeg);
            free(state->pixels);
            free(state->row);
            free(state);
            error = "Invalid, truncated, or oversized JPEG";
            return false;
        }
        state->created = true;
        jpeg_create_decompress(&state->jpeg);
        state->jpeg.mem->max_memory_to_use = 64L * 1024L * 1024L;
        jpeg_mem_src(&state->jpeg, data, static_cast<unsigned long>(size));
        if (jpeg_read_header(&state->jpeg, TRUE) != JPEG_HEADER_OK)
            longjmp(state->error.jump, 1);
        if (!validDimensions(state->jpeg.image_width, state->jpeg.image_height)) {
            jpeg_destroy_decompress(&state->jpeg);
            free(state);
            error = "JPEG dimension or pixel limit exceeded";
            return false;
        }
        const bool cmyk {state->jpeg.jpeg_color_space == JCS_CMYK ||
                         state->jpeg.jpeg_color_space == JCS_YCCK};
        state->jpeg.out_color_space = cmyk ? JCS_CMYK : JCS_EXT_BGRA;
        if (!jpeg_start_decompress(&state->jpeg) ||
            state->jpeg.output_width != state->jpeg.image_width ||
            state->jpeg.output_height != state->jpeg.image_height ||
            state->jpeg.output_components != 4 ||
            !validDimensions(state->jpeg.output_width, state->jpeg.output_height))
            longjmp(state->error.jump, 1);
        const size_t width {state->jpeg.output_width}, height {state->jpeg.output_height};
        state->pixels = static_cast<unsigned char*>(malloc(width * height * 4));
        state->row = cmyk ? static_cast<unsigned char*>(malloc(width * 4)) : nullptr;
        if (!state->pixels || (cmyk && !state->row))
            longjmp(state->error.jump, 1);
        while (state->jpeg.output_scanline < height) {
            const size_t y {state->jpeg.output_scanline};
            JSAMPROW row {cmyk ? state->row : state->pixels + y * width * 4};
            if (jpeg_read_scanlines(&state->jpeg, &row, 1) != 1)
                longjmp(state->error.jump, 1);
            if (cmyk) {
                for (size_t x {0}; x < width; ++x) {
                    const unsigned char* c {state->row + x * 4};
                    unsigned char* out {state->pixels + (y * width + x) * 4};
                    for (size_t k {0}; k < 3; ++k) {
                        const unsigned int a {state->jpeg.saw_Adobe_marker ? c[k] : 255U - c[k]};
                        const unsigned int b {state->jpeg.saw_Adobe_marker ? c[3] : 255U - c[3]};
                        out[2 - k] = static_cast<unsigned char>((a * b + 127) / 255);
                    }
                    out[3] = 255;
                }
            }
        }
        if (!jpeg_finish_decompress(&state->jpeg))
            longjmp(state->error.jump, 1);
        jpeg_destroy_decompress(&state->jpeg);
        try {
            image.pixels.assign(state->pixels, state->pixels + width * height * 4);
        }
        catch (const std::bad_alloc&) {
            free(state->pixels);
            free(state->row);
            free(state);
            error = "Cannot allocate JPEG output buffer";
            return false;
        }
        if (state->error.warned) {
            LOG(LogWarning) << "JPEG decode warning"
                            << (context.empty() ? "" : " for \"" + context + "\"") << ": "
                            << state->error.warning;
        }
        free(state->pixels);
        free(state->row);
        free(state);
        image.width = width;
        image.height = height;
        image.format = ImageFormat::JPEG;
        return true;
    }

    void readPng(png_structp png, png_bytep output, png_size_t bytes)
    {
        auto* input {static_cast<PngInput*>(png_get_io_ptr(png))};
        if (bytes > input->size - input->pos)
            png_error(png, "Truncated PNG data");
        memcpy(output, input->data + input->pos, bytes);
        input->pos += bytes;
    }

    bool decodePng(const unsigned char* data, size_t size, ImageBuffer& image, std::string& error)
    {
        if (size >= 24 && !memcmp(data + 12, "IHDR", 4)) {
            auto be32 = [](const unsigned char* p) {
                return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
                       (static_cast<uint32_t>(p[2]) << 8) | p[3];
            };
            const size_t width {be32(data + 16)}, height {be32(data + 20)};
            if (!width || !height || width > MAX_DIMENSION || height > MAX_DIMENSION) {
                error = "PNG dimension limit exceeded or zero dimension";
                return false;
            }
            if (width > MAX_PIXELS / height) {
                error = "PNG pixel limit exceeded";
                return false;
            }
        }
        auto* message {static_cast<char*>(calloc(160, 1))};
        if (!message) {
            error = "Cannot allocate PNG error state";
            return false;
        }
        png_structp png {png_create_read_struct(PNG_LIBPNG_VER_STRING, message, pngError, nullptr)};
        if (!png) {
            free(message);
            error = "Cannot allocate PNG decoder";
            return false;
        }
        png_infop info {png_create_info_struct(png)};
        if (!info) {
            png_destroy_read_struct(&png, nullptr, nullptr);
            free(message);
            error = "Cannot allocate PNG metadata";
            return false;
        }
        // Heap state survives libpng's longjmp without crossing C++ object lifetimes.
        struct State {
            PngInput input;
            unsigned char* pixels;
            png_bytep* rows;
        };
        auto* state {static_cast<State*>(calloc(1, sizeof(State)))};
        if (!state) {
            png_destroy_read_struct(&png, &info, nullptr);
            free(message);
            error = "Cannot allocate PNG state";
            return false;
        }
        state->input = {data, size, 0};
        if (setjmp(png_jmpbuf(png))) {
            free(state->rows);
            free(state->pixels);
            free(state);
            png_destroy_read_struct(&png, &info, nullptr);
            error = std::string("PNG decode failed: ") + message;
            free(message);
            return false;
        }
        png_set_read_fn(png, &state->input, readPng);
        png_set_user_limits(png, MAX_DIMENSION, MAX_DIMENSION);
        png_set_chunk_malloc_max(png, 8U * 1024U * 1024U);
        png_set_chunk_cache_max(png, 128);
        png_read_info(png, info);
        const png_uint_32 width {png_get_image_width(png, info)};
        const png_uint_32 height {png_get_image_height(png, info)};
        if (!validDimensions(width, height))
            png_error(png, "PNG dimension or pixel limit exceeded");
        const int color {png_get_color_type(png, info)};
        const int depth {png_get_bit_depth(png, info)};
        if (depth == 16)
            png_set_strip_16(png);
        if (color == PNG_COLOR_TYPE_PALETTE)
            png_set_palette_to_rgb(png);
        if (color == PNG_COLOR_TYPE_GRAY && depth < 8)
            png_set_expand_gray_1_2_4_to_8(png);
        const bool transparency {png_get_valid(png, info, PNG_INFO_tRNS) != 0};
        if (transparency)
            png_set_tRNS_to_alpha(png);
        if (color == PNG_COLOR_TYPE_GRAY || color == PNG_COLOR_TYPE_GRAY_ALPHA)
            png_set_gray_to_rgb(png);
        if (!(color & PNG_COLOR_MASK_ALPHA) && !transparency)
            png_set_add_alpha(png, 0xff, PNG_FILLER_AFTER);
        png_set_bgr(png);
        png_set_interlace_handling(png);
        png_read_update_info(png, info);
        if (png_get_rowbytes(png, info) != static_cast<size_t>(width) * 4)
            png_error(png, "Unexpected PNG row size");
        state->pixels =
            static_cast<unsigned char*>(malloc(static_cast<size_t>(width) * height * 4));
        state->rows =
            static_cast<png_bytep*>(malloc(static_cast<size_t>(height) * sizeof(png_bytep)));
        if (!state->pixels || !state->rows)
            png_error(png, "Cannot allocate PNG output");
        for (size_t y {0}; y < height; ++y)
            state->rows[y] = state->pixels + y * width * 4;
        png_read_image(png, state->rows);
        png_read_end(png, info);
        try {
            image.pixels.assign(state->pixels,
                                state->pixels + static_cast<size_t>(width) * height * 4);
        }
        catch (const std::bad_alloc&) {
            free(state->rows);
            free(state->pixels);
            free(state);
            png_destroy_read_struct(&png, &info, nullptr);
            free(message);
            error = "Cannot allocate PNG output buffer";
            return false;
        }
        free(state->rows);
        free(state->pixels);
        free(state);
        png_destroy_read_struct(&png, &info, nullptr);
        free(message);
        image.width = width;
        image.height = height;
        image.format = ImageFormat::PNG;
        return true;
    }
} // namespace

ImageFormat ImageIO::detectFormat(const unsigned char* data, size_t size)
{
    if (!data)
        return ImageFormat::Unknown;
    static const unsigned char pngSignature[] {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (size >= sizeof(pngSignature) && !memcmp(data, pngSignature, sizeof(pngSignature)))
        return ImageFormat::PNG;
    if (size >= 3 && data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff)
        return ImageFormat::JPEG;
    if (size >= 12 && !memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WEBP", 4))
        return ImageFormat::WebP;
    if (size >= 6 && (!memcmp(data, "GIF87a", 6) || !memcmp(data, "GIF89a", 6)))
        return ImageFormat::GIF;
    return ImageFormat::Unknown;
}

bool ImageIO::loadFromMemory(const unsigned char* data,
                             size_t size,
                             ImageBuffer& image,
                             std::string& error)
{
    image = {};
    error.clear();
    if (!data || size > MAX_ENCODED_BYTES) {
        error = "Invalid image input or encoded byte limit exceeded";
        return false;
    }
    const ImageFormat format {detectFormat(data, size)};
    if (format == ImageFormat::PNG)
        return decodePng(data, size, image, error);
    if (format == ImageFormat::JPEG)
        return decodeJpeg(data, size, image, error, "");
    if (format == ImageFormat::GIF) {
        GifDecoder decoder;
        if (!decoder.open(data, size, error) || !decoder.frame(0, image.pixels, error))
            return false;
        image.width = decoder.width();
        image.height = decoder.height();
        image.format = format;
        return true;
    }
    if (format == ImageFormat::WebP) {
        const WebPData input {data, size};
        std::unique_ptr<WebPDemuxer, decltype(&WebPDemuxDelete)> demux {WebPDemux(&input),
                                                                        WebPDemuxDelete};
        if (!demux) {
            error = "Invalid or truncated WebP data";
            return false;
        }
        const size_t width {WebPDemuxGetI(demux.get(), WEBP_FF_CANVAS_WIDTH)};
        const size_t height {WebPDemuxGetI(demux.get(), WEBP_FF_CANVAS_HEIGHT)};
        if (!validDimensions(width, height)) {
            error = "WebP canvas dimension or pixel limit exceeded";
            return false;
        }
        WebPIterator frame {};
        if (!WebPDemuxGetFrame(demux.get(), 1, &frame)) {
            error = "WebP has no first frame";
            return false;
        }
        const bool validFrame {
            frame.width > 0 && frame.height > 0 && frame.x_offset >= 0 && frame.y_offset >= 0 &&
            validDimensions(static_cast<size_t>(frame.width), static_cast<size_t>(frame.height)) &&
            static_cast<size_t>(frame.x_offset) + frame.width <= width &&
            static_cast<size_t>(frame.y_offset) + frame.height <= height};
        WebPDemuxReleaseIterator(&frame);
        if (!validFrame) {
            error = "WebP first frame dimensions exceed canvas or pixel limit";
            return false;
        }
        WebPAnimDecoderOptions options {};
        if (!WebPAnimDecoderOptionsInit(&options)) {
            error = "Cannot initialize WebP decoder";
            return false;
        }
        options.color_mode = MODE_BGRA;
        std::unique_ptr<WebPAnimDecoder, decltype(&WebPAnimDecoderDelete)> decoder {
            WebPAnimDecoderNew(&input, &options), WebPAnimDecoderDelete};
        uint8_t* pixels {nullptr};
        int timestamp {0};
        if (!decoder || !WebPAnimDecoderGetNext(decoder.get(), &pixels, &timestamp)) {
            error = "Cannot decode WebP first frame";
            return false;
        }
        try {
            image.pixels.assign(pixels, pixels + width * height * 4);
        }
        catch (const std::bad_alloc&) {
            error = "Cannot allocate WebP output buffer";
            return false;
        }
        image.width = width;
        image.height = height;
        image.format = format;
        image.animated = (WebPDemuxGetI(demux.get(), WEBP_FF_FORMAT_FLAGS) & ANIMATION_FLAG) != 0;
        return true;
    }
    error = "Unknown or unsupported image format";
    return false;
}

bool ImageIO::loadFromFile(const std::string& path,
                           ImageBuffer& image,
                           std::string& error,
                           ImageFormat* detectedFormat)
{
    image = {};
    if (detectedFormat)
        *detectedFormat = ImageFormat::Unknown;
    if (path.empty() || path.find('\0') != std::string::npos) {
        error = "Invalid image path";
        return false;
    }
#if defined(_WIN64)
    std::wstring widePath;
    if (!utf8Path(path, widePath)) {
        error = "Invalid UTF-8 image path";
        return false;
    }
    FILE* file {_wfopen(widePath.c_str(), L"rb")};
#else
    FILE* file {fopen(path.c_str(), "rb")};
#endif
    if (!file) {
        error = "Cannot open image file";
        return false;
    }
    std::vector<unsigned char> data;
    unsigned char chunk[16384];
    bool ok {true};
    try {
        for (;;) {
            const size_t count {fread(chunk, 1, sizeof(chunk), file)};
            if (detectedFormat && data.empty())
                *detectedFormat = detectFormat(chunk, count);
            if (count > MAX_ENCODED_BYTES - data.size()) {
                error = "Image encoded byte limit exceeded";
                ok = false;
                break;
            }
            data.insert(data.end(), chunk, chunk + count);
            if (count < sizeof(chunk)) {
                if (ferror(file)) {
                    error = "Cannot read image file";
                    ok = false;
                }
                break;
            }
        }
    }
    catch (const std::bad_alloc&) {
        error = "Cannot allocate image input buffer";
        ok = false;
    }
    if (fclose(file) != 0 && ok) {
        error = "Cannot close image file";
        ok = false;
    }
    if (!ok)
        return false;
    const ImageFormat format {detectFormat(data.data(), data.size())};
    if (detectedFormat)
        *detectedFormat = format;
    if (format == ImageFormat::JPEG) {
        error.clear();
        return decodeJpeg(data.data(), data.size(), image, error, path);
    }
    return loadFromMemory(data.data(), data.size(), image, error);
}

bool ImageIO::rescale(
    const ImageBuffer& image, size_t width, size_t height, ImageBuffer& output, std::string& error)
{
    if (&image == &output) {
        ImageBuffer scaled;
        if (!rescale(image, width, height, scaled, error))
            return false;
        output = std::move(scaled);
        return true;
    }
    output = {};
    if (!validDimensions(image.width, image.height) || !validDimensions(width, height) ||
        image.pixels.size() != image.width * image.height * 4) {
        error = "Invalid image dimensions or pixel buffer for rescaling";
        return false;
    }
    const size_t sourceStride {(image.width * 4 + 63) & ~size_t {63}};
    const size_t outputStride {(width * 4 + 63) & ~size_t {63}};
    try {
        // libswscale may read or write beyond the visible end of each row.
        std::vector<unsigned char> source(sourceStride * image.height + 64, 0);
        std::vector<unsigned char> destination(outputStride * height + 64, 0);
        for (size_t y {0}; y < image.height; ++y) {
            for (size_t x {0}; x < image.width; ++x) {
                const auto* in {image.pixels.data() + (y * image.width + x) * 4};
                auto* out {source.data() + y * sourceStride + x * 4};
                out[3] = in[3];
                for (size_t c {0}; c < 3; ++c)
                    out[c] = static_cast<unsigned char>((in[c] * in[3] + 127) / 255);
            }
        }
        const double parameters[2] {3.0, 0.0};
        SwsContext* context {
            sws_getContext(static_cast<int>(image.width), static_cast<int>(image.height),
                           AV_PIX_FMT_BGRA, static_cast<int>(width), static_cast<int>(height),
                           AV_PIX_FMT_BGRA, SWS_LANCZOS, nullptr, nullptr, parameters)};
        if (!context) {
            error = "Cannot initialize Lanczos image rescaler";
            return false;
        }
        const uint8_t* src[] {source.data()};
        const int srcStride[] {static_cast<int>(sourceStride)};
        uint8_t* dst[] {destination.data()};
        const int dstStride[] {static_cast<int>(outputStride)};
        const int rows {
            sws_scale(context, src, srcStride, 0, static_cast<int>(image.height), dst, dstStride)};
        sws_freeContext(context);
        if (rows != static_cast<int>(height)) {
            error = "Lanczos image rescaling failed";
            return false;
        }
        output.pixels.resize(width * height * 4);
        for (size_t y {0}; y < height; ++y) {
            for (size_t x {0}; x < width; ++x) {
                const auto* in {destination.data() + y * outputStride + x * 4};
                auto* out {output.pixels.data() + (y * width + x) * 4};
                out[3] = in[3];
                for (size_t c {0}; c < 3; ++c) {
                    const unsigned int value {in[3] ? (in[c] * 255U + in[3] / 2) / in[3] : 0U};
                    out[c] = static_cast<unsigned char>(value > 255 ? 255 : value);
                }
            }
        }
    }
    catch (const std::bad_alloc&) {
        output = {};
        error = "Cannot allocate rescaling buffers";
        return false;
    }
    output.width = width;
    output.height = height;
    output.format = image.format;
    error.clear();
    return true;
}

bool ImageIO::validDimensions(size_t width, size_t height)
{
    return ::validDimensions(width, height);
}

bool ImageIO::saveToFile(const std::string& path,
                         const ImageBuffer& image,
                         ImageFormat format,
                         int quality,
                         std::string& error,
                         PngAlpha pngAlpha)
{
    error.clear();
    if (path.empty() || path.find('\0') != std::string::npos) {
        error = "Invalid image path";
        return false;
    }
    if (!validDimensions(image.width, image.height) ||
        image.pixels.size() != image.width * image.height * 4 || quality < 0 || quality > 100) {
        error = "Invalid image buffer or encoding quality";
        return false;
    }
    std::vector<unsigned char> encoded;
    try {
        if (format == ImageFormat::PNG) {
            png_image png {};
            png.version = PNG_IMAGE_VERSION;
            png.width = static_cast<png_uint_32>(image.width);
            png.height = static_cast<png_uint_32>(image.height);
            std::vector<unsigned char> opaque;
            const unsigned char* pixels {image.pixels.data()};
            png.format = PNG_FORMAT_BGRA;
            if (pngAlpha == PngAlpha::Opaque) {
                opaque.resize(image.width * image.height * 3);
                for (size_t i {0}; i < image.width * image.height; ++i) {
                    opaque[i * 3] = image.pixels[i * 4];
                    opaque[i * 3 + 1] = image.pixels[i * 4 + 1];
                    opaque[i * 3 + 2] = image.pixels[i * 4 + 2];
                }
                png.format = PNG_FORMAT_BGR;
                pixels = opaque.data();
            }
            png_alloc_size_t size {0};
            if (!png_image_write_to_memory(&png, nullptr, &size, 0, pixels, 0,
                                           nullptr)) {
                error = "Cannot size PNG output";
                return false;
            }
            encoded.resize(size);
            if (!png_image_write_to_memory(&png, encoded.data(), &size, 0, pixels, 0,
                                           nullptr)) {
                error = "Cannot encode PNG";
                return false;
            }
            encoded.resize(size);
        }
        else if (format == ImageFormat::JPEG) {
            if (!encodeJpeg(image, quality, encoded, error))
                return false;
        }
        else if (format == ImageFormat::WebP) {
            uint8_t* result {nullptr};
            const size_t size {WebPEncodeBGRA(
                image.pixels.data(), static_cast<int>(image.width), static_cast<int>(image.height),
                static_cast<int>(image.width * 4), static_cast<float>(quality), &result)};
            if (!size || !result) {
                error = "Cannot encode WebP";
                return false;
            }
            try {
                encoded.assign(result, result + size);
            }
            catch (...) {
                WebPFree(result);
                throw;
            }
            WebPFree(result);
        }
        else {
            error = "Unsupported image output format";
            return false;
        }
    }
    catch (const std::bad_alloc&) {
        error = "Cannot allocate encoded image buffer";
        return false;
    }

#if defined(_WIN64)
    std::wstring target;
    if (!utf8Path(path, target)) {
        error = "Invalid UTF-8 image path";
        return false;
    }
    const size_t separator {target.find_last_of(L"/\\")};
    const std::wstring directory {
        separator == std::wstring::npos ? L"." : target.substr(0, separator + 1)};
    wchar_t temporary[MAX_PATH] {};
    if (!GetTempFileNameW(directory.c_str(), L"esi", 0, temporary)) {
        error = "Cannot create temporary image file";
        return false;
    }
    FILE* file {_wfopen(temporary, L"wb")};
#else
    std::string temporary {path + ".tmp.XXXXXX"};
    const int fd {mkstemp(&temporary[0])};
    mode_t mode {0};
    bool modeReady {false};
    if (fd >= 0) {
        struct stat targetStat {};
        const int statResult {stat(path.c_str(), &targetStat)};
        if (statResult == 0 && S_ISREG(targetStat.st_mode)) {
            mode = targetStat.st_mode & 07777;
            modeReady = true;
        }
        else if (statResult == 0 || errno == ENOENT) {
            // A sibling created with 0666 obtains the process umask without changing it.
            const std::string probe {temporary + ".mode"};
            const int probeFd {open(probe.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666)};
            if (probeFd >= 0) {
                struct stat probeStat {};
                modeReady = fstat(probeFd, &probeStat) == 0;
                mode = probeStat.st_mode & 0777;
                const int closeResult {close(probeFd)};
                const int unlinkResult {unlink(probe.c_str())};
                if (closeResult != 0 || unlinkResult != 0)
                    modeReady = false;
            }
        }
    }
    FILE* file {fd >= 0 && modeReady ? fdopen(fd, "wb") : nullptr};
    if (fd >= 0 && !file)
        close(fd);
#endif
    bool ok {file && fwrite(encoded.data(), 1, encoded.size(), file) == encoded.size()};
#if !defined(_WIN64)
    if (ok)
        ok = fflush(file) == 0;
    if (ok)
        ok = fchmod(fd, mode) == 0;
#endif
    if (file && fclose(file) != 0)
        ok = false;
#if defined(_WIN64)
    if (ok)
        ok = MoveFileExW(temporary, target.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!ok)
        DeleteFileW(temporary);
#else
    if (ok)
        ok = rename(temporary.c_str(), path.c_str()) == 0;
    if (!ok && fd >= 0)
        unlink(temporary.c_str());
#endif
    if (!ok)
        error = "Cannot write or replace image file";
    return ok;
}

std::vector<unsigned char> ImageIO::loadFromMemoryRGBA32(const unsigned char* data,
                                                         const size_t size,
                                                         size_t& width,
                                                         size_t& height)
{
    width = height = 0;
    ImageBuffer image;
    std::string error;
    if (!loadFromMemory(data, size, image, error)) {
        LOG(LogError) << "Cannot decode image: " << error;
        return {};
    }
    width = image.width;
    height = image.height;
    return toTexturePixels(image);
}

std::vector<unsigned char> ImageIO::toTexturePixels(const ImageBuffer& image)
{
    if (!validDimensions(image.width, image.height) ||
        image.pixels.size() != image.width * image.height * 4)
        return {};
    std::vector<unsigned char> pixels {image.pixels};
    flipPixelsVert(pixels.data(), image.width, image.height);
    for (size_t i {0}; i < pixels.size(); i += 4) {
        const unsigned int alpha {pixels[i + 3]};
        for (size_t c {0}; c < 3; ++c)
            pixels[i + c] = static_cast<unsigned char>((pixels[i + c] * alpha + 127) / 255);
    }
    return pixels;
}

void ImageIO::flipPixelsVert(unsigned char* imagePx, const size_t& width, const size_t& height)
{
    unsigned int temp;
    unsigned int* arr {reinterpret_cast<unsigned int*>(imagePx)};
    for (size_t y = 0; y < height / 2; ++y) {
        for (size_t x = 0; x < width; ++x) {
            temp = arr[x + (y * width)];
            arr[x + (y * width)] = arr[x + (height * width) - ((y + 1) * width)];
            arr[x + (height * width) - ((y + 1) * width)] = temp;
        }
    }
}
