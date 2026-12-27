#pragma once
// Reconstruit paragraphes et chapitres à partir des lignes d'un PDF.
#include <string>
#include <vector>

#include "core/image.h"

namespace velin {

struct Span {
    std::wstring text;
    bool bold = false, italic = false;
    bool SameStyle(const Span& o) const {
        return bold == o.bold && italic == o.italic;
    }
};
using Spans = std::vector<Span>;

struct Line {
    Spans spans;
    float x0 = 0, x1 = 0;
    float y = 0; // ligne de base, depuis le bas de la page
    float size = 0;
    std::wstring Text() const;
};

struct Picture {
    float top = 0; // bord supérieur, depuis le bas de la page
    Image image;
};

struct TextPage {
    std::vector<Line> lines;
    std::vector<Picture> pictures;
};

struct Block {
    enum class Kind { Heading, Paragraph, Picture } kind = Kind::Paragraph;
    Spans spans;
    bool main = false;     // titre de chapitre, par opposition à un sous-titre
    bool centered = false; // paragraphe
    Image image;
    int size = 0; // taille d'un titre, en demi-points
};

struct Chapter {
    std::wstring title;
    std::vector<Block> blocks;
};

std::wstring Plain(const Spans& spans);
std::vector<Chapter> Reflow(std::vector<TextPage> pages);

} // namespace velin
