#include "core/pdfwrite.h"

#include <algorithm>

#include "core/flate.h"

namespace velin {
namespace {

// Dimensions d'un JPEG que tout lecteur PDF affiche correctement ; false s'il vaut mieux le réencoder.
bool Usable(std::string_view s, Jpeg& out) {
    auto b = [&](size_t i) { return i < s.size() ? int(uint8_t(s[i])) : 0; };
    if (b(0) != 0xFF || b(1) != 0xD8)
        return false;
    for (size_t p = 2; p + 9 < s.size();) {
        if (b(p) != 0xFF)
            return false;
        int m = b(p + 1);
        if (m == 0xFF) {
            ++p;
            continue;
        }
        size_t n = size_t(b(p + 2) << 8 | b(p + 3));
        if (m == 0xE1 && s.substr(p + 4, 4) == "Exif") // peut-être tournée : le PDF ignorerait la rotation
            return false;
        if (m >= 0xC0 && m <= 0xC2) {
            out.h = b(p + 5) << 8 | b(p + 6);
            out.w = b(p + 7) << 8 | b(p + 8);
            out.channels = b(p + 9);
            return b(p + 4) == 8 && out.w && out.h && (out.channels == 1 || out.channels == 3);
        }
        if (m == 0xD9 || m == 0xDA || n < 2)
            return false;
        p += 2 + n;
    }
    return false;
}

} // namespace

bool ToJpeg(std::string bytes, Jpeg& out) {
    if (Usable(bytes, out)) {
        out.data = std::move(bytes);
        return true;
    }
    Image image;
    if (!DecodeImage(bytes, 6000, 6000, image))
        return false;
    out.data = EncodeJpeg(image, 0.9f);
    out.w = image.w;
    out.h = image.h;
    out.channels = 3;
    return !out.data.empty();
}

PdfWriter::PdfWriter(const std::wstring& path)
    : file_(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)), path_(path) {
    if (!file_)
        throw Error{L"Impossible d'écrire le PDF"};
    Write("%PDF-1.7\n%\xE2\xE3\xCF\xD3\n");
    tree_ = Reserve();
}
PdfWriter::~PdfWriter() {
    file_.Close();
    if (!done_)
        DeleteFileW(path_.c_str());
}
void PdfWriter::Write(std::string_view bytes) {
    at_ += bytes.size();
    while (!bytes.empty()) {
        DWORD n = 0;
        if (!WriteFile(file_.Get(), bytes.data(), DWORD(std::min<size_t>(bytes.size(), 1 << 28)), &n, nullptr) || !n)
            throw Error{L"Espace disque insuffisant"};
        bytes.remove_prefix(n);
    }
}
int PdfWriter::Reserve() {
    offsets_.push_back(0);
    return int(offsets_.size()) - 1;
}
void PdfWriter::Put(int id, std::string_view body) {
    offsets_[size_t(id)] = at_;
    Write(std::to_string(id) + " 0 obj\n");
    Write(body);
    Write("\nendobj\n");
}
int PdfWriter::Add(std::string_view body) {
    int id = Reserve();
    Put(id, body);
    return id;
}
int PdfWriter::Stream(const std::string& dict, std::string_view data, bool compress, int id) {
    if (!id)
        id = Reserve();
    std::string packed;
    if (compress) {
        packed = flate::Deflate(data);
        data = packed;
    }
    offsets_[size_t(id)] = at_;
    Write(std::to_string(id) + " 0 obj\n<<" + dict + (compress ? "/Filter/FlateDecode" : "") + "/Length " +
          std::to_string(data.size()) + ">>\nstream\n");
    Write(data);
    Write("\nendstream\nendobj\n");
    return id;
}
int PdfWriter::Picture(const Jpeg& image) {
    return Stream("/Type/XObject/Subtype/Image/BitsPerComponent 8/Filter/DCTDecode/Width " + std::to_string(image.w) + "/Height " +
                      std::to_string(image.h) + "/ColorSpace/" + (image.channels == 1 ? "DeviceGray" : "DeviceRGB"),
                  image.data, false);
}
void PdfWriter::Page(float w, float h, const std::string& content, const std::string& resources) {
    int stream = Stream("", content, true);
    char box[64];
    snprintf(box, sizeof(box), "%.2f %.2f", w, h);
    pages_.push_back(Add("<</Type/Page/Parent " + std::to_string(tree_) + " 0 R/MediaBox[0 0 " + box + "]/Contents " +
                         std::to_string(stream) + " 0 R/Resources<<" + resources + ">>>>"));
}
void PdfWriter::Finish(const Meta& meta, const std::string& catalog) {
    std::string kids;
    for (int p : pages_)
        kids += std::to_string(p) + " 0 R ";
    Put(tree_, "<</Type/Pages/Count " + std::to_string(pages_.size()) + "/Kids[" + kids + "]>>");
    int root = Add("<</Type/Catalog/Pages " + std::to_string(tree_) + " 0 R/ViewerPreferences<</DisplayDocTitle true>>" + catalog + ">>");
    int info = Add("<</Title " + PdfText(meta.title) + (meta.author.empty() ? "" : "/Author " + PdfText(meta.author)) +
                   "/Producer(Velin)>>");
    const uint64_t start = at_;
    std::string table = "xref\n0 " + std::to_string(offsets_.size()) + "\n0000000000 65535 f \n";
    for (size_t i = 1; i < offsets_.size(); ++i) {
        char line[24];
        snprintf(line, sizeof(line), "%010llu 00000 n \n", offsets_[i]);
        table += line;
    }
    Write(table + "trailer\n<</Size " + std::to_string(offsets_.size()) + "/Root " + std::to_string(root) + " 0 R/Info " +
          std::to_string(info) + " 0 R>>\nstartxref\n" + std::to_string(start) + "\n%%EOF\n");
    done_ = true;
    file_.Close();
}

std::string PdfText(std::wstring_view s) {
    std::string out = "<FEFF";
    char hex[8];
    for (wchar_t c : s) {
        snprintf(hex, sizeof(hex), "%04X", unsigned(c));
        out += hex;
    }
    return out + ">";
}

} // namespace velin
