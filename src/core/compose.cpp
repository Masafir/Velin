#include "core/compose.h"

#include <objbase.h>

#include <sstream>

#include "core/xml.h"
#include "core/zip.h"

namespace velin {
namespace {

constexpr const char* kXml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";

constexpr const char* kContainer =
    R"(<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>)";

constexpr const char* kStyle = R"(body{margin:0;padding:0}
h1{font-size:1.5em;text-align:center;margin:2em 0 1.5em;page-break-after:avoid}
h2{font-size:1.2em;text-align:center;margin:1.5em 0 1em;page-break-after:avoid}
p{margin:0;text-indent:1.2em;text-align:justify}
p.center{text-indent:0;text-align:center;margin:.5em 0}
div{text-align:center;margin:1em 0}
img{max-width:100%;max-height:100%}
)";

std::string Markup(const Spans& spans, bool withBold) {
    Spans trimmed = spans;
    if (!trimmed.empty()) {
        auto& a = trimmed.front().text;
        a.erase(0, a.size() + 1 - Trim(a + L"|").size());
        auto& b = trimmed.back().text;
        while (!b.empty() && IsSpace(b.back()))
            b.pop_back();
    }
    std::string out;
    for (const auto& s : trimmed) {
        std::string text = xml::Escape(s.text);
        if (Trim(s.text).empty()) {
            out += text;
            continue;
        }
        bool bold = s.bold && withBold;
        out += std::string(bold ? "<b>" : "") + (s.italic ? "<i>" : "") + text + (s.italic ? "</i>" : "") + (bold ? "</b>" : "");
    }
    return out;
}

// Français par défaut : seul l'anglais est distingué.
const char* Language(const std::vector<Chapter>& chapters) {
    size_t french = 0, english = 0;
    for (const auto& c : chapters)
        for (const auto& b : c.blocks) {
            std::wistringstream words(Plain(b.spans));
            for (std::wstring w; words >> w;) {
                for (const wchar_t* f : {L"le", L"la", L"les", L"et", L"un", L"une", L"que"})
                    french += w == f;
                for (const wchar_t* e : {L"the", L"and", L"of", L"to", L"was", L"is"})
                    english += w == e;
            }
        }
    return english > french ? "en" : "fr";
}

std::string Uuid() {
    GUID g{};
    CoCreateGuid(&g);
    wchar_t text[40];
    StringFromGUID2(g, text, 40);
    return "urn:uuid:" + Narrow(Lower(std::wstring(text + 1, 36)));
}

} // namespace

void WriteEpub(const std::wstring& path, const Meta& meta, const Image* cover, const std::vector<Chapter>& chapters) {
    ZipWriter zip(path);
    const std::string lang = Language(chapters), title = xml::Escape(meta.title), id = Uuid();
    const std::string html = std::string(kXml) + "<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\" "
                             "xmlns:epub=\"http://www.idpf.org/2007/ops\" xml:lang=\"" + lang + "\" lang=\"" + lang + "\">\n<head><title>";
    auto addImage = [&](const std::string& name, const Image& image) {
        auto data = EncodeJpeg(image);
        if (data.empty())
            throw Error{L"Image illisible"};
        zip.Add("OEBPS/" + name, data, false);
    };
    zip.Add("mimetype", "application/epub+zip", false);
    zip.Add("META-INF/container.xml", std::string(kXml) + kContainer, true);
    zip.Add("OEBPS/style.css", kStyle, true);

    std::string manifest, spine, nav, ncx;
    if (cover) {
        addImage("cover.jpg", *cover);
        manifest += "<item id=\"cover\" href=\"cover.jpg\" media-type=\"image/jpeg\" properties=\"cover-image\"/>\n";
    }
    int pictures = 0, number = 0, order = 0;
    for (const auto& chapter : chapters) {
        std::string body;
        for (const auto& b : chapter.blocks) {
            if (b.kind == Block::Kind::Heading) {
                const char* tag = b.main ? "h1" : "h2";
                body += std::string("<") + tag + ">" + Markup(b.spans, false) + "</" + tag + ">\n";
            } else if (b.kind == Block::Kind::Paragraph) {
                body += std::string(b.centered ? "<p class=\"center\">" : "<p>") + Markup(b.spans, true) + "</p>\n";
            } else {
                std::string name = "image" + std::to_string(++pictures);
                addImage(name + ".jpg", b.image);
                manifest += "<item id=\"" + name + "\" href=\"" + name + ".jpg\" media-type=\"image/jpeg\"/>\n";
                body += "<div><img src=\"" + name + ".jpg\" alt=\"\"/></div>\n";
            }
        }
        if (body.empty())
            body = "<p></p>\n";
        const std::string name = chapter.title.empty() ? title : xml::Escape(chapter.title);
        const std::string text = "text" + std::to_string(++number), file = text + ".xhtml";
        zip.Add("OEBPS/" + file,
                html + name + "</title><link rel=\"stylesheet\" type=\"text/css\" href=\"style.css\"/></head>\n<body>\n" +
                    body + "</body>\n</html>\n",
                true);
        manifest += "<item id=\"" + text + "\" href=\"" + file + "\" media-type=\"application/xhtml+xml\"/>\n";
        spine += "<itemref idref=\"" + text + "\"/>\n";
        if (!chapter.title.empty() || number == 1) {
            std::string rank = std::to_string(++order);
            nav += "<li><a href=\"" + file + "\">" + name + "</a></li>\n";
            ncx += "<navPoint id=\"p" + rank + "\" playOrder=\"" + rank + "\"><navLabel><text>" + name +
                   "</text></navLabel><content src=\"" + file + "\"/></navPoint>\n";
        }
    }
    SYSTEMTIME now;
    GetSystemTime(&now);
    char date[32];
    snprintf(date, sizeof(date), "%04d-%02d-%02dT%02d:%02d:%02dZ", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
             now.wSecond);
    zip.Add("OEBPS/nav.xhtml", html + title + "</title></head>\n<body><nav epub:type=\"toc\"><ol>\n" + nav +
                                   "</ol></nav></body>\n</html>\n", true);
    zip.Add("OEBPS/toc.ncx",
            std::string(kXml) + "<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\">\n<head><meta "
                                "name=\"dtb:uid\" content=\"" + id + "\"/></head>\n<docTitle><text>" + title +
                "</text></docTitle>\n<navMap>\n" + ncx + "</navMap>\n</ncx>\n", true);
    zip.Add("OEBPS/content.opf",
            std::string(kXml) +
                "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">\n<metadata "
                "xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n<dc:identifier id=\"id\">" + id +
                "</dc:identifier>\n<dc:title>" + title + "</dc:title>\n" +
                (meta.author.empty() ? "" : "<dc:creator>" + xml::Escape(meta.author) + "</dc:creator>\n") +
                "<dc:language>" + lang + "</dc:language>\n<meta property=\"dcterms:modified\">" + date + "</meta>\n" +
                (cover ? "<meta name=\"cover\" content=\"cover\"/>\n" : "") +
                "</metadata>\n<manifest>\n"
                "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n"
                "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n"
                "<item id=\"style\" href=\"style.css\" media-type=\"text/css\"/>\n" + manifest +
                "</manifest>\n<spine toc=\"ncx\">\n" + spine + "</spine>\n</package>\n", true);
    zip.Finish();
}

} // namespace velin
