#include "core/xml.h"

#include <algorithm>

#include "core/util.h"

namespace velin::xml {
namespace {

[[noreturn]] void Bad() {
    throw Error{L"Fiche du livre illisible"};
}

bool Space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

void AppendCode(std::string& out, unsigned long code) {
    if (code == 0 || code > 0x10FFFF || (code >= 0xD800 && code < 0xE000))
        return;
    if (code < 0x80) {
        out += char(code);
    } else if (code < 0x800) {
        out += char(0xC0 | (code >> 6));
        out += char(0x80 | (code & 63));
    } else if (code < 0x10000) {
        out += char(0xE0 | (code >> 12));
        out += char(0x80 | ((code >> 6) & 63));
        out += char(0x80 | (code & 63));
    } else {
        out += char(0xF0 | (code >> 18));
        out += char(0x80 | ((code >> 12) & 63));
        out += char(0x80 | ((code >> 6) & 63));
        out += char(0x80 | (code & 63));
    }
}

std::string Decode(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        size_t semi = s[i] == '&' ? s.find(';', i) : std::string_view::npos;
        if (semi == std::string_view::npos || semi - i > 12) {
            out += s[i];
            continue;
        }
        std::string name(s.substr(i + 1, semi - i - 1));
        if (name == "amp")
            out += '&';
        else if (name == "lt")
            out += '<';
        else if (name == "gt")
            out += '>';
        else if (name == "quot")
            out += '"';
        else if (name == "apos")
            out += '\'';
        else if (name.size() > 2 && name[0] == '#' && (name[1] == 'x' || name[1] == 'X'))
            AppendCode(out, strtoul(name.c_str() + 2, nullptr, 16));
        else if (name.size() > 1 && name[0] == '#')
            AppendCode(out, strtoul(name.c_str() + 1, nullptr, 10));
        else
            out += "&" + name + ";";
        i = semi;
    }
    return out;
}

std::string ToUtf8(std::string s) {
    auto b = [&](size_t i) { return i < s.size() ? uint8_t(s[i]) : 0; };
    if (b(0) == 0xEF && b(1) == 0xBB && b(2) == 0xBF)
        return s.substr(3);
    bool le = b(0) == 0xFF && b(1) == 0xFE, be = b(0) == 0xFE && b(1) == 0xFF;
    if (le || be) {
        std::wstring w;
        for (size_t i = 2; i + 1 < s.size(); i += 2)
            w += wchar_t(le ? b(i) | (b(i + 1) << 8) : (b(i) << 8) | b(i + 1));
        s = Narrow(w);
    } else {
        std::string head = s.substr(0, 100);
        std::transform(head.begin(), head.end(), head.begin(), [](char c) { return char(tolower(uint8_t(c))); });
        if (!s.starts_with("<?xml") || (head.find("iso-8859-1") == std::string::npos && head.find("windows-1252") == std::string::npos))
            return s;
        std::wstring w(s.size(), L'\0');
        MultiByteToWideChar(1252, 0, s.data(), int(s.size()), w.data(), int(w.size()));
        s = Narrow(w);
    }
    // La déclaration doit suivre le nouvel encodage.
    if (size_t stop = s.find("?>"); s.starts_with("<?xml") && stop != std::string::npos)
        s.replace(0, stop, "<?xml version=\"1.0\" encoding=\"UTF-8\"");
    return s;
}

} // namespace

const std::string* Node::Get(std::string_view attr) const {
    for (const auto& a : attrs)
        if (a.name == attr)
            return &a.value;
    return nullptr;
}

int Document::Find(std::string_view name) const {
    for (size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].name == name)
            return int(i);
    return -1;
}

std::string Document::Text(int node) const {
    std::string out;
    for (int i = node; i <= nodes[size_t(node)].last; ++i)
        out += nodes[size_t(i)].text;
    return out;
}

Document Parse(std::string source) {
    Document doc;
    doc.source = ToUtf8(std::move(source));
    const std::string& s = doc.source;
    std::vector<int> open;                                                // éléments ouverts
    std::vector<std::pair<int, std::pair<std::string, std::string>>> decl; // déclarations d'espaces de noms
    std::vector<std::string> tags;                                        // noms complets, pour vérifier les fermetures

    auto addText = [&](std::string text, size_t a, size_t b) {
        if (open.empty() || text.empty())
            return;
        Node n;
        n.text = std::move(text);
        n.parent = open.back();
        n.last = int(doc.nodes.size());
        n.begin = a;
        n.end = b;
        doc.nodes.push_back(std::move(n));
    };
    auto close = [&](size_t end) {
        int i = open.back();
        doc.nodes[size_t(i)].end = end;
        doc.nodes[size_t(i)].last = int(doc.nodes.size()) - 1;
        open.pop_back();
        tags.pop_back();
        while (!decl.empty() && decl.back().first == i)
            decl.pop_back();
    };
    auto skip = [&](size_t from, std::string_view until) {
        size_t e = s.find(until, from);
        if (e == std::string::npos)
            Bad();
        return e + until.size();
    };

    for (size_t p = 0; p < s.size();) {
        if (s[p] != '<') {
            size_t e = std::min(s.find('<', p), s.size());
            addText(Decode(std::string_view(s).substr(p, e - p)), p, e);
            p = e;
            continue;
        }
        std::string_view rest = std::string_view(s).substr(p);
        if (rest.starts_with("<!--")) {
            p = skip(p + 4, "-->");
        } else if (rest.starts_with("<![CDATA[")) {
            size_t e = skip(p + 9, "]]>");
            addText(s.substr(p + 9, e - p - 12), p, e);
            p = e;
        } else if (rest.starts_with("<?")) {
            p = skip(p + 2, "?>");
        } else if (rest.starts_with("<!")) { // DOCTYPE, avec ou sans déclarations internes
            size_t gt = skip(p, ">"), br = s.find('[', p);
            p = br < gt ? skip(skip(br, "]"), ">") : gt;
        } else if (rest.starts_with("</")) {
            size_t e = skip(p, ">");
            std::string name = s.substr(p + 2, e - p - 3);
            while (!name.empty() && Space(name.back()))
                name.pop_back();
            if (open.empty() || tags.back() != name)
                Bad();
            doc.nodes[size_t(open.back())].innerEnd = p;
            close(e);
            p = e;
        } else {
            if (open.size() > 200)
                Bad();
            Node n;
            n.begin = p;
            n.parent = open.empty() ? -1 : open.back();
            int index = int(doc.nodes.size());
            size_t q = p + 1;
            auto name = [&] {
                size_t a = q;
                while (q < s.size() && !Space(s[q]) && s[q] != '=' && s[q] != '>' && s[q] != '/' && s[q] != '<')
                    ++q;
                if (q == a)
                    Bad();
                return s.substr(a, q - a);
            };
            auto blank = [&] {
                while (q < s.size() && Space(s[q]))
                    ++q;
                if (q >= s.size())
                    Bad();
            };
            std::string full = name();
            bool self = false;
            for (;;) {
                blank();
                if (s[q] == '>') {
                    ++q;
                    break;
                }
                if (s[q] == '/') {
                    if (q + 1 >= s.size() || s[q + 1] != '>')
                        Bad();
                    q += 2;
                    self = true;
                    break;
                }
                std::string key = name();
                blank();
                if (s[q] != '=')
                    Bad();
                ++q;
                blank();
                char quote = s[q];
                if (quote != '"' && quote != '\'')
                    Bad();
                size_t e = s.find(quote, q + 1);
                if (e == std::string::npos)
                    Bad();
                std::string value = Decode(std::string_view(s).substr(q + 1, e - q - 1));
                q = e + 1;
                if (key == "xmlns")
                    decl.push_back({index, {"", value}});
                else if (key.starts_with("xmlns:"))
                    decl.push_back({index, {key.substr(6), value}});
                else
                    n.attrs.push_back({key.substr(key.find(':') + 1), std::move(value)});
            }
            size_t colon = full.find(':');
            std::string prefix = colon == std::string::npos ? "" : full.substr(0, colon);
            n.name = full.substr(colon + 1);
            for (auto it = decl.rbegin(); it != decl.rend(); ++it)
                if (it->second.first == prefix) {
                    n.ns = it->second.second;
                    break;
                }
            doc.nodes.push_back(std::move(n));
            open.push_back(index);
            tags.push_back(full);
            if (self)
                close(q);
            p = q;
        }
    }
    if (!open.empty() || doc.nodes.empty())
        Bad();
    return doc;
}

std::string Escape(std::wstring_view text) {
    std::string out;
    for (char c : Narrow(text)) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default:
            // Certains PDF ont des caractères de contrôle dans leur titre : l'EPUB serait illisible.
            if (uint8_t(c) >= 32 || c == '\t' || c == '\n')
                out += c;
        }
    }
    return out;
}

std::string Splice(const std::string& source, std::vector<Edit> edits) {
    std::stable_sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.begin < b.begin; });
    std::string out;
    size_t at = 0;
    for (const auto& e : edits) {
        if (e.begin < at)
            continue; // déjà compris dans un remplacement plus large
        out.append(source, at, e.begin - at);
        out += e.text;
        at = e.end;
    }
    out.append(source, at);
    return out;
}

} // namespace velin::xml
