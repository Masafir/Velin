#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace velin::flate {

// Décompresse un flux zlib (ou deflate brut). Renvoie false si le flux est tronqué ou invalide ;
// `out` contient alors ce qui a pu être décodé (beaucoup de PDF ont des flux légèrement abîmés).
bool Inflate(std::string_view in, std::string& out);

// Compresse au format zlib (LZ77 + Huffman fixe) : suffisant pour les flux que nous écrivons.
std::string Deflate(std::string_view in);

} // namespace velin::flate
