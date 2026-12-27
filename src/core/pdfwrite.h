#pragma once
// Écriture de PDF : pages d'images d'une BD, ou roman mis en page.
#include <string>
#include <string_view>
#include <vector>

#include "core/booktext.h"

namespace velin {

struct Jpeg {
    std::string data;
    int w = 0, h = 0, channels = 3;
};
// Garde un JPEG tel quel quand c'est possible, convertit le reste.
bool ToJpeg(std::string bytes, Jpeg& out);

class PdfWriter {
public:
    explicit PdfWriter(const std::wstring& path);
    ~PdfWriter(); // efface le fichier si Finish n'a pas été appelé
    int Reserve();
    void Put(int id, std::string_view body);
    int Add(std::string_view body);
    int Stream(const std::string& dict, std::string_view data, bool compress, int id = 0);
    int Picture(const Jpeg& image);
    void Page(float w, float h, const std::string& content, const std::string& resources);
    int PageCount() const {
        return int(pages_.size());
    }
    int PageId(int index) const {
        return pages_[size_t(index)];
    }
    void Finish(const Meta& meta, const std::string& catalog = {});

private:
    void Write(std::string_view bytes);
    Handle file_;
    std::wstring path_;
    std::vector<uint64_t> offsets_{0};
    std::vector<int> pages_;
    int tree_ = 0;
    uint64_t at_ = 0;
    bool done_ = false;
};
std::string PdfText(std::wstring_view s); // chaîne UTF-16 d'un PDF

void TypesetPdf(const BookText& book, const ZipReader& zip, const std::wstring& out, const CancelFlag& cancel);

} // namespace velin
