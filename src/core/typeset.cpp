// Mise en page d'un roman en PDF : DirectWrite place les glyphes, les polices sont réduites aux glyphes utilisés.
#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>

#include "core/pdfwrite.h"

namespace velin {
namespace {

using Microsoft::WRL::ComPtr;

// Page A5, en points.
constexpr float kW = 420, kH = 595, kSide = 44, kTop = 46, kBottom = 54, kText = kW - 2 * kSide;
constexpr float kSize = 11, kLead = 15.4f, kIndent = 14;

std::string Num(double v) {
    char s[32];
    snprintf(s, sizeof(s), "%.2f", v);
    return s;
}

int U16(const std::string& s, size_t p) {
    return p + 2 <= s.size() ? uint8_t(s[p]) << 8 | uint8_t(s[p + 1]) : 0;
}
uint32_t U32(const std::string& s, size_t p) {
    return uint32_t(U16(s, p)) << 16 | uint32_t(U16(s, p + 2));
}
void Put16(std::string& s, uint32_t v) {
    s += char(v >> 8);
    s += char(v);
}
void Put32(std::string& s, uint32_t v) {
    Put16(s, v >> 16);
    Put16(s, v & 0xFFFF);
}

struct Font {
    ComPtr<IDWriteFontFace> face;
    DWRITE_FONT_METRICS metrics{};
    int object = 0;
    std::map<uint16_t, std::pair<int, std::wstring>> glyphs; // largeur en millièmes, texte représenté

    std::string Table(const char* tag) const {
        const void* data = nullptr;
        UINT32 size = 0;
        void* context = nullptr;
        BOOL exists = FALSE;
        std::string out;
        if (SUCCEEDED(face->TryGetFontTable(DWRITE_MAKE_OPENTYPE_TAG(tag[0], tag[1], tag[2], tag[3]), &data, &size, &context, &exists)) && exists) {
            out.assign(static_cast<const char*>(data), size);
            face->ReleaseFontTable(context);
        }
        return out;
    }
    int Width(uint16_t glyph) {
        auto it = glyphs.find(glyph);
        if (it == glyphs.end()) {
            DWRITE_GLYPH_METRICS m{};
            face->GetDesignGlyphMetrics(&glyph, 1, &m);
            it = glyphs.emplace(glyph, std::pair(int(std::lround(m.advanceWidth * 1000.0 / metrics.designUnitsPerEm)), std::wstring())).first;
        }
        return it->second.first;
    }
    std::string TrueType() const;
};

// Même numérotation, mais seuls les glyphes utilisés gardent leur dessin.
std::string Font::TrueType() const {
    std::string head = Table("head"), loca = Table("loca"), glyf = Table("glyf"), maxp = Table("maxp");
    if (head.size() < 54 || maxp.size() < 6 || glyf.empty() || loca.empty())
        return {};
    const bool wide = U16(head, 50) != 0;
    const int count = U16(maxp, 4);
    auto offset = [&](int g) { return wide ? size_t(U32(loca, size_t(g) * 4)) : size_t(U16(loca, size_t(g) * 2)) * 2; };
    std::set<int> keep{0};
    std::vector<int> todo{0};
    for (const auto& [g, x] : glyphs)
        if (keep.insert(g).second)
            todo.push_back(g);
    while (!todo.empty()) { // ajoute les parties des glyphes composés (lettres accentuées)
        int g = todo.back();
        todo.pop_back();
        size_t p = offset(g), end = std::min(offset(g + 1), glyf.size());
        if (p + 10 >= end || U16(glyf, p) < 0x8000)
            continue;
        for (p += 10; p + 4 <= end;) {
            int flags = U16(glyf, p), part = U16(glyf, p + 2);
            if (part < count && keep.insert(part).second)
                todo.push_back(part);
            p += 4 + (flags & 1 ? 4 : 2) + (flags & 8 ? 2 : flags & 0x40 ? 4 : flags & 0x80 ? 8 : 0);
            if (!(flags & 0x20))
                break;
        }
    }
    std::string newLoca, newGlyf;
    for (int g = 0; g < count; ++g) {
        Put32(newLoca, uint32_t(newGlyf.size()));
        size_t a = offset(g), b = std::min(offset(g + 1), glyf.size());
        if (keep.count(g) && a < b)
            newGlyf.append(glyf, a, b - a);
        newGlyf.resize((newGlyf.size() + 3) & ~size_t(3));
    }
    Put32(newLoca, uint32_t(newGlyf.size()));
    head[50] = 0;
    head[51] = 1;
    std::map<std::string, std::string> tables{{"head", head}, {"loca", newLoca}, {"glyf", newGlyf}, {"maxp", maxp}};
    for (const char* tag : {"hhea", "hmtx", "cvt ", "fpgm", "prep"})
        if (auto t = Table(tag); !t.empty())
            tables[tag] = t;
    uint32_t n = uint32_t(tables.size()), power = 1, log = 0;
    while (power * 2 <= n)
        power *= 2, ++log;
    std::string out, body;
    Put32(out, 0x00010000);
    Put16(out, n);
    Put16(out, power * 16);
    Put16(out, log);
    Put16(out, (n - power) * 16);
    for (auto& [tag, data] : tables) {
        const size_t size = data.size();
        data.resize((size + 3) & ~size_t(3));
        uint32_t sum = 0;
        for (size_t p = 0; p < data.size(); p += 4)
            sum += U32(data, p);
        out += tag;
        Put32(out, sum);
        Put32(out, uint32_t(12 + n * 16 + body.size()));
        Put32(out, uint32_t(size));
        body += data;
    }
    return out + body;
}

// Objets DirectWrite posés sur la pile : le comptage de références n'a pas d'effet.
template <class T> struct Local : T {
    STDMETHODIMP QueryInterface(REFIID id, void** out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(T)) {
            *out = this;
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override {
        return 1;
    }
    STDMETHODIMP_(ULONG) Release() override {
        return 1;
    }
};

struct Indent final : Local<IDWriteInlineObject> { // alinéa
    STDMETHODIMP Draw(void*, IDWriteTextRenderer*, FLOAT, FLOAT, BOOL, BOOL, IUnknown*) override {
        return S_OK;
    }
    STDMETHODIMP GetMetrics(DWRITE_INLINE_OBJECT_METRICS* m) override {
        *m = {kIndent, 1, 1, FALSE};
        return S_OK;
    }
    STDMETHODIMP GetOverhangMetrics(DWRITE_OVERHANG_METRICS* m) override {
        *m = {};
        return S_OK;
    }
    STDMETHODIMP GetBreakConditions(DWRITE_BREAK_CONDITION* before, DWRITE_BREAK_CONDITION* after) override {
        *before = *after = DWRITE_BREAK_CONDITION_MAY_NOT_BREAK;
        return S_OK;
    }
};

struct Run {
    size_t font = 0;
    float size = 0, y = 0;
    bool oblique = false;
    std::vector<uint16_t> glyphs;
    std::vector<float> x, rise;
};

class Typesetter final : public Local<IDWriteTextRenderer> {
public:
    Typesetter(PdfWriter& pdf, const ZipReader& zip) : pdf_(pdf), zip_(zip) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()))))
            throw Error{L"Impossible de préparer le PDF"};
    }

    void Cover(const std::string& path) {
        if (auto* p = Load(path))
            Full(*p);
    }
    void Add(const Section& section, const CancelFlag& cancel) {
        Break();
        if (section.size() == 1 && section[0].kind == Piece::Kind::Picture) {
            Cover(section[0].image);
            return;
        }
        for (const auto& piece : section) {
            if (cancel)
                throw Cancelled{};
            if (piece.kind == Piece::Kind::Picture)
                Picture(piece.image);
            else
                Text(piece);
        }
    }
    void Break() {
        if (!open_)
            return;
        // Numéro de page.
        auto layout = Layout(std::to_wstring(pdf_.PageCount() + 1), 9, 12, DWRITE_TEXT_ALIGNMENT_CENTER);
        for (auto& r : Runs(layout.Get()))
            Emit(r, kH - 30);
        pdf_.Page(kW, kH, content_, "/Font " + std::to_string(FontsId()) + " 0 R/XObject<<" + images_ + ">>");
        content_.clear();
        images_.clear();
        open_ = false;
        y_ = kTop;
        after_ = 0;
    }
    std::string Finish() {
        Break();
        std::string list;
        for (size_t i = 0; i < fonts_.size(); ++i) {
            Write(fonts_[i]);
            list += "/F" + std::to_string(i) + " " + std::to_string(fonts_[i].object) + " 0 R";
        }
        pdf_.Put(FontsId(), "<<" + list + ">>");
        if (marks_.empty())
            return {};
        const int root = pdf_.Reserve();
        std::vector<int> ids;
        for (size_t i = 0; i < marks_.size(); ++i)
            ids.push_back(pdf_.Reserve());
        auto ref = [](const char* key, int id) { return std::string("/") + key + " " + std::to_string(id) + " 0 R"; };
        for (size_t i = 0; i < marks_.size(); ++i)
            pdf_.Put(ids[i], "<</Title " + PdfText(marks_[i].title) + ref("Parent", root) + (i ? ref("Prev", ids[i - 1]) : "") +
                                 (i + 1 < ids.size() ? ref("Next", ids[i + 1]) : "") + "/Dest[" +
                                 std::to_string(pdf_.PageId(marks_[i].page)) + " 0 R/XYZ null " + Num(marks_[i].y) + " null]>>");
        pdf_.Put(root, "<</Type/Outlines" + ref("First", ids.front()) + ref("Last", ids.back()) + "/Count " + std::to_string(ids.size()) + ">>");
        return ref("Outlines", root);
    }

    // IDWriteTextRenderer
    STDMETHODIMP IsPixelSnappingDisabled(void*, BOOL* off) override {
        *off = TRUE;
        return S_OK;
    }
    STDMETHODIMP GetCurrentTransform(void*, DWRITE_MATRIX* m) override {
        *m = {1, 0, 0, 1, 0, 0};
        return S_OK;
    }
    STDMETHODIMP GetPixelsPerDip(void*, FLOAT* v) override {
        *v = 1;
        return S_OK;
    }
    STDMETHODIMP DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override {
        return S_OK;
    }
    STDMETHODIMP DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override {
        return S_OK;
    }
    STDMETHODIMP DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override {
        return S_OK;
    }
    STDMETHODIMP DrawGlyphRun(void*, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE, const DWRITE_GLYPH_RUN* run,
                              const DWRITE_GLYPH_RUN_DESCRIPTION* text, IUnknown*) override try {
        if (!run->glyphCount || !run->fontFace)
            return S_OK;
        Run r;
        r.font = FontIndex(run->fontFace);
        r.size = run->fontEmSize;
        r.y = y;
        r.oblique = (run->fontFace->GetSimulations() & DWRITE_FONT_SIMULATIONS_OBLIQUE) != 0;
        Font& font = fonts_[r.font];
        const bool back = run->bidiLevel & 1; // de droite à gauche
        for (UINT32 i = 0; i < run->glyphCount; ++i) {
            const float advance = run->glyphAdvances[i];
            const DWRITE_GLYPH_OFFSET shift = run->glyphOffsets ? run->glyphOffsets[i] : DWRITE_GLYPH_OFFSET{};
            if (back)
                x -= advance;
            font.Width(run->glyphIndices[i]);
            r.glyphs.push_back(run->glyphIndices[i]);
            r.x.push_back(x + (back ? -shift.advanceOffset : shift.advanceOffset));
            r.rise.push_back(shift.ascenderOffset);
            if (!back)
                x += advance;
        }
        // Texte représenté par chaque glyphe, pour la recherche et la copie.
        for (UINT32 a = 0; text && text->clusterMap && a < text->stringLength;) {
            UINT32 b = a + 1;
            while (b < text->stringLength && text->clusterMap[b] == text->clusterMap[a])
                ++b;
            if (auto& t = font.glyphs[run->glyphIndices[text->clusterMap[a]]].second; t.empty())
                t.assign(text->string + a, b - a);
            a = b;
        }
        runs_.push_back(std::move(r));
        return S_OK;
    } catch (...) {
        return E_FAIL;
    }

private:
    struct Mark {
        std::wstring title;
        int page;
        float y;
    };

    int FontsId() {
        return fontsId_ ? fontsId_ : fontsId_ = pdf_.Reserve();
    }
    size_t FontIndex(IDWriteFontFace* face) {
        if (auto it = faces_.find(face); it != faces_.end())
            return it->second;
        // Le même fichier peut être présenté par plusieurs objets.
        std::string key;
        UINT32 n = 1;
        ComPtr<IDWriteFontFile> file;
        const void* data = nullptr;
        UINT32 size = 0;
        if (SUCCEEDED(face->GetFiles(&n, &file)) && file && SUCCEEDED(file->GetReferenceKey(&data, &size)))
            key.assign(static_cast<const char*>(data), size);
        key += std::to_string(face->GetIndex());
        auto [it, added] = keys_.emplace(key, fonts_.size());
        if (added) {
            Font f;
            f.face = face;
            face->GetMetrics(&f.metrics);
            f.object = pdf_.Reserve();
            fonts_.push_back(std::move(f));
        }
        faces_[face] = it->second;
        held_.push_back(face); // garde l'adresse valable
        return it->second;
    }

    ComPtr<IDWriteTextLayout> Layout(const std::wstring& text, float size, float lead, DWRITE_TEXT_ALIGNMENT align) {
        ComPtr<IDWriteTextFormat> format;
        ComPtr<IDWriteTextLayout> layout;
        if (FAILED(dwrite_->CreateTextFormat(L"Georgia", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                             size, L"fr-FR", &format)) ||
            FAILED(format->SetTextAlignment(align)) || FAILED(format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, lead, lead * 0.77f)) ||
            FAILED(dwrite_->CreateTextLayout(text.c_str(), UINT32(text.size()), format.Get(), kText, 1e6f, &layout)))
            throw Error{L"Impossible de préparer le PDF"};
        return layout;
    }
    std::vector<Run> Runs(IDWriteTextLayout* layout) {
        runs_.clear();
        if (FAILED(layout->Draw(nullptr, this, kSide, 0)))
            throw Error{L"Impossible de préparer le PDF"};
        return std::move(runs_);
    }

    void Emit(const Run& r, float top) {
        Font& font = fonts_[r.font];
        std::string& c = content_;
        c += "BT/F" + std::to_string(r.font) + " " + Num(r.size) + " Tf\n";
        for (size_t i = 0; i < r.glyphs.size();) {
            c += std::string("1 0 ") + (r.oblique ? ".2" : "0") + " 1 " + Num(r.x[i]) + " " + Num(kH - top - r.y + r.rise[i]) + " Tm[<";
            size_t k = i;
            float pen = r.x[i];
            for (; k < r.glyphs.size() && r.rise[k] == r.rise[i]; ++k) {
                const float gap = (r.x[k] - pen) * 1000 / r.size;
                if (std::abs(gap) >= 1) {
                    c += ">" + std::to_string(-int(std::lround(gap))) + "<";
                    pen += std::lround(gap) * r.size / 1000;
                }
                char hex[8];
                snprintf(hex, sizeof(hex), "%04X", r.glyphs[k]);
                c += hex;
                pen += font.Width(r.glyphs[k]) * r.size / 1000;
            }
            c += ">]TJ\n";
            i = k;
        }
        c += "ET\n";
        open_ = true;
    }

    // Seules les espaces sont élargies : DirectWrite écarterait aussi les lettres.
    void Justify(std::vector<Run*>& line) {
        auto blank = [&](const Run& r, size_t i) {
            const auto& t = fonts_[r.font].glyphs[r.glyphs[i]].second;
            return t == L" " || t == L"\xA0";
        };
        float end = 0;
        for (Run* r : line)
            for (size_t i = 0; i < r->glyphs.size(); ++i)
                if (!blank(*r, i))
                    end = std::max(end, r->x[i] + fonts_[r->font].Width(r->glyphs[i]) * r->size / 1000);
        std::vector<float> spaces;
        for (Run* r : line)
            for (size_t i = 0; i < r->glyphs.size(); ++i)
                if (blank(*r, i) && r->x[i] < end - 0.5f) // sans celles de fin de ligne
                    spaces.push_back(r->x[i]);
        const float extra = kSide + kText - end;
        if (spaces.empty() || extra <= 0)
            return;
        std::sort(spaces.begin(), spaces.end());
        for (Run* r : line)
            for (float& x : r->x)
                x += extra * float(std::lower_bound(spaces.begin(), spaces.end(), x) - spaces.begin()) / float(spaces.size());
    }

    void Text(const Piece& piece) {
        const bool heading = piece.kind == Piece::Kind::Heading;
        const float size = !heading ? kSize : piece.level <= 1 ? 18.f : piece.level == 2 ? 15.f : 12.5f;
        const float lead = heading ? size * 1.35f : kLead;
        const bool indent = !heading && !piece.centered;
        std::wstring text = indent ? L"\xFFFC" : L"";
        std::vector<std::pair<DWRITE_TEXT_RANGE, const Span*>> ranges;
        for (const auto& s : piece.spans) {
            ranges.push_back({{UINT32(text.size()), UINT32(s.text.size())}, &s});
            text += s.text;
        }
        auto layout = Layout(text, size, lead, indent ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_CENTER);
        for (auto& [range, span] : ranges) {
            if (span->bold || heading)
                layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
            if (span->italic)
                layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, range);
        }
        Indent space;
        if (indent)
            layout->SetInlineObject(&space, {0, 1});
        UINT32 count = 0;
        layout->GetLineMetrics(nullptr, 0, &count);
        std::vector<DWRITE_LINE_METRICS> lines(count);
        if (FAILED(layout->GetLineMetrics(lines.data(), count, &count)))
            throw Error{L"Impossible de préparer le PDF"};
        auto runs = Runs(layout.Get());
        std::vector<std::vector<Run*>> perLine(count);
        for (auto& r : runs)
            perLine[size_t(std::clamp(int(r.y / lead), 0, int(count) - 1))].push_back(&r);
        for (UINT32 i = 0; indent && i + 1 < count; ++i)
            if (!lines[i].newlineLength)
                Justify(perLine[i]);

        const float before = heading ? size * 1.1f : piece.centered ? 5.f : 0.f;
        if (y_ > kTop)
            y_ += std::max(before, after_);
        after_ = heading ? size * 0.9f : piece.centered ? 5.f : 0.f;
        // Jamais un titre seul en bas de page, ni la première ligne d'un paragraphe isolée.
        const float need = heading ? count * lead + 3 * kLead : std::min<float>(float(count), 2) * lead;
        if (y_ > kTop && y_ + need > kH - kBottom)
            Break();
        if (heading && piece.level <= 3) {
            std::wstring title = Squeeze(Plain(piece.spans));
            marks_.push_back({title, pdf_.PageCount(), kH - y_ + 6});
        }
        for (UINT32 i = 0; i < count; ++i) {
            const bool orphan = i > 0 && i + 2 == count && y_ + 2 * lead > kH - kBottom; // dernière ligne seule sur la suivante
            if (y_ > kTop && (y_ + lead > kH - kBottom || orphan))
                Break();
            for (Run* r : perLine[i])
                Emit(*r, y_ - i * lead);
            open_ = true;
            y_ += lead;
        }
    }

    struct Loaded {
        int object, w, h;
    };
    const Loaded* Load(const std::string& path) {
        auto it = loaded_.find(path);
        if (it == loaded_.end()) {
            Loaded l{};
            Jpeg jpeg;
            // Une image abîmée ou d'un type inconnu (SVG) ne doit pas empêcher de lire le livre.
            try {
                if (int i = zip_.Find(path); i >= 0 && ToJpeg(zip_.Read(i), jpeg))
                    l = {pdf_.Picture(jpeg), jpeg.w, jpeg.h};
            } catch (const Error&) {
            }
            it = loaded_.emplace(path, l).first;
        }
        return it->second.object ? &it->second : nullptr;
    }
    void Place(const Loaded& p, float x, float top, float w, float h) {
        const std::string name = "/I" + std::to_string(p.object);
        if (images_.find(name + " ") == images_.npos)
            images_ += name + " " + std::to_string(p.object) + " 0 R";
        content_ += "q " + Num(w) + " 0 0 " + Num(h) + " " + Num(x) + " " + Num(kH - top - h) + " cm" + name + " Do Q\n";
        open_ = true;
    }
    void Full(const Loaded& p) { // seule sur sa page, sans marge ni numéro
        const float s = std::min(kW / p.w, kH / p.h);
        Place(p, (kW - p.w * s) / 2, (kH - p.h * s) / 2, p.w * s, p.h * s);
        pdf_.Page(kW, kH, content_, "/XObject<<" + images_ + ">>");
        content_.clear();
        images_.clear();
        open_ = false;
    }
    void Picture(const std::string& path) {
        auto* p = Load(path);
        if (!p)
            return;
        const float room = kH - kBottom - kTop;
        const float s = std::min({0.75f, kText / p->w, room / p->h}), w = p->w * s, h = p->h * s;
        if (y_ > kTop) {
            y_ += 8;
            if (y_ + h > kH - kBottom)
                Break();
        }
        Place(*p, (kW - w) / 2, y_, w, h);
        y_ += h;
        after_ = 8;
    }

    // Une police composite : les codes du texte sont directement les numéros de glyphes.
    void Write(const Font& f) {
        std::string file = f.TrueType();
        const bool cff = file.empty();
        if (cff)
            file = f.Table("CFF ");
        int program = 0;
        if (!file.empty())
            program = pdf_.Stream(cff ? "/Subtype/CIDFontType0C" : "/Length1 " + std::to_string(file.size()), file, true);
        std::string widths, map;
        std::vector<std::string> pairs;
        for (const auto& [g, info] : f.glyphs) {
            widths += std::to_string(g) + "[" + std::to_string(info.first) + "]";
            std::wstring t = info.second;
            std::erase_if(t, [](wchar_t c) { return c < 32; });
            if (t.empty())
                continue;
            char code[16];
            snprintf(code, sizeof(code), "<%04X>", g);
            pairs.push_back(code + ("<" + PdfText(t).substr(5)) + "\n");
        }
        for (size_t i = 0; i < pairs.size(); i += 100) {
            const size_t n = std::min<size_t>(100, pairs.size() - i);
            map += std::to_string(n) + " beginbfchar\n";
            for (size_t k = 0; k < n; ++k)
                map += pairs[i + k];
            map += "endbfchar\n";
        }
        const int unicode = pdf_.Stream("", "/CIDInit/ProcSet findresource begin 12 dict begin begincmap/CMapName/Velin def/CMapType 2 def\n"
                                            "1 begincodespacerange\n<0000><FFFF>\nendcodespacerange\n" + map +
                                            "endcmap CMapName currentdict/CMap defineresource pop end end", true);
        const double unit = 1000.0 / f.metrics.designUnitsPerEm;
        const std::string name = "/VELINA+F" + std::to_string(f.object);
        const std::string ascent = std::to_string(int(f.metrics.ascent * unit)), descent = std::to_string(-int(f.metrics.descent * unit));
        const int descriptor = pdf_.Add("<</Type/FontDescriptor/FontName" + name + "/Flags 4/FontBBox[-1000 " + descent + " 2000 " + ascent +
                                        "]/ItalicAngle 0/Ascent " + ascent + "/Descent " + descent + "/CapHeight " +
                                        std::to_string(int(f.metrics.capHeight * unit)) + "/StemV 80" +
                                        (program ? (cff ? "/FontFile3 " : "/FontFile2 ") + std::to_string(program) + " 0 R" : "") + ">>");
        const int child = pdf_.Add(std::string("<</Type/Font/Subtype/") + (cff ? "CIDFontType0" : "CIDFontType2/CIDToGIDMap/Identity") + "/BaseFont" + name +
                                   "/CIDSystemInfo<</Registry(Adobe)/Ordering(Identity)/Supplement 0>>/FontDescriptor " +
                                   std::to_string(descriptor) + " 0 R/W[" + widths + "]>>");
        pdf_.Put(f.object, "<</Type/Font/Subtype/Type0/BaseFont" + name + "/Encoding/Identity-H/DescendantFonts[" + std::to_string(child) +
                               " 0 R]/ToUnicode " + std::to_string(unicode) + " 0 R>>");
    }

    PdfWriter& pdf_;
    const ZipReader& zip_;
    ComPtr<IDWriteFactory> dwrite_;
    std::vector<Font> fonts_;
    std::map<IDWriteFontFace*, size_t> faces_;
    std::map<std::string, size_t> keys_;
    std::vector<ComPtr<IDWriteFontFace>> held_;
    std::map<std::string, Loaded> loaded_;
    std::vector<Run> runs_;
    std::vector<Mark> marks_;
    std::string content_, images_;
    float y_ = kTop, after_ = 0;
    bool open_ = false;
    int fontsId_ = 0;
};

} // namespace

void TypesetPdf(const BookText& book, const ZipReader& zip, const std::wstring& out, const CancelFlag& cancel) {
    PdfWriter pdf(out);
    auto setter = std::make_unique<Typesetter>(pdf, zip);
    if (!book.cover.empty())
        setter->Cover(book.cover);
    for (const auto& s : book.sections)
        setter->Add(s, cancel);
    std::string catalog = setter->Finish();
    if (!pdf.PageCount())
        throw Error{L"Livre sans contenu lisible"};
    pdf.Finish(book.meta, catalog);
}

} // namespace velin
