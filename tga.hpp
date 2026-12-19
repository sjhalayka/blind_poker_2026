#pragma once



#define _CRT_SECURE_NO_WARNINGS


#include <cstdint>
#include <string>
#include <vector>

// Decoded TGA image as tightly packed RGBA8, first row = top of the image.
struct TgaImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
};

// Supports uncompressed (type 2) and RLE (type 10) true-colour images with
// 24 or 32 bits per pixel, either origin. Returns false on any error.
bool loadTga(const std::string& path, TgaImage& out);
