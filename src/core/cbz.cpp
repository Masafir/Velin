#include <algorithm>
#include <map>

#include "core/book.h"
#include "core/xml.h"
#include "core/zip.h"

namespace velin::cbz {
namespace {

constexpr const char* kInfo = "ComicInfo.xml";
constexpr const char* kEmpty = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<ComicInfo>\n</ComicInfo>\n";
// Noms possibles de la couverture ajoutée : le premier qui passe avant toutes les pages est retenu.
constexpr const char* kCovers[] = {"0000-cover.jpg", "00000000-cover.jpg", "!cover.jpg"};

std::string LowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](char c) { return char(tolower(uint8_t(c))); });
    return s;
}

bool IsImage(const std::string& name) {
    std::string n = LowerAscii(name);
    std::string base = n.substr(n.rfind('/') + 1);
    if (n.starts_with("__macosx") || base.starts_with("._"))
        return false;
    for (const char* ext : {".jpg", ".jpeg", ".png", ".webp", ".gif"})
        if (n.ends_with(ext))
            return true;
    return false;
}

std::string FirstPage(const ZipReader& zip) {
    std::string first;
    for (const auto& e : zip.entries)
        if (IsImage(e.name) && (first.empty() || NaturalLess(e.name, first)))
            first = e.name;
    if (first.empty())
        throw Error{L"Aucune image dans ce fichier"};
    return first;
}

int Child(const xml::Document& d, std::string_view name) {
    for (size_t i = 0; i < d.nodes.size(); ++i)
        if (d.nodes[i].name == name && d.nodes[i].parent == 0)
            return int(i);
    return -1;
}

std::string CoverName(const ZipReader& zip) {
    std::string first = FirstPage(zip);
    std::string dir = first.substr(0, first.rfind('/') + 1);
    for (const char* name : kCovers)
        if (first == dir + name) // déjà ajoutée par Vélin : remplacée
            return first;
    for (const char* name : kCovers) {
        std::string candidate = dir + name;
        bool before = std::all_of(zip.entries.begin(), zip.entries.end(), [&](const ZipEntry& e) {
            return !IsImage(e.name) || (candidate < e.name && NaturalLess(candidate, e.name));
        });
        if (before)
            return candidate;
    }
    return dir + kCovers[2];
}

} // namespace

bool NaturalLess(std::string_view a, std::string_view b) {
    size_t i = 0, j = 0;
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    while (i < a.size() && j < b.size()) {
        if (digit(a[i]) && digit(b[j])) {
            while (i < a.size() && a[i] == '0')
                ++i;
            while (j < b.size() && b[j] == '0')
                ++j;
            size_t x = i, y = j;
            while (x < a.size() && digit(a[x]))
                ++x;
            while (y < b.size() && digit(b[y]))
                ++y;
            if (x - i != y - j)
                return x - i < y - j;
            if (int c = a.substr(i, x - i).compare(b.substr(j, y - j)))
                return c < 0;
            i = x;
            j = y;
            continue;
        }
        int x = tolower(uint8_t(a[i])), y = tolower(uint8_t(b[j]));
        if (x != y)
            return x < y;
        ++i;
        ++j;
    }
    if (a.size() - i != b.size() - j)
        return a.size() - i < b.size() - j;
    return a < b;
}

std::vector<std::string> Pages(const ZipReader& zip) {
    std::vector<std::string> out;
    for (const auto& e : zip.entries)
        if (IsImage(e.name))
            out.push_back(e.name);
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return NaturalLess(a, b); });
    return out;
}

bool RightToLeft(const ZipReader& zip) {
    try {
        if (int i = zip.Find(kInfo); i >= 0) {
            auto d = xml::Parse(zip.Read(i));
            int n = Child(d, "Manga");
            return n >= 0 && d.Text(n) == "YesAndRightToLeft";
        }
    } catch (const Error&) {
    }
    return false;
}

Inspected Inspect(const std::wstring& path) {
    ZipReader zip(path);
    std::string first = FirstPage(zip);
    Inspected out;
    try {
        if (int i = zip.Find(kInfo); i >= 0) {
            auto d = xml::Parse(zip.Read(i));
            auto get = [&](const char* name) {
                int n = Child(d, name);
                return n < 0 ? std::wstring() : Squeeze(Widen(d.Text(n)));
            };
            out.meta = {get("Title"), get("Writer"), CleanIsbn(get("GTIN"))};
        }
    } catch (const Error&) { // fiche facultative
    }
    out.cover = zip.Read(zip.Find(first));
    return out;
}

void Update(const std::wstring& path, const Meta& meta, const Image* cover) {
    std::map<std::string, std::string> changes;
    {
        ZipReader zip(path);
        xml::Document d;
        try {
            int i = zip.Find(kInfo);
            d = xml::Parse(i >= 0 ? zip.Read(i) : kEmpty);
        } catch (const Error&) {
            d = xml::Parse(kEmpty);
        }
        if (!d.nodes[0].innerEnd)
            d = xml::Parse(kEmpty);
        std::vector<xml::Edit> edits;
        std::string added;
        const std::pair<const char*, const std::wstring*> fields[] = {
            {"Title", &meta.title}, {"Writer", &meta.author}, {"GTIN", &meta.isbn}};
        for (auto [name, value] : fields) {
            std::string element =
                value->empty() ? "" : std::string("<") + name + ">" + xml::Escape(*value) + "</" + name + ">";
            if (int n = Child(d, name); n >= 0)
                edits.push_back({d.nodes[size_t(n)].begin, d.nodes[size_t(n)].end, element});
            else
                added += element;
        }
        edits.push_back({d.nodes[0].innerEnd, d.nodes[0].innerEnd, added});
        changes[kInfo] = xml::Splice(d.source, edits);
        if (cover) {
            auto data = EncodeJpeg(*cover);
            if (data.empty())
                throw Error{L"Image illisible"};
            changes[CoverName(zip)] = data;
        }
    }
    RewriteZip(path, std::move(changes));
}

} // namespace velin::cbz
