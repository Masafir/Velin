#pragma once
// Informations d'un livre, et lecture ou modification des EPUB et des CBZ.
#include <string>
#include <vector>

#include "core/image.h"

namespace velin {

struct Meta {
    std::wstring title, author, isbn;
    bool operator==(const Meta&) const = default;
};

// ISBN sans tirets, ou vide s'il est invalide.
std::wstring CleanIsbn(std::wstring_view text);

struct Inspected {
    Meta meta;
    std::string cover; // image telle quelle, vide si absente
};

class ZipReader;

namespace epub {
struct Index { // chemins dans l'archive
    Meta meta;
    std::string cover;
    std::vector<std::string> pages, styles; // dans l'ordre de lecture
};
Index ReadIndex(const ZipReader& zip);
Inspected Inspect(const std::wstring& path);
void Update(const std::wstring& path, const Meta& meta, const Image* cover);
// Exposés pour les tests.
std::string Resolve(const std::string& opfPath, const std::string& href);
std::string EditOpf(const std::string& opf, const Meta& meta);
} // namespace epub

namespace cbz {
Inspected Inspect(const std::wstring& path);
void Update(const std::wstring& path, const Meta& meta, const Image* cover);
std::vector<std::string> Pages(const ZipReader& zip); // images, dans l'ordre de lecture
bool RightToLeft(const ZipReader& zip);               // manga
bool NaturalLess(std::string_view a, std::string_view b); // « 2 » avant « 10 »
} // namespace cbz

} // namespace velin
