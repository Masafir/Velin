// Thème et dessin de toute la fenêtre. Chaque élément cliquable s'enregistre dans `hits` en se dessinant.
#include <algorithm>
#include <cmath>

#include "ui/app.h"
#include "ui/update.h"

namespace velin::ui {
namespace {

constexpr wchar_t kMore = 0xE712, kPlus = 0xE710, kShare = 0xEDE1, kWifi = 0xE701, kClose = 0xE711, kCopy = 0xE8C8, kBooks = 0xE8F1,
                  kPicture = 0xE8B9, kDelete = 0xE74D, kDownload = 0xE896;

ID2D1RenderTarget* rt = nullptr;

D2D1_COLOR_F Hex(uint32_t rgb, float a = 1) {
    return D2D1::ColorF(rgb, a);
}
ID2D1SolidColorBrush* Brush(D2D1_COLOR_F c) {
    app->brush->SetColor(c);
    return app->brush.Get();
}
void Fill(D2D1_RECT_F r, float radius, D2D1_COLOR_F c) {
    rt->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), Brush(c));
}
void Stroke(D2D1_RECT_F r, float radius, D2D1_COLOR_F c, float width = 1) {
    float h = width / 2;
    rt->DrawRoundedRectangle(D2D1::RoundedRect(Rect(r.left + h, r.top + h, r.right - h, r.bottom - h), radius, radius), Brush(c), width);
}
D2D1_RECT_F Grow(D2D1_RECT_F r, float d) {
    return Rect(r.left - d, r.top - d, r.right + d, r.bottom + d);
}
void Text(std::wstring_view s, IDWriteTextFormat* f, D2D1_RECT_F r, D2D1_COLOR_F c,
          DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
    f->SetTextAlignment(align);
    rt->DrawText(s.data(), UINT32(s.size()), f, r, Brush(c), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
void Glyph(wchar_t g, IDWriteTextFormat* f, D2D1_RECT_F r, D2D1_COLOR_F c) {
    Text(std::wstring_view(&g, 1), f, r, c, DWRITE_TEXT_ALIGNMENT_CENTER);
}
ComPtr<IDWriteTextLayout> Layout(std::wstring_view s, IDWriteTextFormat* f, float w, float h) {
    ComPtr<IDWriteTextLayout> layout;
    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    app->dwrite->CreateTextLayout(s.data(), UINT32(s.size()), f, w, h, &layout);
    return layout;
}
float Width(std::wstring_view s, IDWriteTextFormat* f) {
    DWRITE_TEXT_METRICS m{};
    if (auto l = Layout(s, f, 4000, 100))
        l->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}

bool Hot(Act a, int index = 0) {
    return app->hot == a && app->hotIndex == index;
}
// Anneau de clavier et zone cliquable.
void AddHit(D2D1_RECT_F r, Act a, int index, float radius, std::wstring tip = {}) {
    app->hits.push_back({r, a, index, std::move(tip)});
    if (app->showFocus && app->focus == a && app->focusIndex == index)
        Stroke(Grow(r, 3), radius + 3, app->theme.accent, 2);
}

enum class Style { Normal, Primary, Danger, Plain };

float ButtonWidth(std::wstring_view label, wchar_t glyph) {
    return (label.empty() ? 36.f : Width(label, app->bold.Get()) + 28) + (glyph && !label.empty() ? 24 : 0);
}
void Button(D2D1_RECT_F r, std::wstring_view label, wchar_t glyph, Act a, Style style = Style::Normal, bool enabled = true,
            std::wstring tip = {}, int index = 0) {
    const auto& t = app->theme;
    const bool hot = enabled && Hot(a, index);
    D2D1_COLOR_F ink = style == Style::Primary ? t.accentInk : style == Style::Danger ? t.danger : t.ink;
    if (style == Style::Primary) {
        auto fill = hot ? t.accentHover : t.accent;
        fill.a = enabled ? 1.f : 0.4f;
        Fill(r, 8, fill);
    } else if (style != Style::Plain || hot) {
        Fill(r, 8, hot ? t.hover : t.surface);
        if (style != Style::Plain)
            Stroke(r, 8, t.border);
    }
    if (!enabled && style != Style::Primary)
        ink = t.faint;
    float w = label.empty() ? 0 : Width(label, app->bold.Get());
    float x = r.left + (r.right - r.left - w - (glyph ? (label.empty() ? 16 : 24) : 0)) / 2;
    if (glyph)
        Glyph(glyph, app->glyph.Get(), Rect(x, r.top, x + 16, r.bottom), ink);
    if (!label.empty())
        Text(label, app->bold.Get(), Rect(x + (glyph ? 24 : 0), r.top, r.right, r.bottom), ink);
    if (enabled)
        AddHit(r, a, index, 8, std::move(tip));
}

ID2D1Bitmap* CoverBitmap(const std::wstring& path, int& budget) {
    if (path.empty())
        return nullptr;
    if (auto it = app->covers.find(path); it != app->covers.end())
        return it->second.Get();
    if (budget <= 0) { // le reste au prochain dessin, pour garder un défilement fluide
        InvalidateRect(app->hwnd, nullptr, FALSE);
        return nullptr;
    }
    --budget;
    ComPtr<ID2D1Bitmap> bitmap;
    std::string bytes;
    Image image;
    if (ReadFileBytes(path, bytes) && DecodeImage(bytes, 640, 640, image)) {
        std::vector<uint32_t> px(size_t(image.w) * image.h);
        for (size_t i = 0; i < px.size(); ++i)
            px[i] = 0xFF000000u | (image.bgr[i * 3 + 2] << 16) | (image.bgr[i * 3 + 1] << 8) | image.bgr[i * 3];
        rt->CreateBitmap(D2D1::SizeU(UINT32(image.w), UINT32(image.h)), px.data(), UINT32(image.w * 4),
                         D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)), &bitmap);
    }
    if (app->covers.size() > 300)
        app->covers.clear();
    app->covers[path] = bitmap;
    return bitmap.Get();
}

void DrawCover(D2D1_RECT_F r, const std::wstring& path, const std::wstring& title, int& budget) {
    const auto& t = app->theme;
    ID2D1Bitmap* bitmap = CoverBitmap(path, budget);
    if (!bitmap) {
        Fill(r, 6, t.surface);
        Stroke(r, 6, t.border);
        Text(title, app->cover.Get(), Grow(r, -12), t.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }
    // Remplit le cadre si les proportions sont proches, sinon montre l'image entière.
    auto size = bitmap->GetSize();
    const float w = r.right - r.left, h = r.bottom - r.top, ratio = (size.width / size.height) / (w / h);
    D2D1_RECT_F to = r, from = Rect(0, 0, size.width, size.height);
    if (ratio > 0.8f && ratio < 1.2f) {
        if (ratio > 1) {
            float cut = size.width * (1 - 1 / ratio) / 2;
            from.left += cut;
            from.right -= cut;
        } else {
            float cut = size.height * (1 - ratio) / 2;
            from.top += cut;
            from.bottom -= cut;
        }
    } else {
        Fill(r, 6, t.surface);
        float s = std::min(w / size.width, h / size.height);
        float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
        to = Rect(cx - size.width * s / 2, cy - size.height * s / 2, cx + size.width * s / 2, cy + size.height * s / 2);
    }
    ComPtr<ID2D1RoundedRectangleGeometry> clip;
    app->d2d->CreateRoundedRectangleGeometry(D2D1::RoundedRect(r, 6, 6), &clip);
    rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clip.Get()), nullptr);
    rt->DrawBitmap(bitmap, to, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, from);
    rt->PopLayer();
    Stroke(r, 6, Hex(app->dark ? 0xFFFFFF : 0x000000, 0.1f));
}

void DrawHeader(float width) {
    const auto& t = app->theme;
    const float y = 20;
    const bool hasBooks = !app->books.empty();
    const std::wstring count = std::to_wstring(app->books.size()) + (app->books.size() > 1 ? L" livres" : L" livre");
    const std::wstring server = app->url.empty() ? L"Ouvrir le serveur" : L"Fermer le serveur";
    const wchar_t *add = L"Ajouter des livres", *all = L"Tout exporter";
    const float title = Width(L"Bibliothèque", app->title.Get());
    float labels = ButtonWidth(add, kPlus) + ButtonWidth(all, kShare) + ButtonWidth(server, kWifi) + ButtonWidth(L"", kMore) + 24;
    const std::wstring version = update::Available(), upgrade = L"Mise à jour " + version;
    if (!version.empty())
        labels += ButtonWidth(upgrade, kDownload) + 8;
    const bool narrow = hasBooks && title + labels + 2 * kPad + 24 > width; // icônes seules, avec une info-bulle
    float right = width - kPad;
    auto put = [&](std::wstring label, wchar_t glyph, Act a, Style style, bool enabled, std::wstring tip) {
        if (narrow) {
            tip = tip.empty() ? label : tip;
            label.clear();
        }
        float w = ButtonWidth(label, glyph);
        Button(Rect(right - w, y, right, y + kButton), label, glyph, a, style, enabled, std::move(tip));
        right -= w + 8;
    };
    put(L"", kMore, Act::Menu, Style::Normal, true, L"Menu");
    if (!version.empty())
        put(upgrade, kDownload, Act::Update, Style::Normal, true, L"");
    if (hasBooks) {
        // Une seule action principale à la fois : « Enregistrer » quand un livre est ouvert.
        put(server, kWifi, Act::ServerToggle, app->url.empty() && app->selected.empty() ? Style::Primary : Style::Normal, true, L"");
        put(all, kShare, Act::ExportAll, Style::Normal, !app->exporting, L"");
    }
    if (hasBooks || !app->imports.empty())
        put(add, kPlus, Act::Add, Style::Normal, true, L"");
    Text(L"Bibliothèque", app->title.Get(), Rect(kPad, y, std::max(kPad, right), y + kButton), t.ink);
    if (hasBooks && right > kPad + title + 12 + Width(count, app->body.Get()))
        Text(count, app->body.Get(), Rect(kPad + title + 12, y + 3, right, y + kButton + 3), t.muted);
}

float DrawServer(float y, float width) {
    const auto& t = app->theme;
    const float side = 116, height = side + 32;
    auto card = Rect(kPad, y, width - kPad, y + height);
    Fill(card, 12, t.surface);
    Stroke(card, 12, t.border);
    auto code = Rect(card.left + 16, y + 16, card.left + 16 + side, y + 16 + side);
    Fill(code, 6, Hex(0xFFFFFF));
    // Modules alignés sur les pixels, sinon des lignes claires apparaissent entre eux.
    const float unit = std::floor((side - 14) / kQrSide * app->dpi / 96) * 96 / app->dpi;
    const float ox = std::round((code.left + (side - unit * kQrSide) / 2) * app->dpi / 96) * 96 / app->dpi;
    const float oy = std::round((code.top + (side - unit * kQrSide) / 2) * app->dpi / 96) * 96 / app->dpi;
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    for (int r = 0; r < kQrSide; ++r)
        for (int c = 0; c < kQrSide; ++c)
            if (app->qr[size_t(r)][size_t(c)])
                rt->FillRectangle(Rect(ox + c * unit, oy + r * unit, ox + (c + 1) * unit, oy + (r + 1) * unit), Brush(Hex(0)));
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const float x = code.right + 20, end = card.right - 16;
    Text(L"Sur la liseuse ou le téléphone, ouvrez", app->body.Get(), Rect(x, y + 18, end, y + 40), t.muted);
    // L'adresse se recopie à la main sur une liseuse : dans une fenêtre étroite elle rétrécit, elle n'est jamais coupée.
    const float full = Width(app->url, app->big.Get()), w = std::min(full, end - x - 44);
    if (auto line = Layout(app->url, app->big.Get(), w + 1, 36)) {
        if (w < full)
            line->SetFontSize(app->big->GetFontSize() * w / full * 0.98f, {0, UINT32(app->url.size())});
        rt->DrawTextLayout({x, y + 40}, line.Get(), Brush(t.ink), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    Button(Rect(x + w + 8, y + 40, x + w + 44, y + 76), L"", kCopy, Act::CopyUrl, Style::Plain, true, L"Copier l'adresse");
    Text(L"L'appareil doit être sur le même réseau. Si Windows le demande, autorisez l'accès aux réseaux privés.",
         app->caption.Get(), Rect(x, y + 84, end, y + 132), t.muted);
    return y + height + 24;
}

void DrawImport(D2D1_RECT_F cover, const Import& i, int index) {
    const auto& t = app->theme;
    Fill(cover, 6, t.surface);
    Stroke(cover, 6, i.error.empty() ? t.border : t.danger);
    const float mid = (cover.top + cover.bottom) / 2;
    if (!i.error.empty()) {
        Text(i.error, app->cover.Get(), Grow(cover, -12), t.danger, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        auto bar = Rect(cover.left + 20, mid - 3, cover.right - 20, mid + 3);
        Fill(bar, 3, t.border);
        bar.right = bar.left + std::max(6.f, (bar.right - bar.left) * i.percent / 100);
        Fill(bar, 3, t.accent);
        Text(i.percent ? L"Conversion…" : L"En attente…", app->caption.Get(), Rect(cover.left, mid + 10, cover.right, mid + 30), t.muted,
             DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    Button(Rect(cover.right - 36, cover.top + 4, cover.right - 4, cover.top + 36), L"", kClose, Act::ImportStop, Style::Plain, true,
           i.error.empty() ? L"Annuler" : L"Retirer", index);
}

void DrawGrid(float top, float width, float height, int& budget) {
    const auto& t = app->theme;
    const float gapX = 20, gapY = 24, inner = width - 2 * kPad;
    app->columns = std::max(1, int((inner + gapX) / (150 + gapX)));
    const float w = std::min(210.f, (inner - gapX * (app->columns - 1)) / app->columns), coverH = w * 4 / 3, cell = coverH + 68 + gapY;
    const int imports = int(app->imports.size()), total = imports + int(app->books.size());
    const int rows = (total + app->columns - 1) / app->columns;
    app->viewTop = top;
    app->contentHeight = rows * cell;
    app->scroll = std::clamp(app->scroll, 0.f, std::max(0.f, app->contentHeight - (height - top)));
    rt->PushAxisAlignedClip(Rect(0, top - 5, width, height), D2D1_ANTIALIAS_MODE_ALIASED);
    for (int i = 0; i < total; ++i) {
        const float x = kPad + (i % app->columns) * (w + gapX), y = top + (i / app->columns) * cell - app->scroll;
        if (y > height || y + cell < top)
            continue;
        auto cover = Rect(x, y, x + w, y + coverH);
        auto name = Rect(x, y + coverH + 8, x + w, y + coverH + 26), by = Rect(x, y + coverH + 28, x + w, y + coverH + 46);
        if (i < imports) {
            DrawImport(cover, *app->imports[size_t(i)], i);
            Text(app->imports[size_t(i)]->name, app->bold.Get(), name, t.ink);
            continue;
        }
        const Book& b = app->books[size_t(i - imports)];
        const bool open = b.id == app->selected;
        if (open || Hot(Act::Book, i - imports))
            Stroke(Grow(cover, 5), 11, open ? t.accent : t.border, 2);
        DrawCover(cover, app->library->CoverFile(b), b.title, budget);
        Text(b.title, app->bold.Get(), name, t.ink);
        Text(b.author.empty() ? (b.comic ? L"BD" : L"Auteur inconnu") : b.author, app->body.Get(), by, b.author.empty() ? t.faint : t.muted);
        // Zone limitée à la partie visible, pour ne pas recouvrir l'en-tête.
        AddHit(Rect(x, std::max(y, top - 5), x + w, y + coverH + 48), Act::Book, i - imports, 8,
               b.author.empty() ? b.title : b.title + L"\n" + b.author);
    }
    rt->PopAxisAlignedClip();
    if (app->contentHeight > height - top) { // repère de défilement
        const float track = height - top - 8, thumb = std::max(32.f, track * (height - top) / app->contentHeight);
        const float at = top + 4 + (track - thumb) * app->scroll / (app->contentHeight - (height - top));
        Fill(Rect(width - 8, at, width - 4, at + thumb), 2, t.faint);
    }
}

void DrawEmpty(float width, float height) {
    const auto& t = app->theme;
    const float cx = width / 2, cy = height / 2;
    Glyph(kBooks, app->bigGlyph.Get(), Rect(cx - 40, cy - 120, cx + 40, cy - 56), t.faint);
    Text(L"Déposez ici des EPUB, PDF ou CBZ", app->big.Get(), Rect(kPad, cy - 44, width - kPad, cy - 8), t.ink, DWRITE_TEXT_ALIGNMENT_CENTER);
    Text(L"Vélin les prépare, puis les envoie sur votre liseuse par le Wi-Fi ou l'USB.", app->body.Get(),
         Rect(kPad, cy - 6, width - kPad, cy + 18), t.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
    float w = ButtonWidth(L"Ajouter des livres", kPlus);
    Button(Rect(cx - w / 2, cy + 36, cx + w / 2, cy + 36 + kButton), L"Ajouter des livres", kPlus, Act::Add, Style::Primary);
}

void DrawPanel(float left, float width, float height, int& budget) {
    const auto& t = app->theme;
    const Book* b = Selected();
    auto area = Rect(left, 0, width, height);
    rt->FillRectangle(area, Brush(t.surface));
    rt->FillRectangle(Rect(left, 0, left + 1, height), Brush(t.border));
    app->panelHeight = 660;
    app->panelScroll = std::clamp(app->panelScroll, 0.f, std::max(0.f, app->panelHeight - height));
    const float x = left + kPad, end = width - kPad;
    float y = 24 - app->panelScroll;
    const float cw = 150, cx = (x + end) / 2;
    DrawCover(Rect(cx - cw / 2, y, cx + cw / 2, y + 200), app->newCover.empty() ? app->library->CoverFile(*b) : app->newCover, b->title, budget);
    y += 212;
    float w = ButtonWidth(L"Changer la couverture", kPicture);
    Button(Rect(cx - w / 2, y, cx + w / 2, y + kButton), L"Changer la couverture", kPicture, Act::PanelCover, Style::Normal, !app->saving);
    y += kButton + 16;
    const wchar_t* labels[] = {L"Titre", L"Auteur", L"ISBN"};
    for (int i = 0; i < 3; ++i) {
        Text(labels[i], app->body.Get(), Rect(x, y, end, y + 20), t.muted);
        auto box = Rect(x, y + 22, end, y + 22 + kField);
        const bool focused = GetFocus() == app->fields[i];
        Fill(box, 8, t.bg);
        Stroke(box, 8, focused ? t.accent : t.border, focused ? 2.f : 1.f);
        app->hits.push_back({box, Act::Field, i, L""});
        PlaceField(i, Rect(box.left + 10, box.top + 8, box.right - 10, box.bottom - 8), box.top > -8 && box.bottom < height + 8);
        y += 22 + kField + 12;
    }
    Text(app->error, app->body.Get(), Rect(x, y - 4, end, y + 16), t.danger);
    y += 22;
    Button(Rect(x, y, end, y + kButton), app->saving ? L"Enregistrement…" : L"Enregistrer", 0, Act::PanelSave, Style::Primary,
           Changed() && !app->saving);
    y += kButton + 12;
    const float half = (end - x - 8) / 2;
    Button(Rect(x, y, x + half, y + kButton), L"Exporter", kShare, Act::PanelExport, Style::Normal, !app->exporting);
    Button(Rect(x + half + 8, y, end, y + kButton), app->confirming ? L"Confirmer" : L"Supprimer", kDelete, Act::PanelRemove, Style::Danger,
           !app->saving, app->confirming ? L"Supprime le livre de la bibliothèque. Votre fichier d'origine n'est pas touché." : L"");
    y += kButton + 14;
    Text(b->comic ? L"Bande dessinée · CBZ" : L"Livre · EPUB", app->caption.Get(), Rect(x, y, end, y + 18), t.faint, DWRITE_TEXT_ALIGNMENT_CENTER);
    Button(Rect(width - 48, 12 - app->panelScroll, width - 12, 48 - app->panelScroll), L"", kClose, Act::PanelClose, Style::Plain, true, L"Fermer (Échap)");
}

} // namespace

void ApplyTheme() {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                 RRF_RT_REG_DWORD, nullptr, &light, &size);
    wchar_t forced[8]; // captures d'écran et essais
    if (GetEnvironmentVariableW(L"VELIN_THEME", forced, 8))
        light = forced[0] != L's';
    app->dark = !light;
    if (app->dark)
        app->theme = {Hex(0x14171D), Hex(0x1C2028), Hex(0x272C37), Hex(0x2E3440), Hex(0xE9EDF3), Hex(0xA0A9B8),
                      Hex(0x6B7586), Hex(0x5B8CFF), Hex(0x7AA2FF), Hex(0x0B1020), Hex(0x5B8CFF, 0.18f), Hex(0xFF7B73)};
    else
        app->theme = {Hex(0xF4F6FA), Hex(0xFFFFFF), Hex(0xEEF2F8), Hex(0xDCE3EE), Hex(0x1D2737), Hex(0x5F6B7E),
                      Hex(0x7F8A9C), Hex(0x2D68DC), Hex(0x2558BE), Hex(0xFFFFFF), Hex(0x2D68DC, 0.12f), Hex(0xC23530)};
    if (app->fieldBrush)
        DeleteObject(app->fieldBrush);
    const auto& c = app->theme.bg;
    app->fieldBrush = CreateSolidBrush(RGB(int(c.r * 255 + 0.5f), int(c.g * 255 + 0.5f), int(c.b * 255 + 0.5f)));
}

void CreateResources() {
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, app->d2d.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(app->dwrite.GetAddressOf()));
    ComPtr<IDWriteFontCollection> fonts;
    app->dwrite->GetSystemFontCollection(&fonts);
    auto has = [&](const wchar_t* family) {
        UINT32 index;
        BOOL found = FALSE;
        return fonts && SUCCEEDED(fonts->FindFamilyName(family, &index, &found)) && found;
    };
    const wchar_t* ui = has(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
    const wchar_t* icons = has(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
    auto make = [&](const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight, bool wrap = false, bool middle = true) {
        ComPtr<IDWriteTextFormat> f;
        app->dwrite->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"fr-fr", &f);
        f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        f->SetParagraphAlignment(middle ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER : DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        ComPtr<IDWriteInlineObject> dots;
        app->dwrite->CreateEllipsisTrimmingSign(f.Get(), &dots);
        f->SetTrimming(&trim, dots.Get());
        return f;
    };
    app->title = make(ui, 22, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    app->big = make(ui, 22, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    app->body = make(ui, 13, DWRITE_FONT_WEIGHT_NORMAL);
    app->bold = make(ui, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    app->caption = make(ui, 12, DWRITE_FONT_WEIGHT_NORMAL, true, false);
    app->cover = make(ui, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, true);
    app->glyph = make(icons, 16, DWRITE_FONT_WEIGHT_NORMAL);
    app->bigGlyph = make(icons, 48, DWRITE_FONT_WEIGHT_NORMAL);
}

void DropTarget() {
    app->covers.clear();
    app->brush.Reset();
    app->target.Reset();
}

void ScrollTo(int book) {
    RECT rc;
    GetClientRect(app->hwnd, &rc);
    const float view = Dip(rc.bottom) - app->viewTop;
    const int total = int(app->imports.size() + app->books.size()), rows = (total + app->columns - 1) / app->columns;
    if (rows <= 0)
        return;
    const float cell = app->contentHeight / rows, y = float((int(app->imports.size()) + book) / app->columns) * cell;
    app->scroll = std::clamp(app->scroll, y + cell - view, std::max(y, y + cell - view));
}

void Draw(ID2D1RenderTarget* target, float width, float height) {
    rt = target;
    app->hits.clear();
    int budget = 6;
    rt->Clear(app->theme.bg);
    const bool panel = Selected() != nullptr, cover = panel && width < 720; // étroit : le panneau couvre tout
    const float main = panel && !cover ? width - kPanel : width;
    if (!panel)
        for (int i = 0; i < 3; ++i)
            PlaceField(i, {}, false);
    if (!cover) {
        float y = kHeader;
        if (app->books.empty() && app->imports.empty()) {
            DrawEmpty(main, height);
        } else {
            if (!app->url.empty())
                y = DrawServer(y, main);
            DrawGrid(y + 4, main, height, budget);
        }
        DrawHeader(main);
    }
    if (panel)
        DrawPanel(cover ? 0 : main, width, height, budget);
    if (app->dropping) {
        Fill(Rect(8, 8, width - 8, height - 8), 12, app->theme.accentSoft);
        Stroke(Rect(8, 8, width - 8, height - 8), 12, app->theme.accent, 2);
    }
    if (!app->toast.empty()) {
        const float w = std::min(width - 32, Width(app->toast, app->bold.Get()) + 40), x = (main - w) / 2;
        auto r = Rect(std::max(16.f, x), height - 64, std::max(16.f, x) + w, height - 24);
        Fill(r, 10, app->theme.ink);
        Text(app->toast, app->bold.Get(), Rect(r.left + 20, r.top, r.right - 18, r.bottom), app->theme.bg, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void Paint() {
    PAINTSTRUCT ps;
    BeginPaint(app->hwnd, &ps);
    RECT rc;
    GetClientRect(app->hwnd, &rc);
    if (!app->target) {
        app->d2d->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), app->dpi, app->dpi),
            D2D1::HwndRenderTargetProperties(app->hwnd, D2D1::SizeU(UINT32(rc.right), UINT32(rc.bottom))), &app->target);
        if (app->target)
            app->target->CreateSolidColorBrush(D2D1::ColorF(0), &app->brush);
    }
    if (app->target && app->brush) {
        app->target->BeginDraw();
        Draw(app->target.Get(), Dip(rc.right), Dip(rc.bottom));
        if (app->target->EndDraw() == D2DERR_RECREATE_TARGET) {
            DropTarget();
            InvalidateRect(app->hwnd, nullptr, FALSE);
        }
    }
    EndPaint(app->hwnd, &ps);
}

} // namespace velin::ui
