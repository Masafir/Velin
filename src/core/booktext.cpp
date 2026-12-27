#include "core/booktext.h"

#include <algorithm>
#include <map>

#include "core/xml.h"

namespace velin {
namespace {

// Entités HTML que le XML ne connaît pas. Les 96 premières suivent l'ordre du Latin-1, à partir de U+00A0.
constexpr const char* kLatin[] = {
    "nbsp",   "iexcl",  "cent",   "pound",  "curren", "yen",    "brvbar", "sect",   "uml",    "copy",   "ordf",   "laquo",
    "not",    "shy",    "reg",    "macr",   "deg",    "plusmn", "sup2",   "sup3",   "acute",  "micro",  "para",   "middot",
    "cedil",  "sup1",   "ordm",   "raquo",  "frac14", "frac12", "frac34", "iquest", "Agrave", "Aacute", "Acirc",  "Atilde",
    "Auml",   "Aring",  "AElig",  "Ccedil", "Egrave", "Eacute", "Ecirc",  "Euml",   "Igrave", "Iacute", "Icirc",  "Iuml",
    "ETH",    "Ntilde", "Ograve", "Oacute", "Ocirc",  "Otilde", "Ouml",   "times",  "Oslash", "Ugrave", "Uacute", "Ucirc",
    "Uuml",   "Yacute", "THORN",  "szlig",  "agrave", "aacute", "acirc",  "atilde", "auml",   "aring",  "aelig",  "ccedil",
    "egrave", "eacute", "ecirc",  "euml",   "igrave", "iacute", "icirc",  "iuml",   "eth",    "ntilde", "ograve", "oacute",
    "ocirc",  "otilde", "ouml",   "divide", "oslash", "ugrave", "uacute", "ucirc",  "uuml",   "yacute", "thorn",  "yuml"};
constexpr std::pair<const char*, int> kOther[] = {
    {"OElig", 0x152},   {"oelig", 0x153},   {"Yuml", 0x178},    {"ensp", 0x2002},   {"emsp", 0x2003},   {"thinsp", 0x2009},
    {"zwnj", 0x200C},   {"zwj", 0x200D},    {"ndash", 0x2013},  {"mdash", 0x2014},  {"lsquo", 0x2018},  {"rsquo", 0x2019},
    {"sbquo", 0x201A},  {"ldquo", 0x201C},  {"rdquo", 0x201D},  {"bdquo", 0x201E},  {"dagger", 0x2020}, {"Dagger", 0x2021},
    {"bull", 0x2022},   {"hellip", 0x2026}, {"permil", 0x2030}, {"prime", 0x2032},  {"Prime", 0x2033},  {"lsaquo", 0x2039},
    {"rsaquo", 0x203A}, {"euro", 0x20AC},   {"trade", 0x2122},  {"larr", 0x2190},   {"rarr", 0x2192},   {"minus", 0x2212}};

std::string Entities(const std::string& s) {
    static const auto table = [] {
        std::map<std::string, int, std::less<>> t(std::begin(kOther), std::end(kOther));
        for (int i = 0; i < 96; ++i)
            t[kLatin[i]] = 0xA0 + i;
        return t;
    }();
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        size_t semi = s[i] == '&' ? s.find(';', i) : s.npos;
        auto it = semi != s.npos && semi - i < 10 ? table.find(std::string_view(s).substr(i + 1, semi - i - 1)) : table.end();
        if (it == table.end()) {
            out += s[i];
        } else {
            out += "&#" + std::to_string(it->second) + ";";
            i = semi;
        }
    }
    return out;
}

struct Style {
    bool bold = false, italic = false, centered = false, hidden = false;
};

std::string Tight(std::string_view s) { // minuscules, sans espaces au bord
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    std::string out(a == s.npos ? "" : s.substr(a, b - a + 1));
    std::transform(out.begin(), out.end(), out.begin(), [](char c) { return char(tolower(uint8_t(c))); });
    return out;
}

void Apply(std::string_view rules, Style& style) {
    while (!rules.empty()) {
        std::string_view rule = rules.substr(0, rules.find(';'));
        rules.remove_prefix(std::min(rules.size(), rule.size() + 1));
        size_t colon = rule.find(':');
        if (colon == rule.npos)
            continue;
        std::string name = Tight(rule.substr(0, colon)), value = Tight(rule.substr(colon + 1));
        value = Tight(value.substr(0, value.find('!')));
        if (name == "font-style")
            style.italic = value == "italic" || value == "oblique";
        else if (name == "font-weight")
            style.bold = value.starts_with("bold") || atoi(value.c_str()) >= 600;
        else if (name == "text-align")
            style.centered = value == "center";
        else if (name == "display")
            style.hidden = value == "none";
    }
}

// Seuls les sélecteurs simples comptent (« em », « .italique », « p.centre ») : assez pour garder l'italique et le centrage.
using Sheet = std::map<std::string, std::string>;
Sheet ReadCss(std::string css) {
    for (size_t a; (a = css.find("/*")) != css.npos;)
        css.erase(a, std::min(css.find("*/", a + 2), css.size() - 2) + 2 - a);
    Sheet sheet;
    for (size_t p = 0; p < css.size();) {
        size_t open = css.find_first_of("{}", p);
        if (open == css.npos)
            break;
        std::string head = css.substr(p, open - p);
        head = Tight(head.substr(head.rfind(';') + 1)); // « @import …; »
        if (css[open] == '}' || head.starts_with("@media")) {
            p = open + 1;
            continue;
        }
        size_t close = std::min(css.find('}', open), css.size());
        for (size_t a = 0; a <= head.size() && !head.starts_with('@');) {
            size_t b = std::min(head.find(',', a), head.size());
            std::string one = Tight(std::string_view(head).substr(a, b - a));
            if (!one.empty() && one.find_first_of(" >+~:[#*") == one.npos)
                sheet[one] += ";" + css.substr(open + 1, close - open - 1);
            a = b + 1;
        }
        p = close + 1;
    }
    return sheet;
}

bool OneOf(const std::string& s, std::initializer_list<const char*> list) {
    return std::any_of(list.begin(), list.end(), [&](const char* x) { return s == x; });
}

class Walker {
public:
    Walker(const xml::Document& doc, const Sheet& sheet, std::string path) : doc_(doc), sheet_(sheet), path_(std::move(path)) {}

    void Children(int node, Style style) {
        for (int i = node + 1; i <= doc_.nodes[size_t(node)].last; i = doc_.nodes[size_t(i)].last + 1)
            Visit(i, style);
    }
    void Flush() {
        auto blank = [](wchar_t c) { return c == L' ' || c == L'\n'; };
        auto& spans = now_.spans;
        while (!spans.empty()) {
            auto& t = spans.back().text;
            while (!t.empty() && blank(t.back()))
                t.pop_back();
            if (!t.empty())
                break;
            spans.pop_back();
        }
        if (!Trim(Plain(spans)).empty())
            out.push_back(std::move(now_));
        now_ = {};
        space_ = true;
    }
    Section out;

private:
    void Visit(int i, Style style) {
        const auto& n = doc_.nodes[size_t(i)];
        if (n.name.empty()) {
            Text(Widen(n.text), style);
            return;
        }
        const std::string tag = Tight(n.name);
        if (OneOf(tag, {"head", "script", "style", "title", "rt", "rp"}))
            return;
        if (OneOf(tag, {"b", "strong"}))
            style.bold = true;
        if (OneOf(tag, {"i", "em", "cite", "dfn"}))
            style.italic = true;
        const bool heading = tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6';
        if (heading || tag == "center")
            style.centered = true;
        auto apply = [&](const std::string& key) {
            if (auto it = sheet_.find(key); it != sheet_.end())
                Apply(it->second, style);
        };
        apply(tag);
        if (auto* names = n.Get("class")) {
            for (size_t a = 0; a < names->size();) {
                size_t b = std::min(names->find_first_of(" \t\r\n", a), names->size());
                std::string name = Tight(std::string_view(*names).substr(a, b - a));
                if (!name.empty()) {
                    apply("." + name);
                    apply(tag + "." + name);
                }
                a = b + 1;
            }
        }
        if (auto* own = n.Get("style"))
            Apply(*own, style);
        if (auto* align = n.Get("align"))
            style.centered = Tight(*align) == "center";
        if (style.hidden)
            return;
        if (tag == "br") {
            if (!now_.spans.empty())
                Append(L"\n", style);
            space_ = true;
            return;
        }
        if (tag == "img" || tag == "image") {
            auto* source = n.Get(tag == "img" ? "src" : "href");
            if (source && !source->starts_with("data:")) {
                Piece current = now_; // une image au milieu d'une phrase la coupe en deux
                Flush();
                Piece p;
                p.kind = Piece::Kind::Picture;
                p.image = epub::Resolve(path_, *source);
                out.push_back(std::move(p));
                now_.kind = current.kind;
                now_.level = current.level;
                now_.centered = current.centered;
            }
            return;
        }
        const bool block = heading || OneOf(tag, {"p", "div", "li", "ul", "ol", "dl", "dt", "dd", "blockquote", "section", "article",
                                                  "aside", "header", "footer", "nav", "figure", "figcaption", "table", "tr", "pre",
                                                  "hr", "center", "body", "main", "address"});
        if (block) {
            Flush();
            now_.kind = heading ? Piece::Kind::Heading : Piece::Kind::Paragraph;
            now_.level = heading ? tag[1] - '0' : 0;
            now_.centered = style.centered;
            if (tag == "li")
                Text(L"• ", style);
        }
        Children(i, style);
        if (OneOf(tag, {"td", "th"}))
            Text(L" ", style);
        if (block)
            Flush();
    }
    void Append(std::wstring_view text, const Style& style) {
        if (now_.spans.empty()) // texte posé directement dans un bloc
            now_.centered = style.centered;
        Span s{std::wstring(text), style.bold, style.italic};
        if (!now_.spans.empty() && now_.spans.back().SameStyle(s))
            now_.spans.back().text += s.text;
        else
            now_.spans.push_back(std::move(s));
    }
    void Text(const std::wstring& text, const Style& style) {
        std::wstring clean;
        for (wchar_t c : text) {
            const bool space = c == L' ' || (c >= 9 && c <= 13); // les insécables restent
            if ((space && space_) || (c < 32 && !space) || c == 0xFFFC || c == 0xFEFF)
                continue;
            clean += space ? L' ' : c;
            space_ = space;
        }
        if (!clean.empty())
            Append(clean, style);
    }

    const xml::Document& doc_;
    const Sheet& sheet_;
    std::string path_;
    Piece now_;
    bool space_ = true;
};

// Dernier recours pour une page mal formée : le texte sans mise en forme.
Section Strip(const std::string& s) {
    Section out;
    std::string text;
    auto flush = [&] {
        std::string safe;
        for (char c : text)
            safe += c == '<' ? ' ' : c;
        try {
            auto doc = xml::Parse("<p>" + safe + "</p>");
            if (auto t = Squeeze(Widen(doc.Text(0))); !t.empty()) {
                Piece p;
                p.spans.push_back({t});
                out.push_back(std::move(p));
            }
        } catch (const Error&) {
        }
        text.clear();
    };
    size_t p = Tight(s).size() ? s.find("<body") : s.npos;
    for (p = p == s.npos ? 0 : p; p < s.size();) {
        if (s[p] != '<') {
            text += s[p++];
            continue;
        }
        size_t e = std::min(s.find('>', p), s.size() - 1);
        std::string tag = Tight(std::string_view(s).substr(p + 1, e - p - 1));
        tag.erase(0, tag.starts_with('/'));
        tag.resize(std::min(tag.find_first_of(" \t\r\n/"), tag.size()));
        if (tag == "br" || tag == "p" || tag == "div" || tag == "li" || (tag.size() == 2 && tag[0] == 'h'))
            flush();
        p = e + 1;
        if (tag == "script" || tag == "style")
            p = std::min(s.find("</", p), s.size());
    }
    flush();
    return out;
}

} // namespace

std::wstring Piece::Text() const {
    std::wstring out;
    for (const auto& s : spans)
        out += s.text;
    return out;
}

Section ReadXhtml(std::string source, const std::string& path, const std::string& css) {
    source = Entities(source);
    try {
        auto doc = xml::Parse(source);
        auto sheet = ReadCss(css);
        Walker w(doc, sheet, path);
        int body = doc.Find("body");
        w.Children(body < 0 ? 0 : body, {});
        w.Flush();
        return std::move(w.out);
    } catch (const Error&) {
        return Strip(source);
    }
}

BookText ReadBook(const ZipReader& zip) {
    auto index = epub::ReadIndex(zip);
    BookText book;
    book.meta = index.meta;
    book.cover = zip.Find(index.cover) >= 0 ? index.cover : "";
    std::string css;
    for (const auto& path : index.styles)
        if (int i = zip.Find(path); i >= 0)
            css += zip.Read(i) + "\n";
    for (const auto& path : index.pages) {
        int i = zip.Find(path);
        if (i < 0)
            continue;
        auto section = ReadXhtml(zip.Read(i), path, css);
        // La page de couverture ferait double emploi avec l'image de couverture.
        if (book.sections.empty() && section.size() == 1 && !book.cover.empty() && section[0].image == book.cover)
            continue;
        if (!section.empty())
            book.sections.push_back(std::move(section));
    }
    if (book.sections.empty() && book.cover.empty())
        throw Error{L"Livre sans contenu lisible"};
    return book;
}

} // namespace velin
