#include <algorithm>
#include <map>
#include <optional>

#include "core/book.h"
#include "core/xml.h"
#include "core/zip.h"

namespace velin {

std::wstring CleanIsbn(std::wstring_view text) {
    std::wstring raw = Lower(Trim(text));
    for (std::wstring_view prefix : {L"urn:", L"isbn", L":"})
        if (raw.starts_with(prefix))
            raw.erase(0, prefix.size());
    std::wstring isbn;
    for (wchar_t c : raw) {
        if (IsSpace(c) || c == L'-' || c == 0x2010 || c == 0x2011)
            continue;
        if (c == L'x' && isbn.size() == 9)
            c = L'X';
        else if (c < L'0' || c > L'9')
            return {};
        isbn += c;
    }
    int sum = 0;
    if (isbn.size() == 10) {
        for (int i = 0; i < 10; ++i)
            sum += (isbn[size_t(i)] == L'X' ? 10 : isbn[size_t(i)] - L'0') * (10 - i);
        return sum % 11 == 0 ? isbn : L"";
    }
    if (isbn.size() != 13 || !(isbn.starts_with(L"978") || isbn.starts_with(L"979")) || isbn.find(L'X') != isbn.npos)
        return {};
    for (int i = 0; i < 13; ++i)
        sum += (isbn[size_t(i)] - L'0') * (i % 2 ? 3 : 1);
    return sum % 10 == 0 ? isbn : L"";
}

namespace epub {
namespace {

constexpr std::string_view kDc = "http://purl.org/dc/elements/1.1/";
constexpr const char* kOpf = "http://www.idpf.org/2007/opf";
constexpr const char* kCover = "velin-cover.jpg";

using xml::Document;
using xml::Node;

std::vector<int> Dc(const Document& d, std::string_view name) {
    std::vector<int> out;
    for (size_t i = 0; i < d.nodes.size(); ++i)
        if (d.nodes[i].name == name && d.nodes[i].ns == kDc)
            out.push_back(int(i));
    return out;
}

std::wstring Text(const Document& d, int node) {
    return Squeeze(Widen(d.Text(node)));
}

int Element(const Document& d, std::string_view name) {
    int i = d.Find(name);
    if (i < 0)
        throw Error{L"Fiche du livre incomplète"};
    return i;
}

std::vector<int> Authors(const Document& d) {
    auto list = Dc(d, "creator");
    std::erase_if(list, [&](int i) {
        auto* role = d.nodes[size_t(i)].Get("role");
        return role && *role != "aut";
    });
    return list;
}

int IsbnNode(const Document& d) {
    for (int i : Dc(d, "identifier"))
        if (!CleanIsbn(Text(d, i)).empty())
            return i;
    return -1;
}

int CoverItem(const Document& d) {
    for (size_t i = 0; i < d.nodes.size(); ++i)
        if (d.nodes[i].Is("item"))
            if (auto* p = d.nodes[i].Get("properties"); p && (" " + *p + " ").find(" cover-image ") != p->npos)
                return int(i);
    std::string id;
    for (const auto& n : d.nodes)
        if (n.Is("meta") && n.Get("name") && *n.Get("name") == "cover" && n.Get("content")) {
            id = *n.Get("content");
            break;
        }
    for (size_t i = 0; !id.empty() && i < d.nodes.size(); ++i) {
        const auto& n = d.nodes[i];
        if (n.Is("item") && n.Get("id") && *n.Get("id") == id && n.Get("media-type") &&
            n.Get("media-type")->starts_with("image/"))
            return int(i);
    }
    return -1;
}

Meta ReadMeta(const Document& d) {
    Meta m;
    if (auto t = Dc(d, "title"); !t.empty())
        m.title = Text(d, t[0]);
    for (int i : Authors(d))
        if (auto a = Text(d, i); !a.empty())
            m.author += (m.author.empty() ? L"" : L", ") + a;
    if (int i = IsbnNode(d); i >= 0)
        m.isbn = CleanIsbn(Text(d, i));
    return m;
}

struct Opf {
    std::string path, text;
};

Opf Load(const ZipReader& zip) {
    int c = zip.Find("META-INF/container.xml");
    if (c < 0)
        throw Error{L"Ce fichier n'est pas un EPUB"};
    auto doc = xml::Parse(zip.Read(c));
    int root = doc.Find("rootfile");
    auto* path = root >= 0 ? doc.nodes[size_t(root)].Get("full-path") : nullptr;
    int opf = path ? zip.Find(*path) : -1;
    if (opf < 0)
        throw Error{L"Fiche du livre introuvable"};
    return {*path, zip.Read(opf)};
}

// Polices simplement brouillées mises à part, un contenu chiffré est protégé par DRM.
bool HasDrm(const ZipReader& zip) {
    if (zip.Find("META-INF/rights.xml") >= 0 || zip.Find("META-INF/license.lcpl") >= 0)
        return true;
    int i = zip.Find("META-INF/encryption.xml");
    if (i < 0)
        return false;
    auto doc = xml::Parse(zip.Read(i));
    for (const auto& n : doc.nodes)
        if (n.Is("EncryptionMethod"))
            if (auto* a = n.Get("Algorithm");
                a && *a != "http://www.idpf.org/2008/embedding" && *a != "http://ns.adobe.com/pdf/enc#RC")
                return true;
    return false;
}

// Insère `content` à la fin d'un élément, même écrit <element/>.
xml::Edit Append(const Document& d, int node, const std::string& content) {
    const auto& n = d.nodes[size_t(node)];
    if (n.innerEnd)
        return {n.innerEnd, n.innerEnd, content};
    std::string tag = d.source.substr(n.begin, n.end - n.begin);
    std::string name = tag.substr(1, tag.find_first_of(" \t\r\n/>", 1) - 1);
    tag.erase(tag.size() - 2);
    return {n.begin, n.end, tag + ">" + content + "</" + name + ">"};
}

struct CoverEdit {
    std::string opf, path, data;
};

CoverEdit EditCover(const std::string& opfPath, const std::string& opf, const Image& image) {
    auto d = xml::Parse(opf);
    int current = CoverItem(d);
    const Node* item = current >= 0 ? &d.nodes[size_t(current)] : nullptr;
    if (item && item->Get("href") && item->Get("media-type")) {
        const auto& type = *item->Get("media-type");
        if (type == "image/jpeg" || type == "image/jpg")
            return {d.source, Resolve(opfPath, *item->Get("href")), EncodeJpeg(image)};
        if (type == "image/png")
            return {d.source, Resolve(opfPath, *item->Get("href")), EncodePng(image)};
    }
    auto* version = d.nodes[size_t(Element(d, "package"))].Get("version");
    bool v3 = version && version->starts_with('3');
    std::string id = item && item->Get("id") ? *item->Get("id") : "velin-cover";
    std::string added = std::string("<item xmlns=\"") + kOpf + "\" id=\"" + xml::Escape(Widen(id)) + "\" href=\"" + kCover +
                        "\" media-type=\"image/jpeg\"" + (v3 ? " properties=\"cover-image\"" : "") + "/>";
    std::vector<xml::Edit> edits;
    if (item) {
        edits.push_back({item->begin, item->end, added});
    } else {
        edits.push_back(Append(d, Element(d, "manifest"), added));
        for (const auto& n : d.nodes)
            if (n.Is("meta") && n.Get("name") && *n.Get("name") == "cover")
                edits.push_back({n.begin, n.end, ""});
        edits.push_back(Append(d, Element(d, "metadata"),
                               std::string("<meta xmlns=\"") + kOpf + "\" name=\"cover\" content=\"" + id + "\"/>"));
    }
    return {xml::Splice(d.source, edits), Resolve(opfPath, kCover), EncodeJpeg(image)};
}

} // namespace

std::string Resolve(const std::string& opfPath, const std::string& href) {
    std::string clean;
    for (size_t i = 0; i < href.size() && href[i] != '#'; ++i) {
        if (href[i] == '%' && i + 2 < href.size() && isxdigit(uint8_t(href[i + 1])) && isxdigit(uint8_t(href[i + 2]))) {
            clean += char(strtol(href.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else {
            clean += href[i];
        }
    }
    std::vector<std::string> parts;
    auto walk = [&](const std::string& path) {
        for (size_t a = 0; a <= path.size();) {
            size_t b = std::min(path.find('/', a), path.size());
            std::string part = path.substr(a, b - a);
            if (part == "..") {
                if (!parts.empty())
                    parts.pop_back();
            } else if (!part.empty() && part != ".") {
                parts.push_back(part);
            }
            a = b + 1;
        }
    };
    walk(opfPath);
    if (!parts.empty())
        parts.pop_back();
    walk(clean);
    std::string out;
    for (const auto& p : parts)
        out += (out.empty() ? "" : "/") + p;
    return out;
}

std::string EditOpf(const std::string& opf, const Meta& meta) {
    auto d = xml::Parse(opf);
    Meta old = ReadMeta(d);
    int metadata = Element(d, "metadata");
    std::vector<xml::Edit> edits;
    std::string added;
    std::vector<std::string> stale; // précisions EPUB 3 (nom de tri, rôle) devenues fausses

    auto id = [&](int i) { return d.nodes[size_t(i)].Get("id"); };
    auto build = [&](const char* name, const std::string* ident, const std::wstring& value) {
        return std::string("<dc:") + name + " xmlns:dc=\"" + std::string(kDc) + "\"" +
               (ident ? " id=\"" + xml::Escape(Widen(*ident)) + "\"" : "") + ">" + xml::Escape(value) + "</dc:" + name + ">";
    };
    auto set = [&](const char* name, const std::vector<int>& nodes, const std::wstring& value) {
        if (nodes.empty()) {
            if (!value.empty())
                added += build(name, nullptr, value);
            return;
        }
        for (size_t k = 0; k < nodes.size(); ++k) {
            const auto& n = d.nodes[size_t(nodes[k])];
            edits.push_back({n.begin, n.end, k || value.empty() ? "" : build(name, id(nodes[k]), value)});
            if (id(nodes[k]))
                stale.push_back(*id(nodes[k]));
        }
    };

    if (meta.title != old.title) {
        auto titles = Dc(d, "title");
        titles.resize(std::min<size_t>(titles.size(), 1));
        set("title", titles, meta.title);
    }
    if (meta.author != old.author)
        set("creator", Authors(d), meta.author);
    if (meta.isbn != old.isbn) {
        int node = IsbnNode(d);
        auto* unique = d.nodes[size_t(Element(d, "package"))].Get("unique-identifier");
        bool isUnique = node >= 0 && unique && id(node) && *id(node) == *unique;
        if (!meta.isbn.empty())
            set("identifier", node >= 0 ? std::vector{node} : std::vector<int>{}, L"urn:isbn:" + meta.isbn);
        else if (isUnique) // obligatoire : on le garde, mais ce n'est plus un ISBN
            edits.push_back({d.nodes[size_t(node)].begin, d.nodes[size_t(node)].end,
                             build("identifier", id(node), L"velin:" + old.isbn)});
        else
            set("identifier", {node}, L"");
    }
    for (int i = metadata + 1; i <= d.nodes[size_t(metadata)].last; ++i) {
        const auto& n = d.nodes[size_t(i)];
        auto* refines = n.Get("refines");
        auto* property = n.Get("property");
        if (!n.Is("meta") || !refines || (property && *property == "title-type"))
            continue;
        std::string target = refines->starts_with('#') ? refines->substr(1) : *refines;
        if (std::find(stale.begin(), stale.end(), target) != stale.end())
            edits.push_back({n.begin, n.end, ""});
    }
    if (!added.empty())
        edits.push_back(Append(d, metadata, added));
    return xml::Splice(d.source, edits);
}

Index ReadIndex(const ZipReader& zip) {
    auto opf = Load(zip);
    auto d = xml::Parse(opf.text);
    Index out;
    out.meta = ReadMeta(d);
    auto path = [&](const Node& n) { return n.Get("href") ? Resolve(opf.path, *n.Get("href")) : std::string(); };
    if (int i = CoverItem(d); i >= 0)
        out.cover = path(d.nodes[size_t(i)]);
    std::map<std::string, const Node*> items;
    for (const auto& n : d.nodes) {
        if (!n.Is("item") || !n.Get("id"))
            continue;
        items[*n.Get("id")] = &n;
        if (auto* type = n.Get("media-type"); type && *type == "text/css")
            out.styles.push_back(path(n));
    }
    for (const auto& n : d.nodes)
        if (n.Is("itemref") && n.Get("idref"))
            if (auto it = items.find(*n.Get("idref")); it != items.end()) {
                auto* p = it->second->Get("properties");
                if (!p || (" " + *p + " ").find(" nav ") == p->npos) // la table des matières est refaite
                    out.pages.push_back(path(*it->second));
            }
    return out;
}

Inspected Inspect(const std::wstring& path) {
    ZipReader zip(path);
    if (HasDrm(zip))
        throw Error{L"Livre protégé par DRM, import impossible"};
    auto opf = Load(zip);
    auto d = xml::Parse(opf.text);
    Inspected out{ReadMeta(d), {}};
    if (int i = CoverItem(d); i >= 0 && d.nodes[size_t(i)].Get("href")) {
        int entry = zip.Find(Resolve(opf.path, *d.nodes[size_t(i)].Get("href")));
        try {
            if (entry >= 0)
                out.cover = zip.Read(entry);
        } catch (const Error&) { // une couverture illisible n'empêche pas l'import
        }
    }
    return out;
}

void Update(const std::wstring& path, const Meta& meta, const Image* cover) {
    auto opf = Load(ZipReader(path));
    std::string text = EditOpf(opf.text, meta);
    std::map<std::string, std::string> changes;
    if (cover) {
        auto edit = EditCover(opf.path, text, *cover);
        if (edit.data.empty())
            throw Error{L"Image illisible"};
        text = edit.opf;
        changes[edit.path] = edit.data;
    }
    if (text == opf.text && changes.empty())
        return;
    xml::Parse(text); // jamais une fiche mal formée dans le livre
    changes[opf.path] = text;
    RewriteZip(path, std::move(changes));
}

} // namespace epub
} // namespace velin
