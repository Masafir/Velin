#pragma once
// Contenu d'un EPUB, ramené à des titres, des paragraphes et des images.
#include <string>
#include <vector>

#include "core/book.h"
#include "core/reflow.h"
#include "core/zip.h"

namespace velin {

struct Piece {
    enum class Kind { Heading, Paragraph, Picture } kind = Kind::Paragraph;
    int level = 0; // titre : 1 à 6
    bool centered = false;
    Spans spans;
    std::string image; // chemin dans l'archive
    std::wstring Text() const; // tel quel, avec les retours à la ligne et les espaces insécables
};
using Section = std::vector<Piece>; // un fichier du livre ; commence sur une nouvelle page

struct BookText {
    Meta meta;
    std::string cover; // chemin dans l'archive, vide si absente
    std::vector<Section> sections;
};

BookText ReadBook(const ZipReader& zip);
Section ReadXhtml(std::string source, const std::string& path, const std::string& css); // exposé pour les tests

} // namespace velin
