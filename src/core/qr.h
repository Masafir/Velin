#pragma once
#include <array>
#include <string_view>

namespace velin {

// Code QR version 3, correction moyenne : assez pour une adresse de 42 octets.
inline constexpr int kQrSide = 29;
using QrCode = std::array<std::array<bool, kQrSide>, kQrSide>; // [ligne][colonne], true = noir
bool MakeQr(std::string_view text, QrCode& out);

} // namespace velin
