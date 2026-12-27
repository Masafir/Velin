// Extraction du texte d'une page : interprète le flux de contenu et les encodages de polices.
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <unordered_map>

#include "core/pdfbook.h"

namespace velin {
namespace {

using pdf::Obj;
using pdf::T;

struct Matrix {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    Matrix operator*(const Matrix& o) const { // applique this, puis o
        return {a * o.a + b * o.c, a * o.b + b * o.d, c * o.a + d * o.c, c * o.b + d * o.d,
                e * o.a + f * o.c + o.e, e * o.b + f * o.d + o.f};
    }
};

// Jetons d'un flux de contenu ou d'une table CMap : un opérande, ou un opérateur.
class Lexer {
public:
    explicit Lexer(std::string_view s) : s_(s), p_(s) {}
    // false à la fin. `op` est vide si `value` est rempli.
    bool Next(Obj& value, std::string& op) {
        op.clear();
        p_.SkipSpace();
        if (p_.Eof())
            return false;
        size_t at = p_.Pos();
        if (p_.Parse(value))
            return true;
        p_.Seek(at);
        size_t e = at;
        while (e < s_.size() && !pdf::IsWhite(s_[e]) && !pdf::IsDelim(s_[e]))
            ++e;
        if (e == at) // délimiteur isolé
            ++e;
        op = s_.substr(at, e - at);
        p_.Seek(e);
        return true;
    }
    void SkipInlineImage() {
        for (size_t p = p_.Pos(); (p = s_.find("EI", p)) != std::string_view::npos; p += 2)
            if (p > 0 && pdf::IsWhite(s_[p - 1]) && (p + 2 >= s_.size() || pdf::IsWhite(s_[p + 2]))) {
                p_.Seek(p + 2);
                return;
            }
        p_.Seek(s_.size());
    }

private:
    std::string_view s_;
    pdf::Parser p_;
};

std::wstring Utf16(std::string_view s) {
    std::wstring w;
    for (size_t i = 0; i + 1 < s.size(); i += 2)
        w += wchar_t((uint8_t(s[i]) << 8) | uint8_t(s[i + 1]));
    return w;
}

uint32_t Code(std::string_view s) {
    uint32_t v = 0;
    for (char c : s)
        v = (v << 8) | uint8_t(c);
    return v;
}

struct CMap {
    std::unordered_map<uint32_t, std::wstring> unicode;
    std::unordered_map<uint32_t, uint32_t> cid;
    struct Space {
        size_t bytes;
        uint32_t low, high;
    };
    std::vector<Space> spaces;

    void Parse(const std::string& data) {
        Lexer lex(data);
        Obj v;
        std::string op;
        std::vector<Obj> args;
        while (lex.Next(v, op)) {
            if (op.empty()) {
                args.push_back(std::move(v));
                continue;
            }
            size_t n = args.size();
            if (op == "endcodespacerange") {
                for (size_t i = 0; i + 1 < n; i += 2)
                    if (!args[i].s.empty())
                        spaces.push_back({args[i].s.size(), Code(args[i].s), Code(args[i + 1].s)});
            } else if (op == "endbfchar") {
                for (size_t i = 0; i + 1 < n; i += 2)
                    unicode[Code(args[i].s)] = Utf16(args[i + 1].s);
            } else if (op == "endbfrange") {
                for (size_t i = 0; i + 2 < n; i += 3) {
                    uint32_t low = Code(args[i].s), high = std::min(Code(args[i + 1].s), low + 0xFFFF);
                    std::wstring base = Utf16(args[i + 2].s);
                    for (uint32_t c = low; c <= high; ++c) {
                        if (args[i + 2].t == T::Array) {
                            if (c - low < args[i + 2].a.size())
                                unicode[c] = Utf16(args[i + 2].a[c - low].s);
                        } else if (!base.empty()) {
                            unicode[c] = base;
                            ++base.back();
                        }
                    }
                }
            } else if (op == "endcidrange") {
                for (size_t i = 0; i + 2 < n; i += 3) {
                    uint32_t low = Code(args[i].s), high = std::min(Code(args[i + 1].s), low + 0xFFFF);
                    for (uint32_t c = low; c <= high; ++c)
                        cid[c] = uint32_t(args[i + 2].Num()) + c - low;
                }
            } else if (op == "endcidchar") {
                for (size_t i = 0; i + 1 < n; i += 2)
                    cid[Code(args[i].s)] = uint32_t(args[i + 1].Num());
            }
            args.clear();
        }
    }
};

std::array<wchar_t, 256> CodePage(UINT page) {
    std::array<wchar_t, 256> t{};
    for (int i = 32; i < 256; ++i) {
        char c = char(i);
        MultiByteToWideChar(page, 0, &c, 1, &t[size_t(i)], 1);
    }
    return t;
}

const std::array<wchar_t, 256>& Standard() {
    static const auto table = [] {
        auto t = CodePage(20127);
        for (size_t i = 127; i < 256; ++i)
            t[i] = 0;
        t[0x27] = 0x2019;
        t[0x60] = 0x2018;
        const std::pair<int, const wchar_t*> runs[] = {
            {0xA1, L"¡¢£⁄¥ƒ§¤'“«‹›\uFB01\uFB02"}, {0xB1, L"–†‡·"}, {0xB6, L"¶•‚„”»…‰"}, {0xBF, L"¿"},
            {0xC1, L"`´ˆ˜¯˘˙¨"}, {0xCA, L"˚¸"}, {0xCD, L"˝˛ˇ—"}, {0xE1, L"Æ"}, {0xE3, L"ª"},
            {0xE8, L"ŁØŒº"}, {0xF1, L"æ"}, {0xF5, L"ı"}, {0xF8, L"łøœß"}};
        for (auto [at, text] : runs)
            for (size_t i = 0; text[i]; ++i)
                t[size_t(at) + i] = text[i];
        return t;
    }();
    return table;
}

// Nom de glyphe Adobe vers Unicode ; vide si inconnu.
std::wstring GlyphName(std::string name) {
    if (name.empty() || name[0] == '.')
        return {};
    if (size_t dot = name.find('.'); dot != std::string::npos)
        name.resize(dot); // variantes : « a.sc », « one.oldstyle »
    if (size_t under = name.find('_'); under != std::string::npos && under + 1 < name.size())
        return GlyphName(name.substr(0, under)) + GlyphName(name.substr(under + 1));
    if (name.size() == 1)
        return std::wstring(1, wchar_t(uint8_t(name[0])));
    static const std::unordered_map<std::string_view, const wchar_t*> names = {
        {"space", L" "}, {"exclam", L"!"}, {"quotedbl", L"\""}, {"numbersign", L"#"}, {"dollar", L"$"},
        {"percent", L"%"}, {"ampersand", L"&"}, {"quotesingle", L"'"}, {"parenleft", L"("}, {"parenright", L")"},
        {"asterisk", L"*"}, {"plus", L"+"}, {"comma", L","}, {"hyphen", L"-"}, {"period", L"."}, {"slash", L"/"},
        {"zero", L"0"}, {"one", L"1"}, {"two", L"2"}, {"three", L"3"}, {"four", L"4"}, {"five", L"5"}, {"six", L"6"},
        {"seven", L"7"}, {"eight", L"8"}, {"nine", L"9"}, {"colon", L":"}, {"semicolon", L";"}, {"less", L"<"},
        {"equal", L"="}, {"greater", L">"}, {"question", L"?"}, {"at", L"@"}, {"bracketleft", L"["},
        {"backslash", L"\\"}, {"bracketright", L"]"}, {"asciicircum", L"^"}, {"underscore", L"_"}, {"grave", L"`"},
        {"braceleft", L"{"}, {"bar", L"|"}, {"braceright", L"}"}, {"asciitilde", L"~"}, {"quoteright", L"’"},
        {"quoteleft", L"‘"}, {"quotedblleft", L"“"}, {"quotedblright", L"”"}, {"quotesinglbase", L"‚"},
        {"quotedblbase", L"„"}, {"guillemotleft", L"«"}, {"guillemotright", L"»"}, {"guillemetleft", L"«"},
        {"guillemetright", L"»"}, {"guilsinglleft", L"‹"}, {"guilsinglright", L"›"}, {"endash", L"–"},
        {"emdash", L"—"}, {"ellipsis", L"…"}, {"bullet", L"•"}, {"periodcentered", L"·"}, {"middot", L"·"},
        {"exclamdown", L"¡"}, {"questiondown", L"¿"}, {"cent", L"¢"}, {"sterling", L"£"}, {"yen", L"¥"},
        {"Euro", L"€"}, {"currency", L"¤"}, {"florin", L"ƒ"}, {"section", L"§"}, {"paragraph", L"¶"},
        {"dagger", L"†"}, {"daggerdbl", L"‡"}, {"copyright", L"©"}, {"registered", L"®"}, {"trademark", L"™"},
        {"degree", L"°"}, {"ordfeminine", L"ª"}, {"ordmasculine", L"º"}, {"plusminus", L"±"}, {"multiply", L"×"},
        {"divide", L"÷"}, {"minus", L"−"}, {"fraction", L"⁄"}, {"onehalf", L"½"}, {"onequarter", L"¼"},
        {"threequarters", L"¾"}, {"onesuperior", L"¹"}, {"twosuperior", L"²"}, {"threesuperior", L"³"},
        {"mu", L"µ"}, {"perthousand", L"‰"}, {"brokenbar", L"¦"}, {"logicalnot", L"¬"}, {"macron", L"¯"},
        {"acute", L"´"}, {"cedilla", L"¸"}, {"dieresis", L"¨"}, {"circumflex", L"ˆ"}, {"tilde", L"˜"},
        {"AE", L"Æ"}, {"ae", L"æ"}, {"OE", L"Œ"}, {"oe", L"œ"}, {"germandbls", L"ß"}, {"Oslash", L"Ø"},
        {"oslash", L"ø"}, {"Lslash", L"Ł"}, {"lslash", L"ł"}, {"dotlessi", L"ı"}, {"Eth", L"Ð"}, {"eth", L"ð"},
        {"Thorn", L"Þ"}, {"thorn", L"þ"}, {"ff", L"ff"}, {"fi", L"fi"}, {"fl", L"fl"}, {"ffi", L"ffi"},
        {"ffl", L"ffl"}, {"st", L"st"}, {"nbspace", L"\u00A0"}, {"nonbreakingspace", L"\u00A0"},
        {"sfthyphen", L"\u00AD"}, {"softhyphen", L"\u00AD"}, {"hyphenchar", L"-"}, {"visiblespace", L" "}};
    if (auto it = names.find(name); it != names.end())
        return it->second;
    auto hex = [&](size_t from) -> std::wstring {
        std::string h = name.substr(from);
        if (h.size() < 4 || h.size() > 6 || h.find_first_not_of("0123456789ABCDEFabcdef") != std::string::npos)
            return {};
        unsigned long v = strtoul(h.c_str(), nullptr, 16);
        return v < 0x10000 ? std::wstring(1, wchar_t(v)) : std::wstring{wchar_t(0xD7C0 + (v >> 10)), wchar_t(0xDC00 + (v & 0x3FF))};
    };
    if (name.starts_with("uni"))
        if (auto w = hex(3); !w.empty())
            return w;
    if (name[0] == 'u')
        if (auto w = hex(1); !w.empty())
            return w;
    // Lettre accentuée : « eacute », « Ccedilla »…
    static const std::pair<const char*, int> accents[] = {
        {"grave", 0x300}, {"acute", 0x301}, {"circumflex", 0x302}, {"tilde", 0x303}, {"macron", 0x304},
        {"breve", 0x306}, {"dotaccent", 0x307}, {"dieresis", 0x308}, {"ring", 0x30A}, {"hungarumlaut", 0x30B},
        {"caron", 0x30C}, {"cedilla", 0x327}, {"commaaccent", 0x327}, {"ogonek", 0x328}};
    for (auto [accent, mark] : accents)
        if (name.substr(1) == accent && isalpha(uint8_t(name[0]))) {
            wchar_t in[] = {wchar_t(name[0]), wchar_t(mark)}, out[4];
            int n = NormalizeString(NormalizationC, in, 2, out, 4);
            return n > 0 ? std::wstring(out, size_t(n)) : std::wstring();
        }
    return {};
}

struct Font {
    bool composite = false, bold = false, italic = false;
    double scale = 0.001; // unités de largeur (Type3 : sa propre matrice)
    std::unordered_map<uint32_t, double> widths;
    double defaultWidth = 500;
    CMap toUnicode, encoding;
    std::array<std::wstring, 256> simple;

    size_t CodeLength(std::string_view s) const {
        if (!composite)
            return 1;
        const auto& spaces = encoding.spaces;
        for (size_t n = 1; n <= 4 && n <= s.size(); ++n)
            for (const auto& sp : spaces)
                if (sp.bytes == n) {
                    uint32_t c = Code(s.substr(0, n));
                    if (c >= sp.low && c <= sp.high)
                        return n;
                }
        return std::min<size_t>(spaces.empty() ? 2 : spaces[0].bytes, s.size());
    }
    std::wstring Text(uint32_t code) const {
        if (auto it = toUnicode.unicode.find(code); it != toUnicode.unicode.end())
            return it->second;
        return composite || code > 255 ? std::wstring() : simple[code];
    }
    double Width(uint32_t code) const {
        if (composite)
            if (auto it = encoding.cid.find(code); it != encoding.cid.end())
                code = it->second;
        auto it = widths.find(code);
        return (it != widths.end() ? it->second : defaultWidth) * scale;
    }
};

struct State {
    Matrix ctm;
    std::shared_ptr<Font> font;
    double size = 0, charSpace = 0, wordSpace = 0, stretch = 1, leading = 0, rise = 0;
};

} // namespace

struct PdfTextReader::Impl {
    pdf::File& file;
    std::map<int, std::shared_ptr<Font>> fonts; // par numéro d'objet
    PdfPageContent page;

    // Ligne en cours
    Line line;
    float lastX = 0;
    wchar_t space = 0;
    std::wstring lastText;
    float lastX0 = 0, lastY = 0;
    // /ActualText : remplace le texte des glyphes qu'il encadre
    struct Mark {
        bool actual = false, used = false;
        std::wstring text;
    };
    std::vector<Mark> marks;

    explicit Impl(pdf::File& f) : file(f) {}

    Obj Get(const Obj& dict, std::string_view key) {
        const Obj* o = dict.Get(key);
        return o ? file.Resolve(*o) : Obj();
    }

    std::shared_ptr<Font> LoadFont(const Obj& ref) {
        if (ref.t == T::Ref)
            if (auto it = fonts.find(ref.num); it != fonts.end())
                return it->second;
        auto font = std::make_shared<Font>();
        if (ref.t == T::Ref)
            fonts[ref.num] = font;
        const Obj dict = file.Resolve(ref);
        const Obj subtype = Get(dict, "Subtype");
        font->composite = subtype.IsName("Type0");
        if (Obj tu = Get(dict, "ToUnicode"); tu.t == T::Stream) {
            std::string data;
            if (file.Decode(tu, data))
                font->toUnicode.Parse(data);
        }
        Obj base = dict;
        if (font->composite) {
            Obj kids = Get(dict, "DescendantFonts");
            base = kids.a.empty() ? Obj::Dict() : file.Resolve(kids.a[0]);
            if (Obj enc = Get(dict, "Encoding"); enc.t == T::Stream) {
                std::string data;
                if (file.Decode(enc, data))
                    font->encoding.Parse(data);
            }
            Obj dw = Get(base, "DW");
            font->defaultWidth = dw.IsNum() ? dw.Num() : 1000;
            Obj w = Get(base, "W");
            for (size_t i = 0; i + 1 < w.a.size();) {
                uint32_t first = uint32_t(file.Resolve(w.a[i]).Num());
                Obj next = file.Resolve(w.a[i + 1]);
                if (next.t == T::Array) {
                    for (size_t k = 0; k < next.a.size(); ++k)
                        font->widths[first + uint32_t(k)] = file.Resolve(next.a[k]).Num();
                    i += 2;
                } else if (i + 2 < w.a.size()) {
                    double width = file.Resolve(w.a[i + 2]).Num();
                    for (uint32_t c = first; c <= std::min(uint32_t(next.Num()), first + 0xFFFF); ++c)
                        font->widths[c] = width;
                    i += 3;
                } else {
                    break;
                }
            }
        } else {
            Obj w = Get(dict, "Widths");
            uint32_t first = uint32_t(Get(dict, "FirstChar").Num());
            for (size_t k = 0; k < w.a.size(); ++k)
                font->widths[first + uint32_t(k)] = file.Resolve(w.a[k]).Num();
        }
        const Obj descriptor = Get(base, "FontDescriptor");
        std::string name = Get(base, "BaseFont").s;
        std::transform(name.begin(), name.end(), name.begin(), [](char c) { return char(tolower(uint8_t(c))); });
        auto has = [&](const char* part) { return name.find(part) != std::string::npos; };
        int flags = descriptor.IsDict() ? int(Get(descriptor, "Flags").Num()) : 0;
        font->bold = has("bold") || has("black") || has("heavy") || Get(descriptor, "FontWeight").Num() >= 700;
        font->italic = has("italic") || has("oblique") || (flags & 64);
        if (!font->composite) {
            if (Obj missing = Get(descriptor, "MissingWidth"); missing.IsNum())
                font->defaultWidth = missing.Num();
            if (has("courier"))
                font->defaultWidth = 600;
            if (subtype.IsName("Type3")) {
                Obj m = Get(dict, "FontMatrix");
                if (m.a.size() == 6)
                    font->scale = std::fabs(file.Resolve(m.a[0]).Num());
            }
            LoadEncoding(*font, dict, descriptor, subtype.IsName("TrueType"));
        }
        return font;
    }

    void LoadEncoding(Font& font, const Obj& dict, const Obj& descriptor, bool trueType) {
        Obj enc = Get(dict, "Encoding");
        std::string base = enc.t == T::Name ? enc.s : Get(enc, "BaseEncoding").s;
        const auto table = base == "WinAnsiEncoding" || (base.empty() && trueType) ? CodePage(1252)
                           : base == "MacRomanEncoding"                            ? CodePage(10000)
                                                                                   : Standard();
        for (size_t i = 0; i < 256; ++i)
            if (table[i])
                font.simple[i] = std::wstring(1, table[i]);
        if (base.empty() && !trueType)
            if (Obj program = Get(descriptor, "FontFile"); program.t == T::Stream) {
                // Police Type 1 : son propre encodage est en clair (« dup 12 /fi put »).
                std::string data;
                if (file.Decode(program, data)) {
                    data.resize(std::min(data.size(), data.find("eexec")));
                    for (size_t p = data.find("/Encoding"); (p = data.find("dup ", p)) != std::string::npos; p += 4) {
                        pdf::Parser parser(data, p + 4);
                        long long code;
                        Obj glyph;
                        if (parser.ReadInt(code) && code >= 0 && code < 256 && parser.Parse(glyph) && glyph.t == T::Name)
                            font.simple[size_t(code)] = GlyphName(glyph.s);
                    }
                }
            }
        size_t code = 0;
        for (const auto& o : Get(enc, "Differences").a) {
            Obj v = file.Resolve(o);
            if (v.IsNum())
                code = size_t(std::max(0.0, v.Num()));
            else if (v.t == T::Name && code < 256)
                font.simple[code++] = GlyphName(v.s);
        }
    }

    void EndLine() {
        if (!line.spans.empty() && !Trim(line.Text()).empty()) {
            auto& lines = page.lines;
            bool joined = false;
            if (!lines.empty()) { // morceaux d'une même ligne : appels de note, texte justifié
                Line& last = lines.back();
                if (std::fabs(last.y - line.y) < 0.5f * std::max(last.size, line.size) && line.x0 >= last.x1 - 1 &&
                    line.x0 - last.x1 < 4 * std::max(last.size, line.size)) {
                    if (line.x0 - last.x1 > 0.16f * last.size)
                        last.spans.back().text += L' ';
                    last.x1 = line.x1;
                    if (line.size > last.size) {
                        last.size = line.size;
                        last.y = line.y;
                    }
                    for (auto& s : line.spans)
                        last.spans.push_back(std::move(s));
                    joined = true;
                }
            }
            if (!joined)
                lines.push_back(std::move(line));
        }
        line = Line();
        space = 0;
    }

    void Glyph(std::wstring text, float x0, float x1, float y, float size, const Font& font) {
        if (x1 < -1 || x0 > page.width + 1 || y < -1 || y > page.height + 1)
            return;
        std::wstring clean;
        bool blank = !text.empty();
        for (wchar_t c : text) {
            if (IsSpace(c)) {
                clean += c;
                continue;
            }
            if (c == 0xAD || c == 2 || c == 0xFFFE)
                c = L'-'; // coupure de mot en fin de ligne
            if (c < 32 || c == 0x200B || c == 0xFEFF)
                continue;
            blank = false;
            static const wchar_t* ligatures[] = {L"ff", L"fi", L"fl", L"ffi", L"ffl", L"st", L"st"};
            if (c >= 0xFB00 && c <= 0xFB06)
                clean += ligatures[c - 0xFB00];
            else
                clean += c;
        }
        if (clean.empty())
            return;
        if (blank) {
            if (!line.spans.empty() && (!space || space == L' '))
                space = clean[0] == 0xA0 || clean[0] == 0x202F ? clean[0] : L' ';
            return;
        }
        // Faux gras : le même caractère redessiné presque au même endroit.
        if (clean == lastText && std::fabs(x0 - lastX0) < 0.08f * size && std::fabs(y - lastY) < 0.08f * size)
            return;
        if (!line.spans.empty()) {
            float tall = std::max(line.size, size);
            if (std::fabs(line.y - y) > 0.7f * tall || x0 < lastX - 1.5f * tall || x0 > lastX + 4 * tall)
                EndLine();
        }
        if (line.spans.empty()) {
            line.x0 = x0;
            line.x1 = x1;
            line.y = y;
            line.size = size;
            space = 0;
        } else if (!space && x0 - lastX > 0.16f * size) {
            space = L' ';
        }
        line.x0 = std::min(line.x0, x0);
        line.x1 = std::max(line.x1, x1);
        // La ligne de base est celle des plus grands caractères, pas des appels de note.
        if (size > line.size + 0.1f) {
            line.size = size;
            line.y = y;
        }
        // L'espace garde le style en cours, pour ne pas découper le texte.
        if (space && !line.spans.empty())
            line.spans.back().text += space;
        space = 0;
        if (line.spans.empty() || line.spans.back().bold != font.bold || line.spans.back().italic != font.italic)
            line.spans.push_back({L"", font.bold, font.italic});
        line.spans.back().text += clean;
        for (wchar_t c : clean)
            page.letters += IsCharAlphaNumericW(c) != 0;
        lastX = x1;
        lastText = clean;
        lastX0 = x0;
        lastY = y;
    }

    void Show(std::string_view s, State& st, Matrix& tm) {
        if (!st.font)
            return;
        while (!s.empty()) {
            size_t n = std::max<size_t>(1, st.font->CodeLength(s));
            uint32_t code = Code(s.substr(0, n));
            const bool plainSpace = n == 1 && code == 32;
            s.remove_prefix(n);
            double w = st.font->Width(code);
            Matrix m = Matrix{st.size * st.stretch, 0, 0, st.size, 0, st.rise} * tm * st.ctm;
            std::wstring text = st.font->Text(code);
            double across = std::hypot(m.a, m.b), tall = std::hypot(m.c, m.d);
            // Le texte tourné (filigranes, marges) n'appartient pas à la lecture.
            if (across > 0 && m.a > 0.98 * across && tall > 0.5) {
                Mark* actual = nullptr;
                for (auto& k : marks)
                    if (k.actual)
                        actual = &k;
                if (actual) {
                    text = actual->used ? L"" : actual->text;
                    actual->used = true;
                } else if (text.empty()) {
                    ++page.unknown;
                }
                if (!text.empty())
                    Glyph(std::move(text), float(m.e), float(m.e + w * m.a), float(m.f), float(tall), *st.font);
                else if (actual && !line.spans.empty() && std::fabs(line.y - float(m.f)) < line.size)
                    line.x1 = lastX = std::max(line.x1, float(m.e + w * m.a));
            }
            double tx = (w * st.size + st.charSpace + (plainSpace ? st.wordSpace : 0)) * st.stretch;
            tm = Matrix{1, 0, 0, 1, tx, 0} * tm;
        }
    }

    void Run(const std::string& content, const Obj& resources, State st, int depth) {
        Lexer lex(content);
        std::vector<State> stack;
        std::vector<Obj> args;
        Matrix tm, tlm;
        Obj v;
        std::string op;
        const Obj fontDict = Get(resources, "Font"), xobjects = Get(resources, "XObject");
        auto num = [&](size_t i) { return i < args.size() ? args[i].Num() : 0.0; };
        auto newLine = [&](double x, double y) { tm = tlm = Matrix{1, 0, 0, 1, x, y} * tlm; };
        auto addImage = [&] {
            const auto& m = st.ctm;
            double xs[] = {m.e, m.e + m.a, m.e + m.c, m.e + m.a + m.c}, ys[] = {m.f, m.f + m.b, m.f + m.d, m.f + m.b + m.d};
            auto [x0, x1] = std::minmax_element(xs, xs + 4);
            auto [y0, y1] = std::minmax_element(ys, ys + 4);
            PdfPageContent::Box b{std::max(0.f, float(*x0)), std::max(0.f, float(*y0)), std::min(page.width, float(*x1)),
                                  std::min(page.height, float(*y1))};
            if (b.x1 > b.x0 && b.y1 > b.y0)
                page.images.push_back(b);
        };
        while (lex.Next(v, op)) {
            if (op.empty()) {
                if (args.size() < 64)
                    args.push_back(std::move(v));
                continue;
            }
            if (op == "q") {
                if (stack.size() < 512)
                    stack.push_back(st);
            } else if (op == "Q") {
                if (!stack.empty()) {
                    st = stack.back();
                    stack.pop_back();
                }
            } else if (op == "cm") {
                st.ctm = Matrix{num(0), num(1), num(2), num(3), num(4), num(5)} * st.ctm;
            } else if (op == "BT") {
                tm = tlm = Matrix();
            } else if (op == "Tf") {
                if (args.size() >= 2) {
                    const Obj* f = fontDict.Get(args[0].s);
                    st.font = f ? LoadFont(*f) : nullptr;
                    st.size = num(1);
                }
            } else if (op == "Td") {
                newLine(num(0), num(1));
            } else if (op == "TD") {
                st.leading = -num(1);
                newLine(num(0), num(1));
            } else if (op == "Tm") {
                tm = tlm = Matrix{num(0), num(1), num(2), num(3), num(4), num(5)};
            } else if (op == "T*") {
                newLine(0, -st.leading);
            } else if (op == "Tc") {
                st.charSpace = num(0);
            } else if (op == "Tw") {
                st.wordSpace = num(0);
            } else if (op == "Tz") {
                st.stretch = num(0) / 100;
            } else if (op == "TL") {
                st.leading = num(0);
            } else if (op == "Ts") {
                st.rise = num(0);
            } else if (op == "Tj" && !args.empty()) {
                Show(args[0].s, st, tm);
            } else if (op == "'" && !args.empty()) {
                newLine(0, -st.leading);
                Show(args[0].s, st, tm);
            } else if (op == "\"" && args.size() >= 3) {
                st.wordSpace = num(0);
                st.charSpace = num(1);
                newLine(0, -st.leading);
                Show(args[2].s, st, tm);
            } else if (op == "TJ" && !args.empty()) {
                for (const auto& item : args[0].a) {
                    if (item.IsNum())
                        tm = Matrix{1, 0, 0, 1, -item.Num() / 1000 * st.size * st.stretch, 0} * tm;
                    else
                        Show(item.s, st, tm);
                }
            } else if (op == "BDC" || op == "BMC") {
                Mark mark;
                if (op == "BDC" && args.size() >= 2) {
                    Obj props = args[1].t == T::Name ? Get(Get(resources, "Properties"), args[1].s) : args[1];
                    if (Obj actual = Get(props, "ActualText"); actual.t == T::Str) {
                        mark.actual = true;
                        std::string_view s = actual.s;
                        if (s.starts_with("\xFE\xFF"))
                            mark.text = Utf16(s.substr(2));
                        else
                            for (char c : s)
                                mark.text += wchar_t(uint8_t(c));
                    }
                }
                marks.push_back(std::move(mark));
            } else if (op == "EMC") {
                if (!marks.empty())
                    marks.pop_back();
            } else if (op == "BI") {
                lex.SkipInlineImage();
                addImage();
            } else if (op == "Do" && !args.empty()) {
                const Obj* ref = xobjects.Get(args[0].s);
                Obj x = ref ? file.Resolve(*ref) : Obj();
                Obj subtype = Get(x, "Subtype");
                if (subtype.IsName("Image")) {
                    addImage();
                } else if (subtype.IsName("Form") && depth < 8) {
                    std::string data;
                    if (file.Decode(x, data)) {
                        State inner = st;
                        if (Obj m = Get(x, "Matrix"); m.a.size() == 6)
                            inner.ctm = Matrix{m.a[0].Num(), m.a[1].Num(), m.a[2].Num(),
                                               m.a[3].Num(), m.a[4].Num(), m.a[5].Num()} * st.ctm;
                        Obj own = Get(x, "Resources");
                        Run(data, own.IsDict() ? own : resources, inner, depth + 1);
                    }
                }
            }
            args.clear();
        }
    }
};

PdfTextReader::PdfTextReader(pdf::File& file) : impl_(std::make_unique<Impl>(file)) {}
PdfTextReader::~PdfTextReader() = default;

PdfPageContent PdfTextReader::Read(const pdf::Page& page) {
    auto& im = *impl_;
    im.page = PdfPageContent();
    im.page.width = float(page.Width());
    im.page.height = float(page.Height());
    im.marks.clear();
    im.line = Line();
    im.lastText.clear();
    State st;
    const double *b = page.box, w = b[2] - b[0], h = b[3] - b[1];
    switch (page.rotate) {
    case 90: st.ctm = {0, -1, 1, 0, -b[1], w + b[0]}; break;
    case 180: st.ctm = {-1, 0, 0, -1, w + b[0], h + b[1]}; break;
    case 270: st.ctm = {0, 1, -1, 0, h + b[1], -b[0]}; break;
    default: st.ctm = {1, 0, 0, 1, -b[0], -b[1]};
    }
    std::string content;
    Obj contents = im.Get(im.file.Object(page.num), "Contents");
    for (const auto& part : contents.t == T::Array ? contents.a : std::vector<Obj>{contents}) {
        std::string data;
        Obj stream = im.file.Resolve(part);
        if (stream.t == T::Stream && im.file.Decode(stream, data))
            content += data + "\n";
    }
    im.Run(content, page.hasResources ? im.file.Resolve(page.resources) : Obj::Dict(), st, 0);
    im.EndLine();
    return std::move(im.page);
}

} // namespace velin
