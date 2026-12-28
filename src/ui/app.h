#pragma once
#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/export.h"
#include "core/library.h"
#include "core/qr.h"
#include "core/server.h"

namespace velin::ui {

using Microsoft::WRL::ComPtr;

const std::wstring& WindowClass(); // propre à chaque bibliothèque
inline constexpr UINT kResult = WM_APP + 1; // un travail de fond est terminé
inline constexpr UINT kNewVersion = WM_APP + 2; // une nouvelle version est peut-être connue
inline constexpr UINT_PTR kToastTimer = 1, kTipTimer = 2;

// Mesures en DIP.
inline constexpr float kPad = 24, kHeader = 76, kPanel = 332, kField = 36, kButton = 36;

struct Theme {
    D2D1_COLOR_F bg, surface, hover, border, ink, muted, faint, accent, accentHover, accentInk, accentSoft, danger;
};

enum class Act {
    None,
    Add,
    ExportAll,
    ServerToggle,
    CopyUrl,
    Book,       // index : place dans `books`
    ImportStop, // index : place dans `imports`
    PanelClose,
    PanelCover,
    Field,      // index : 0 titre, 1 auteur, 2 ISBN
    PanelSave,
    PanelExport,
    PanelRemove,
    Menu,
    Update,
};

struct Hit {
    D2D1_RECT_F area;
    Act act;
    int index;
    std::wstring tip;
};

struct Import {
    std::wstring path, name, error;
    int percent = 0;
    std::shared_ptr<CancelFlag> cancel = std::make_shared<CancelFlag>(false);
};

// File de travaux exécutés dans l'ordre sur un fil dédié.
class Worker {
public:
    Worker();
    ~Worker();
    void Post(std::function<void()> job);

private:
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> jobs_;
    bool stop_ = false;
    std::thread thread_;
};

struct App {
    HWND hwnd = nullptr;
    HWND fields[3]{}; // vrais champs Windows : saisie, IME, annulation et lecteurs d'écran
    HFONT fieldFont = nullptr;
    HBRUSH fieldBrush = nullptr;
    HWND tooltip = nullptr;
    float dpi = 96;
    bool dark = false;
    Theme theme{};

    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<ID2D1HwndRenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteTextFormat> title, body, bold, caption, cover, big, glyph, bigGlyph;
    std::map<std::wstring, ComPtr<ID2D1Bitmap>> covers; // par chemin ; nul si illisible

    std::unique_ptr<Library> library;
    std::unique_ptr<Server> server;
    std::vector<Book> books;
    std::vector<std::shared_ptr<Import>> imports;
    std::wstring selected; // identifiant du livre ouvert dans le panneau
    std::wstring newCover; // image choisie, pas encore enregistrée
    std::wstring error;    // dans le panneau
    bool saving = false, confirming = false, exporting = false;
    ULONGLONG confirmingSince = 0;

    std::wstring url;
    QrCode qr{};

    float scroll = 0, contentHeight = 0, viewTop = 0; // grille
    int columns = 1;
    float panelScroll = 0, panelHeight = 0;
    bool dropping = false;
    std::vector<Hit> hits;
    Act hot = Act::None, down = Act::None, focus = Act::None;
    int hotIndex = -1, downIndex = -1, focusIndex = -1;
    bool showFocus = false; // anneau visible seulement au clavier
    std::wstring toast;

    std::mutex mu;
    std::deque<std::function<void()>> results; // à exécuter sur le fil de l'interface
    CancelFlag quitting{false};
    std::unique_ptr<Worker> importer, actions; // une conversion longue ne retarde pas un enregistrement
};
extern App* app;

inline float Dip(int px) {
    return px * 96.f / app->dpi;
}
inline int Px(float dip) {
    return int(dip * app->dpi / 96 + 0.5f);
}
inline D2D1_RECT_F Rect(float l, float t, float r, float b) {
    return D2D1::RectF(l, t, r, b);
}

// render.cpp
void CreateResources();
void ApplyTheme();
void DropTarget();
void Paint();
void Draw(ID2D1RenderTarget* target, float width, float height);
void ScrollTo(int book);

// actions.cpp
void OnUi(std::function<void()> work); // depuis un fil de travail
void AddFiles(const std::vector<std::wstring>& paths);
void PickFiles();
void StopImport(int index);
void ToggleServer();
void CopyUrl();
void Select(const std::wstring& id);             // vide : ferme le panneau
void WithoutChanges(std::function<void()> then); // propose d'abord d'enregistrer les modifications en cours
void PickCover();
void SaveBook(std::function<void()> then = {});
void RemoveBook();
void WatchUpdates();
void SearchUpdate();
void MoreMenu(D2D1_RECT_F anchor);
void ExportMenu(std::vector<std::wstring> ids, D2D1_RECT_F anchor);
const Book* Selected();
bool Changed();
Meta FieldValues();

// window.cpp
int Run(const std::vector<std::wstring>& files);
void Refresh();
void Toast(std::wstring text);
void PlaceField(int index, D2D1_RECT_F area, bool visible);
void FillFields();

} // namespace velin::ui
