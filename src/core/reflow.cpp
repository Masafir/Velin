#include "core/reflow.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <unordered_set>

namespace velin {
namespace {

constexpr size_t kMaxChapter = 200'000; // au-delà, les liseuses ralentissent

bool OneOf(wchar_t c, std::wstring_view set) {
    return set.find(c) != std::wstring_view::npos;
}
bool Alnum(wchar_t c) {
    return IsCharAlphaNumericW(c) != 0;
}
bool Digit(wchar_t c) {
    return c >= L'0' && c <= L'9';
}
bool Closed(const std::wstring& text) {
    auto t = Trim(text);
    return !t.empty() && OneOf(t.back(), L".!?…:;»”\")*");
}
bool Dialogue(const std::wstring& text) {
    auto t = Trim(text);
    return !t.empty() && (OneOf(t[0], L"—–«•“") || (t.size() > 1 && t[0] == L'-' && IsSpace(t[1])));
}

// Valeur d'un nombre romain bien formé, ou 0.
int Roman(const std::wstring& s) {
    int total = 0, previous = 0;
    for (size_t i = s.size(); i-- > 0;) {
        int v = 0;
        switch (towlower(s[i])) {
        case L'i': v = 1; break;
        case L'v': v = 5; break;
        case L'x': v = 10; break;
        case L'l': v = 50; break;
        case L'c': v = 100; break;
        default: return 0;
        }
        total += v < previous ? -v : v;
        previous = std::max(previous, v);
    }
    // Réécrit et comparé, pour écarter « il » ou « civil ».
    static const std::pair<int, const wchar_t*> parts[] = {{100, L"c"}, {90, L"xc"}, {50, L"l"}, {40, L"xl"}, {10, L"x"},
                                                           {9, L"ix"},  {5, L"v"},   {4, L"iv"}, {1, L"i"}};
    std::wstring check;
    int rest = total;
    for (auto [value, text] : parts)
        while (rest >= value) {
            check += text;
            rest -= value;
        }
    return total > 0 && check == Lower(s) ? total : 0;
}

// Nombre isolé d'une ligne (« 12 », « - 12 - », « xiv », « Page 12 »), ou 0.
int LoneNumber(const std::wstring& text) {
    auto t = Lower(Trim(text));
    if (t.size() > 14)
        return 0;
    if (t.starts_with(L"page"))
        t = Trim(t.substr(4));
    if (size_t slash = t.find(L'/'); slash != t.npos && slash > 0 && slash + 1 < t.size() &&
                                     std::all_of(t.begin(), t.begin() + ptrdiff_t(slash), Digit) &&
                                     std::all_of(t.begin() + ptrdiff_t(slash) + 1, t.end(), Digit))
        t.resize(slash); // « 12/79 »
    std::wstring core;
    for (wchar_t c : t) {
        if (Alnum(c))
            core += c;
        else if (!IsSpace(c) && !OneOf(c, L"-–—[]()|.·•*~"))
            return 0;
    }
    if (core.empty() || core.size() > 7)
        return 0;
    if (std::all_of(core.begin(), core.end(), Digit))
        return core.size() <= 4 ? _wtoi(core.c_str()) : 0;
    return Roman(core);
}

bool ChapterName(const std::wstring& text) {
    auto t = Lower(Trim(text));
    if (t.empty() || t.size() > 60 || OneOf(t.back(), L",.;-"))
        return false;
    std::wstring first = t.substr(0, std::find_if(t.begin(), t.end(), IsSpace) - t.begin());
    for (const wchar_t* name : {L"chapitre", L"chapter", L"partie", L"prologue", L"épilogue", L"epilogue", L"préface",
                                L"avant-propos"})
        if (first == name)
            return true;
    return false;
}

struct Metrics {
    float body = 12, leading = 15.6f;
};

template <class M> std::optional<int> MostCommon(const M& counts) {
    std::optional<int> best;
    size_t n = 0;
    for (auto [value, count] : counts)
        if (count >= n) {
            n = count;
            best = value;
        }
    return best;
}

Metrics Measure(const std::vector<TextPage>& pages) {
    std::map<int, size_t> sizes, steps;
    for (const auto& p : pages)
        for (const auto& l : p.lines)
            sizes[int(std::lround(l.size * 4))] += l.Text().size();
    Metrics m;
    if (auto s = MostCommon(sizes))
        m.body = float(*s) / 4;
    for (const auto& p : pages)
        for (size_t i = 0; i + 1 < p.lines.size(); ++i) {
            float step = p.lines[i].y - p.lines[i + 1].y;
            if (std::fabs(p.lines[i].size - m.body) < 0.5f && step > 0.5f * m.body && step < 3 * m.body)
                ++steps[int(std::lround(step * 4))];
        }
    auto s = MostCommon(steps);
    m.leading = s ? float(*s) / 4 : m.body * 1.3f;
    return m;
}

// Retire numéros de page et titres courants. Une ligne n'est retirée que si elle est détachée du texte et qu'elle
// se répète au même endroit, ou que son numéro suit celui des pages : une réplique courte (« — Non. ») reste.
void StripMargins(std::vector<TextPage>& pages, const Metrics& m) {
    struct Edge {
        size_t page, line;
        bool top;
        std::wstring key;
        int y, number;
    };
    auto keyOf = [](const Line& l) {
        std::wstring key;
        for (wchar_t c : Lower(l.Text()))
            if (IsCharAlphaW(c))
                key += c;
        if (key.size() < 3) // date d'impression, par exemple
            key = Squeeze(l.Text());
        return key;
    };
    // Deux passes : un en-tête peut tenir sur deux lignes.
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<Edge> edges;
        for (size_t p = 0; p < pages.size(); ++p) {
            const auto& lines = pages[p].lines;
            if (lines.empty())
                continue;
            std::vector<size_t> order(lines.size());
            for (size_t i = 0; i < order.size(); ++i)
                order[i] = i;
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return lines[a].y > lines[b].y; });
            for (bool top : {true, false}) {
                // Tout ce qui partage la ligne du bord : numéro à gauche, titre à droite.
                size_t n = order.size();
                auto at = [&](size_t k) -> const Line& { return lines[top ? order[k] : order[n - 1 - k]]; };
                size_t same = 1;
                while (same < n && std::fabs(at(same).y - at(0).y) < 0.5f * m.body)
                    ++same;
                bool apart = same == n || std::fabs(at(same).y - at(0).y) > 1.25f * m.leading;
                for (size_t k = 0; k < same; ++k) {
                    const Line& l = at(k);
                    bool small = std::fabs(l.size - m.body) > 0.04f * m.body;
                    if ((apart || small) && l.size < 1.15f * m.body)
                        edges.push_back({p, top ? order[k] : order[n - 1 - k], top, keyOf(l), int(std::lround(l.y / 3)),
                                         LoneNumber(l.Text())});
                }
            }
        }
        const size_t need = std::clamp<size_t>(pages.size(), 1, 3);
        std::map<std::pair<bool, std::wstring>, std::map<int, std::set<size_t>>> repeated;
        std::map<std::pair<bool, int>, std::set<size_t>> numbered;
        for (const auto& e : edges) {
            if (e.key.size() >= 3)
                repeated[{e.top, e.key}][e.y].insert(e.page);
            if (e.number)
                numbered[{e.top, e.number - int(e.page)}].insert(e.page);
        }
        std::set<std::pair<size_t, size_t>> drop;
        for (const auto& e : edges) {
            size_t count = 0;
            if (auto it = repeated.find({e.top, e.key}); it != repeated.end())
                for (int y = e.y - 1; y <= e.y + 1; ++y) // arrondi à 3 points près
                    if (auto at = it->second.find(y); at != it->second.end())
                        count += at->second.size();
            bool number = e.number && numbered[{e.top, e.number - int(e.page)}].size() >= need;
            if (count >= 3 || number)
                drop.insert({e.page, e.line});
        }
        if (drop.empty())
            return;
        for (size_t p = 0; p < pages.size(); ++p) {
            size_t i = 0;
            std::erase_if(pages[p].lines, [&](const Line&) { return drop.count({p, i++}) > 0; });
        }
    }
}

// Mots du livre, pour décider si un trait d'union en fin de ligne est réel.
class Words {
public:
    explicit Words(const std::vector<TextPage>& pages) {
        for (const auto& p : pages)
            for (const auto& l : p.lines) {
                std::wstring word;
                for (wchar_t c : Lower(l.Text()) + L" ") {
                    if (Part(c)) {
                        word += c;
                        continue;
                    }
                    if (!word.empty() && word.back() != L'-')
                        words_.insert(word);
                    word.clear();
                }
            }
    }

    bool KeepsHyphen(std::wstring before, const std::wstring& after) const {
        while (!before.empty() && before.back() == L'-')
            before.pop_back();
        size_t a = before.size(), b = 0;
        while (a > 0 && Part(before[a - 1]))
            --a;
        while (b < after.size() && Part(after[b]))
            ++b;
        std::wstring left = Lower(before.substr(a)), right = Lower(after.substr(0, b));
        if (after.empty() || !IsCharLowerW(after[0]) || left.empty())
            return true;
        if (words_.count(left + right))
            return false;
        // « sur-le-champ », « ex-ministre », « quarante-trois », « dit-il ».
        static const std::unordered_set<std::wstring> prefixes = {
            L"ex",     L"non",       L"demi",      L"semi",   L"mi",    L"quasi", L"vingt",
            L"trente", L"quarante", L"cinquante", L"soixante", L"quatre", L"celui", L"celle"};
        static const std::unordered_set<std::wstring> linked = {
            L"il", L"elle", L"on", L"ils", L"elles", L"je", L"tu", L"nous", L"vous", L"ce", L"là",
            L"ci", L"même", L"mêmes", L"moi", L"toi", L"lui", L"leur", L"le", L"la", L"ça"};
        return left.find(L'-') != left.npos || prefixes.count(left) || words_.count(left + L"-" + right) ||
               right.starts_with(L"t-") || linked.count(right);
    }

private:
    static bool Part(wchar_t c) {
        return Alnum(c) || c == L'-';
    }
    std::unordered_set<std::wstring> words_;
};

void TrimEnd(std::wstring& s) {
    while (!s.empty() && IsSpace(s.back()))
        s.pop_back();
}

// Ajoute une ligne à un paragraphe, en recollant les mots coupés.
void Append(Spans& spans, const Line& line, const Words& words) {
    std::wstring before;
    for (const auto& s : spans)
        before += s.text;
    TrimEnd(before);
    std::wstring after = Trim(line.Text());
    if (!spans.empty()) {
        auto& last = spans.back().text;
        TrimEnd(last);
        size_t e = before.size();
        while (e > 0 && before[e - 1] == L'-')
            --e;
        if (e < before.size() && e > 0 && Alnum(before[e - 1])) {
            if (!words.KeepsHyphen(before, after) && !last.empty())
                last.pop_back();
        } else {
            last += L' ';
        }
    }
    bool first = true;
    for (const auto& s : line.spans) {
        std::wstring text = s.text;
        if (first)
            text.erase(0, size_t(std::find_if_not(text.begin(), text.end(), IsSpace) - text.begin()));
        first = false;
        if (!spans.empty() && spans.back().SameStyle(s))
            spans.back().text += text;
        else
            spans.push_back({text, s.bold, s.italic});
    }
}

// Sépare une page sur deux colonnes, pour lire la première en entier avant la seconde.
void SplitColumns(std::vector<TextPage>& pages, const Metrics& m) {
    std::vector<TextPage> out;
    for (auto& page : pages) {
        std::vector<const Line*> body;
        for (const auto& l : page.lines)
            if (std::fabs(l.size - m.body) < 0.5f)
                body.push_back(&l);
        float best = 0;
        size_t least = body.size() / 20 + 1;
        for (const Line* candidate : body) { // la gouttière est juste avant le début d'une ligne
            float x = candidate->x0 - 1;
            size_t left = 0, right = 0, across = 0;
            for (const Line* l : body)
                ++(l->x1 <= x ? left : l->x0 >= x ? right : across);
            if (left >= 8 && right >= 8 && std::min(left, right) * 4 >= body.size() && across < least) {
                least = across;
                best = x;
            }
        }
        if (best <= 0) {
            out.push_back(std::move(page));
            continue;
        }
        TextPage first, second;
        float top = 0;
        for (const auto& l : page.lines)
            if (l.x0 >= best && std::fabs(l.size - m.body) < 0.5f)
                top = std::max(top, l.y);
        for (auto& l : page.lines)
            (l.x0 >= best && l.y <= top + m.leading ? second : first).lines.push_back(std::move(l));
        first.pictures = std::move(page.pictures);
        out.push_back(std::move(first));
        out.push_back(std::move(second));
    }
    pages = std::move(out);
}

std::vector<Chapter> Split(std::vector<Block> blocks) {
    // Les chapitres ont la plus grande taille de titre qui revient au moins deux fois.
    std::map<int, int> sizes;
    for (const auto& b : blocks)
        if (b.kind == Block::Kind::Heading)
            ++sizes[b.size];
    int main = sizes.empty() ? INT_MAX : sizes.rbegin()->first;
    for (auto [size, count] : sizes)
        if (count >= 2)
            main = size;
    std::vector<Chapter> chapters(1);
    size_t length = 0;
    for (auto& b : blocks) {
        std::wstring title;
        if (b.kind == Block::Kind::Heading) {
            title = Plain(b.spans);
            b.main = b.size >= main || ChapterName(title);
            if (!b.main)
                title.clear();
        }
        if ((!title.empty() || length > kMaxChapter) && !chapters.back().blocks.empty()) {
            chapters.emplace_back();
            length = 0;
        }
        if (b.kind == Block::Kind::Paragraph)
            for (const auto& s : b.spans)
                length += s.text.size();
        if (!title.empty())
            chapters.back().title = title;
        chapters.back().blocks.push_back(std::move(b));
    }
    return chapters;
}

} // namespace

std::wstring Line::Text() const {
    std::wstring out;
    for (const auto& s : spans)
        out += s.text;
    return out;
}

std::wstring Plain(const Spans& spans) {
    std::wstring out;
    for (const auto& s : spans)
        out += s.text;
    return Squeeze(out);
}

std::vector<Chapter> Reflow(std::vector<TextPage> pages) {
    StripMargins(pages, Measure(pages));
    const Metrics m = Measure(pages);
    SplitColumns(pages, m);
    const Words words(pages);
    std::vector<Block> blocks;
    // Dernière ligne lue du bloc ouvert, et si elle est sur la page en cours.
    std::optional<Line> previous;
    bool samePage = false, previousShort = false;

    for (auto& page : pages) {
        std::map<int, size_t> lefts;
        std::vector<float> rights;
        for (const auto& l : page.lines)
            if (std::fabs(l.size - m.body) < 0.5f) {
                ++lefts[int(std::lround(l.x0))];
                rights.push_back(l.x1);
            }
        // La marge est l'alignement le plus à gauche qui se répète : sur une page de dialogues, l'alinéa est plus fréquent.
        const int common = MostCommon(lefts).value_or(0);
        float left = float(common);
        for (auto [x, count] : lefts)
            if (x > common - 4 * m.body && count >= std::max<size_t>(2, lefts[common] / 8)) {
                left = float(std::min(x, common));
                break;
            }
        std::sort(rights.begin(), rights.end());
        const float right = rights.empty() ? left + 300 : rights[rights.size() * 8 / 10];
        const float width = std::max(right - left, 1.f);
        auto isShort = [&](const Line& l) { return l.x1 < right - 0.1f * width; };
        std::stable_sort(page.pictures.begin(), page.pictures.end(),
                         [](const Picture& a, const Picture& b) { return a.top > b.top; });
        size_t picture = 0;
        auto addPicture = [&] {
            Block b;
            b.kind = Block::Kind::Picture;
            b.image = std::move(page.pictures[picture++].image);
            blocks.push_back(std::move(b));
            previous.reset();
        };
        samePage = false;

        for (const auto& line : page.lines) {
            while (picture < page.pictures.size() && page.pictures[picture].top > line.y + line.size)
                addPicture();
            const std::wstring text = line.Text();
            const float gap = previous && samePage ? previous->y - line.y : -1;
            const bool spaced = gap < 0 || gap > 1.3f * m.leading;
            const float indent = line.x0 - left, after = right - line.x1;
            const bool centered = indent > 1.5f * line.size && after > 1.5f * line.size &&
                                  std::fabs(indent - after) < 1.5f * line.size;
            const bool numeral = centered && spaced && LoneNumber(text) > 0; // « IV », seul au-dessus du texte
            const bool heading = text.size() < 160 && (line.size >= 1.15f * m.body || numeral ||
                                                       (ChapterName(text) && isShort(line) && spaced));
            const int size = int(std::lround(line.size * 2));
            if (heading) {
                bool follows = !blocks.empty() && blocks.back().kind == Block::Kind::Heading &&
                               blocks.back().size == size && gap > 0 && gap < 3.5f * line.size;
                if (follows) {
                    Append(blocks.back().spans, line, words);
                } else {
                    Block b;
                    b.kind = Block::Kind::Heading;
                    b.spans = line.spans;
                    b.size = size;
                    blocks.push_back(std::move(b));
                }
                previous = line;
                previousShort = isShort(line);
                samePage = true;
                continue;
            }
            bool joins = false;
            if (previous && !blocks.empty() && blocks.back().kind == Block::Kind::Paragraph && !blocks.back().centered &&
                !centered) {
                const bool closed = Closed(Plain(blocks.back().spans));
                const bool upper = !Trim(text).empty() && IsCharUpperW(Trim(text)[0]);
                const bool indented = indent > 0.7f * line.size;
                const bool ended = previousShort && closed;
                const float step = samePage ? previous->y - line.y : m.leading;
                const bool distant = step > 1.3f * std::max(m.leading, previous->size * 1.1f) || step < 0;
                const bool firstLine = indented && (!samePage || previous->x0 < line.x0 - 0.5f * line.size || ended ||
                                                    (closed && (Dialogue(text) || upper)));
                joins = !(distant || firstLine || ended || (previousShort && Dialogue(text)) ||
                          std::fabs(previous->size - line.size) > 0.15f * line.size);
            }
            if (joins) {
                Append(blocks.back().spans, line, words);
            } else {
                Block b;
                b.spans = line.spans;
                b.centered = centered;
                blocks.push_back(std::move(b));
            }
            previous = line;
            previousShort = isShort(line);
            samePage = true;
        }
        while (picture < page.pictures.size())
            addPicture();
    }
    return Split(std::move(blocks));
}

} // namespace velin
