#pragma once
// Images par WIC (JPEG, PNG, WebP, GIF…). Le fil appelant doit avoir initialisé COM.
#include <cstdint>
#include <string>
#include <vector>

#include "core/util.h"

struct IStream;

namespace velin {

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> bgr; // 3 octets par pixel, lignes jointives
};

// Applique l'orientation EXIF, pose la transparence sur du blanc et réduit si besoin aux dimensions données.
bool DecodeImage(std::string_view bytes, int maxW, int maxH, Image& out);
bool DecodeStream(IStream* stream, int maxW, int maxH, Image& out);
std::string EncodeJpeg(const Image& image, float quality = 0.88f); // vide en cas d'échec
std::string EncodePng(const Image& image);
Image Crop(const Image& image, int x, int y, int w, int h);

} // namespace velin
