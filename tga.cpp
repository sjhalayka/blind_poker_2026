#include "tga.hpp"

#include <algorithm>
#include <cstdio>

namespace {

struct FileCloser {
    FILE* f;
    ~FileCloser() { if (f) std::fclose(f); }
};

} // namespace

bool loadTga(const std::string& path, TgaImage& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    FileCloser closer{f};

    uint8_t h[18];
    if (std::fread(h, 1, 18, f) != 18) return false;

    const int idLength = h[0];
    const int colorMapType = h[1];
    const int imageType = h[2];
    const int width = h[12] | (h[13] << 8);
    const int height = h[14] | (h[15] << 8);
    const int bpp = h[16];
    const int descriptor = h[17];

    if (colorMapType != 0) return false;
    if (imageType != 2 && imageType != 10) return false;
    if (bpp != 24 && bpp != 32) return false;
    if (width <= 0 || height <= 0) return false;

    if (idLength > 0 && std::fseek(f, idLength, SEEK_CUR) != 0) return false;

    const int bytesPP = bpp / 8;
    const size_t pixelCount = (size_t)width * (size_t)height;
    std::vector<uint8_t> raw(pixelCount * 4);

    auto storePixel = [&](size_t i, const uint8_t* px) {
        raw[i * 4 + 0] = px[2];                       // R (file is BGR[A])
        raw[i * 4 + 1] = px[1];                       // G
        raw[i * 4 + 2] = px[0];                       // B
        raw[i * 4 + 3] = bytesPP == 4 ? px[3] : 255;  // A
    };

    if (imageType == 2) {
        std::vector<uint8_t> buf(pixelCount * bytesPP);
        if (std::fread(buf.data(), 1, buf.size(), f) != buf.size()) return false;
        for (size_t i = 0; i < pixelCount; ++i) storePixel(i, &buf[i * bytesPP]);
    } else {
        size_t i = 0;
        uint8_t px[4];
        while (i < pixelCount) {
            int hdr = std::fgetc(f);
            if (hdr == EOF) return false;
            int count = (hdr & 0x7f) + 1;
            if (hdr & 0x80) {
                if (std::fread(px, 1, bytesPP, f) != (size_t)bytesPP) return false;
                for (int k = 0; k < count && i < pixelCount; ++k) storePixel(i++, px);
            } else {
                for (int k = 0; k < count && i < pixelCount; ++k) {
                    if (std::fread(px, 1, bytesPP, f) != (size_t)bytesPP) return false;
                    storePixel(i++, px);
                }
            }
        }
    }

    // Bit 5 of the descriptor set = top-left origin. Otherwise rows are stored
    // bottom-up and must be flipped so that row 0 is the top of the picture.
    const bool topOrigin = (descriptor & 0x20) != 0;
    out.width = width;
    out.height = height;
    out.rgba.resize(raw.size());
    const size_t rowBytes = (size_t)width * 4;
    for (int y = 0; y < height; ++y) {
        int src = topOrigin ? y : (height - 1 - y);
        std::copy(raw.begin() + src * rowBytes, raw.begin() + (src + 1) * rowBytes,
                  out.rgba.begin() + y * rowBytes);
    }
    return true;
}
