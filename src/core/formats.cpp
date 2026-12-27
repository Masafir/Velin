#include "core/formats.h"

#include <objbase.h>

#include <algorithm>
#include <functional>
#include <thread>

#include "core/pdfbook.h"
#include "core/pdfwrite.h"
#include "core/xml.h"
#include "core/zip.h"

namespace velin {
namespace {

struct Page {
    std::string raw; // telle que dans le livre
    Jpeg jpeg;
    bool ok = false;
};

// Prépare les pages par petits lots sur plusieurs fils, et les livre dans l'ordre.
void EachPage(const ZipReader& zip, const std::vector<std::string>& names, const CancelFlag& cancel, const std::function<void(size_t, const Jpeg&)>& use) {
    const size_t batch = std::clamp<size_t>(std::thread::hardware_concurrency() / 2, 1, 6);
    for (size_t at = 0; at < names.size(); at += batch) {
        if (cancel)
            throw Cancelled{};
        std::vector<Page> pages(std::min(batch, names.size() - at));
        for (size_t k = 0; k < pages.size(); ++k)
            pages[k].raw = zip.Read(zip.Find(names[at + k]));
        {
            std::vector<std::jthread> threads;
            for (auto& p : pages)
                threads.emplace_back([&p] {
                    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                    try {
                        p.ok = ToJpeg(std::move(p.raw), p.jpeg);
                    } catch (...) { // mémoire : signalé comme une page illisible
                    }
                    CoUninitialize();
                });
        }
        for (size_t k = 0; k < pages.size(); ++k) {
            if (!pages[k].ok)
                throw Error{L"Page " + std::to_wstring(at + k + 1) + L" illisible"};
            use(at + k, pages[k].jpeg);
        }
    }
}

void ComicToPdf(const ZipReader& zip, const Meta& meta, const std::wstring& out, const CancelFlag& cancel) {
    PdfWriter pdf(out);
    EachPage(zip, cbz::Pages(zip), cancel, [&](size_t, const Jpeg& j) {
        const float h = 842, w = std::clamp(h * j.w / j.h, 10.f, 14000.f);
        char size[64];
        snprintf(size, sizeof(size), "q %.2f 0 0 %.2f 0 0 cm/I Do Q", w, h);
        const int id = pdf.Picture(j);
        pdf.Page(w, h, size, "/XObject<</I " + std::to_string(id) + " 0 R>>");
    });
    pdf.Finish(meta);
}

void ComicToEpub(const ZipReader& zip, const Meta& meta, const std::wstring& out, const CancelFlag& cancel) {
    const std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n", title = xml::Escape(meta.title);
    ZipWriter epub(out);
    epub.Add("mimetype", "application/epub+zip", false);
    epub.Add("META-INF/container.xml",
             xml + "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile "
                   "full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>", true);
    std::string manifest, spine;
    EachPage(zip, cbz::Pages(zip), cancel, [&](size_t i, const Jpeg& j) {
        char n[16];
        snprintf(n, sizeof(n), "%04zu", i + 1);
        const std::string id = n, w = std::to_string(j.w), h = std::to_string(j.h);
        epub.Add("OEBPS/" + id + ".jpg", j.data, false);
        epub.Add("OEBPS/" + id + ".xhtml",
                 xml + "<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>" + title +
                     "</title><meta name=\"viewport\" content=\"width=" + w + ", height=" + h +
                     "\"/><style>html,body{margin:0;padding:0}img{display:block;width:100%;height:auto}</style></head><body><img src=\"" + id +
                     ".jpg\" alt=\"\"/></body></html>\n", true);
        manifest += "<item id=\"i" + id + "\" href=\"" + id + ".jpg\" media-type=\"image/jpeg\"" + (i ? "" : " properties=\"cover-image\"") +
                    "/>\n<item id=\"p" + id + "\" href=\"" + id + ".xhtml\" media-type=\"application/xhtml+xml\"/>\n";
        spine += "<itemref idref=\"p" + id + "\"/>\n";
    });
    GUID g{};
    CoCreateGuid(&g);
    wchar_t guid[40];
    StringFromGUID2(g, guid, 40);
    const std::string id = "urn:uuid:" + Narrow(Lower(std::wstring(guid + 1, 36)));
    SYSTEMTIME now;
    GetSystemTime(&now);
    char date[32];
    snprintf(date, sizeof(date), "%04d-%02d-%02dT%02d:%02d:%02dZ", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    epub.Add("OEBPS/nav.xhtml",
             xml + "<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\"><head><title>" + title +
                 "</title></head><body><nav epub:type=\"toc\"><ol><li><a href=\"0001.xhtml\">" + title + "</a></li></ol></nav></body></html>\n", true);
    epub.Add("OEBPS/content.opf",
             xml + "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">\n"
                   "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n<dc:identifier id=\"id\">" + id + "</dc:identifier>\n<dc:title>" + title +
                 "</dc:title>\n" + (meta.author.empty() ? "" : "<dc:creator>" + xml::Escape(meta.author) + "</dc:creator>\n") +
                 (meta.isbn.empty() ? "" : "<dc:identifier>urn:isbn:" + Narrow(meta.isbn) + "</dc:identifier>\n") +
                 "<dc:language>fr</dc:language>\n<meta property=\"dcterms:modified\">" + date +
                 "</meta>\n<meta property=\"rendition:layout\">pre-paginated</meta>\n<meta property=\"rendition:spread\">none</meta>\n"
                 "<meta name=\"cover\" content=\"i0001\"/>\n</metadata>\n<manifest>\n"
                 "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n" + manifest + "</manifest>\n<spine" +
                 (cbz::RightToLeft(zip) ? " page-progression-direction=\"rtl\"" : "") + ">\n" + spine + "</spine>\n</package>\n", true);
    epub.Finish();
}

std::string PlainText(const BookText& book) {
    std::wstring out = book.meta.title + L"\n" + (book.meta.author.empty() ? L"" : book.meta.author + L"\n");
    for (const auto& section : book.sections)
        for (const auto& p : section)
            if (p.kind != Piece::Kind::Picture)
                out += (p.kind == Piece::Kind::Heading ? L"\n\n" : L"\n") + p.Text() + L"\n";
    std::wstring lines;
    for (wchar_t c : out) {
        if (c == 0xAD) // césure facultative, invisible
            continue;
        if (c == L'\n')
            lines += L'\r';
        lines += c;
    }
    return "\xEF\xBB\xBF" + Narrow(lines);
}

} // namespace

const std::vector<std::string>& Formats(bool comic) {
    static const std::vector<std::string> comics = {"cbz", "pdf", "epub"}, texts = {"epub", "pdf", "txt", "cbz"};
    return comic ? comics : texts;
}

void ConvertBook(const std::wstring& source, bool comic, const std::wstring& pdf, std::string_view format, const std::wstring& out,
                 const CancelFlag& cancel) {
    if (comic) {
        const Meta meta = cbz::Inspect(source).meta;
        ZipReader zip(source);
        if (format == "pdf")
            return ComicToPdf(zip, meta, out, cancel);
        if (format == "epub")
            return ComicToEpub(zip, meta, out, cancel);
        throw Error{L"Format non pris en charge"};
    }
    ZipReader zip(source);
    const BookText book = ReadBook(zip);
    if (format == "txt") {
        if (!WriteFileAtomic(out, PlainText(book)))
            throw Error{L"Espace disque insuffisant"};
    } else if (format == "pdf") {
        TypesetPdf(book, zip, out, cancel);
    } else if (format == "cbz") {
        struct Temp {
            std::wstring path;
            ~Temp() {
                if (!path.empty())
                    DeleteFileW(path.c_str());
            }
        } temp;
        if (pdf.empty()) {
            temp.path = out + L".pdf";
            TypesetPdf(book, zip, temp.path, cancel);
        }
        PdfToCbz(pdf.empty() ? temp.path : pdf, out, cancel);
        cbz::Update(out, book.meta, nullptr);
    } else {
        throw Error{L"Format non pris en charge"};
    }
}

} // namespace velin
