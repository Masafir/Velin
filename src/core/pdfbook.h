#pragma once
// Conversion des PDF : texte reconstruit en EPUB, ou pages en images dans un CBZ.
#include <memory>
#include <string>
#include <vector>

#include "core/book.h"
#include "core/pdf.h"
#include "core/reflow.h"

namespace velin {

// Texte et images d'une page, dans l'ordre du document.
struct PdfPageContent {
    std::vector<Line> lines;
    struct Box {
        float x0, y0, x1, y1; // depuis le coin inférieur gauche de la page affichée
    };
    std::vector<Box> images;
    float width = 0, height = 0;
    size_t letters = 0;
    size_t unknown = 0; // caractères dont la police ne donne pas le sens
};

class PdfTextReader {
public:
    explicit PdfTextReader(pdf::File& file);
    ~PdfTextReader();
    PdfPageContent Read(const pdf::Page& page);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Rendu par le moteur PDF de Windows. À utiliser depuis un fil COM multithread.
class PdfRenderer {
public:
    explicit PdfRenderer(const std::wstring& path); // lève Error
    ~PdfRenderer();
    int Count() const;
    Image Render(int page, int maxHeight); // largeur bornée au double de la hauteur

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct PdfResult {
    bool text = false; // true : EPUB écrit, false : CBZ écrit
    Meta meta;
};
// Écrit `epubPath` ou `cbzPath` selon le contenu. `fallback` sert de titre si le PDF n'en a pas.
PdfResult ConvertPdf(const std::wstring& source, const std::wstring& epubPath, const std::wstring& cbzPath,
                     const std::wstring& fallback, const Progress& progress, const CancelFlag& cancel);

// Toutes les pages en images dans un CBZ.
void PdfToCbz(const std::wstring& source, const std::wstring& cbzPath, const CancelFlag& cancel);

} // namespace velin
