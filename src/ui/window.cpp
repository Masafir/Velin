// Fenêtre, souris, clavier et cycle de vie.
#include <windows.h>

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>

#include "ui/app.h"

namespace velin::ui {

App* app = nullptr;

Worker::Worker() : thread_([this] {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock lock(mu_);
            cv_.wait(lock, [&] { return stop_ || !jobs_.empty(); });
            if (stop_)
                break;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        job();
    }
    CoUninitialize();
}) {}

Worker::~Worker() {
    {
        std::lock_guard lock(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    thread_.join();
}

void Worker::Post(std::function<void()> job) {
    {
        std::lock_guard lock(mu_);
        jobs_.push_back(std::move(job));
    }
    cv_.notify_all();
}

void Refresh() {
    InvalidateRect(app->hwnd, nullptr, FALSE);
}

void Toast(std::wstring text) {
    app->toast = std::move(text);
    SetTimer(app->hwnd, kToastTimer, 4000, nullptr);
    Refresh();
}

void FillFields() {
    const Book* b = Selected();
    const std::wstring* values[] = {b ? &b->title : nullptr, b ? &b->author : nullptr, b ? &b->isbn : nullptr};
    for (int i = 0; i < 3; ++i)
        SetWindowTextW(app->fields[i], values[i] ? values[i]->c_str() : L"");
}

void PlaceField(int index, D2D1_RECT_F area, bool visible) {
    HWND h = app->fields[index];
    if (visible) {
        RECT want{Px(area.left), Px(area.top), Px(area.right), Px(area.bottom)}, now;
        GetWindowRect(h, &now);
        MapWindowPoints(nullptr, app->hwnd, reinterpret_cast<POINT*>(&now), 2);
        if (!EqualRect(&want, &now))
            SetWindowPos(h, nullptr, want.left, want.top, want.right - want.left, want.bottom - want.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (visible != (IsWindowVisible(h) != FALSE))
        ShowWindow(h, visible ? SW_SHOWNA : SW_HIDE);
}

namespace {

std::wstring PlacementFile() {
    return DataDir() + L"\\fenetre.bin";
}

void MakeFieldFont() {
    if (app->fieldFont)
        DeleteObject(app->fieldFont);
    app->fieldFont = CreateFontW(-Px(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    for (HWND h : app->fields)
        SendMessageW(h, WM_SETFONT, WPARAM(app->fieldFont), TRUE);
}

void DarkTitle() {
    BOOL dark = app->dark;
    DwmSetWindowAttribute(app->hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    // Menus sombres : fonctions non documentées d'uxtheme, sans effet si elles manquent.
    if (HMODULE ux = GetModuleHandleW(L"uxtheme.dll")) {
        auto mode = reinterpret_cast<int(WINAPI*)(int)>(GetProcAddress(ux, MAKEINTRESOURCEA(135)));
        auto flush = reinterpret_cast<void(WINAPI*)()>(GetProcAddress(ux, MAKEINTRESOURCEA(136)));
        if (mode && flush) {
            mode(app->dark ? 2 : 3);
            flush();
        }
    }
}

const Hit* HitAt(float x, float y) {
    for (auto it = app->hits.rbegin(); it != app->hits.rend(); ++it) // le dernier dessiné est au-dessus
        if (x >= it->area.left && x < it->area.right && y >= it->area.top && y < it->area.bottom)
            return &*it;
    return nullptr;
}

const Hit* Find(Act act, int index) {
    for (const auto& h : app->hits)
        if (h.act == act && h.index == index)
            return &h;
    return nullptr;
}

std::vector<std::wstring> AllIds() {
    std::vector<std::wstring> ids;
    for (const auto& b : app->books)
        ids.push_back(b.id);
    return ids;
}

void Do(Act act, int index) {
    if (act != Act::PanelRemove && app->confirming) {
        app->confirming = false;
        Refresh();
    }
    const Hit* hit = Find(act, index);
    const auto area = hit ? hit->area : D2D1_RECT_F{};
    switch (act) {
    case Act::Add: PickFiles(); break;
    case Act::ExportAll: ExportMenu(AllIds(), area); break;
    case Act::ServerToggle: ToggleServer(); break;
    case Act::Menu: MoreMenu(area); break;
    case Act::Update: SearchUpdate(); break;
    case Act::CopyUrl: CopyUrl(); break;
    case Act::Book:
        if (size_t(index) < app->books.size()) {
            const auto id = app->books[size_t(index)].id;
            Select(id == app->selected ? L"" : id);
        }
        break;
    case Act::ImportStop: StopImport(index); break;
    case Act::PanelClose: Select(L""); break;
    case Act::PanelCover: PickCover(); break;
    case Act::Field: SetFocus(app->fields[index]); break;
    case Act::PanelSave: SaveBook(); break;
    case Act::PanelExport: ExportMenu({app->selected}, area); break;
    case Act::PanelRemove: RemoveBook(); break;
    default: break;
    }
}

void MoveFocus(bool back) {
    if (app->hits.empty())
        return;
    // Ordre de lecture : en-tête et grille d'abord, puis panneau, de haut en bas.
    std::vector<const Hit*> order;
    bool bookSeen = false;
    for (const auto& h : app->hits) {
        if (h.act == Act::Book) { // un seul arrêt pour la grille, parcourue ensuite aux flèches
            if (bookSeen)
                continue;
            bookSeen = true;
        }
        order.push_back(&h);
    }
    auto zone = [](const Hit* h) { return h->act >= Act::PanelClose ? 1 : 0; };
    std::stable_sort(order.begin(), order.end(), [&](const Hit* a, const Hit* b) {
        if (zone(a) != zone(b))
            return zone(a) < zone(b);
        return a->area.top != b->area.top ? a->area.top < b->area.top : a->area.left < b->area.left;
    });
    int at = -1;
    for (size_t i = 0; i < order.size(); ++i)
        if (order[i]->act == app->focus && (order[i]->index == app->focusIndex || app->focus == Act::Book))
            at = int(i);
    const int n = int(order.size());
    const Hit* next = order[size_t(at < 0 ? (back ? n - 1 : 0) : (at + (back ? n - 1 : 1)) % n)];
    app->focus = next->act;
    app->focusIndex = next->index;
    app->showFocus = true;
    if (next->act == Act::Field) {
        SetFocus(app->fields[next->index]);
        SendMessageW(app->fields[next->index], EM_SETSEL, 0, -1);
    } else {
        SetFocus(app->hwnd);
    }
    Refresh();
}

void MoveBook(int step) {
    if (app->books.empty())
        return;
    int at = app->focus == Act::Book ? app->focusIndex + step : 0;
    if (at < 0 || at >= int(app->books.size()))
        return;
    app->focus = Act::Book;
    app->focusIndex = at;
    app->showFocus = true;
    ScrollTo(at);
    Refresh();
}

bool Shortcut(WPARAM key) { // communs à la fenêtre et aux champs
    const bool ctrl = GetKeyState(VK_CONTROL) < 0;
    if (key == VK_TAB && !ctrl)
        MoveFocus(GetKeyState(VK_SHIFT) < 0);
    else if (ctrl && key == 'O')
        PickFiles();
    else if (ctrl && key == 'S')
        SaveBook();
    else if (ctrl && key == 'E')
        ExportMenu(AllIds(), Rect(kPad, 0, kPad, 60));
    else if (key == VK_ESCAPE)
        Select(L"");
    else
        return false;
    return true;
}

LRESULT CALLBACK FieldProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    switch (msg) {
    case WM_KEYDOWN:
        if (wp == VK_RETURN) {
            SaveBook();
            return 0;
        }
        if (Shortcut(wp))
            return 0;
        break;
    case WM_CHAR: // déjà traités : pas de bip
        if (wp == VK_TAB || wp == VK_RETURN || wp == VK_ESCAPE || wp == 15 || wp == 19 || wp == 5)
            return 0;
        break;
    case WM_SETFOCUS:
        app->focus = Act::Field;
        app->focusIndex = int(id);
        Refresh();
        break;
    case WM_KILLFOCUS: Refresh(); break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void ShowTip(const Hit* hit) {
    TOOLINFOW ti{sizeof(ti)};
    ti.hwnd = app->hwnd;
    ti.uId = 1;
    SendMessageW(app->tooltip, TTM_POP, 0, 0);
    static std::wstring text;
    text = hit ? hit->tip : L"";
    ti.lpszText = text.data();
    if (hit)
        ti.rect = {Px(hit->area.left), Px(hit->area.top), Px(hit->area.right), Px(hit->area.bottom)};
    SendMessageW(app->tooltip, TTM_NEWTOOLRECTW, 0, LPARAM(&ti));
    SendMessageW(app->tooltip, TTM_UPDATETIPTEXTW, 0, LPARAM(&ti));
}

void CreateChildren(HWND hwnd) {
    const auto instance = GetModuleHandleW(nullptr);
    const wchar_t* names[] = {L"Titre", L"Auteur", L"ISBN"};
    for (int i = 0; i < 3; ++i) {
        // Une étiquette invisible juste avant donne son nom au champ dans les lecteurs d'écran.
        CreateWindowExW(0, L"STATIC", names[i], WS_CHILD, 0, 0, 0, 0, hwnd, nullptr, instance, nullptr);
        app->fields[i] = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, hwnd, HMENU(INT_PTR(10 + i)), instance, nullptr);
        SendMessageW(app->fields[i], EM_SETLIMITTEXT, 500, 0);
        SetWindowSubclass(app->fields[i], FieldProc, UINT_PTR(i), 0);
    }
    app->tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX, 0, 0, 0, 0, hwnd, nullptr, instance, nullptr);
    SendMessageW(app->tooltip, TTM_SETMAXTIPWIDTH, 0, 360);
    TOOLINFOW ti{sizeof(ti)};
    ti.uFlags = TTF_SUBCLASS;
    ti.hwnd = hwnd;
    ti.uId = 1;
    ti.lpszText = const_cast<LPWSTR>(L"");
    SendMessageW(app->tooltip, TTM_ADDTOOLW, 0, LPARAM(&ti));
}

// Glisser-déposer avec retour visuel pendant le survol.
class DropFiles : public IDropTarget {
public:
    HRESULT __stdcall QueryInterface(REFIID id, void** out) override {
        *out = id == IID_IUnknown || id == IID_IDropTarget ? this : nullptr;
        return *out ? S_OK : E_NOINTERFACE;
    }
    ULONG __stdcall AddRef() override { // durée de vie : celle du programme
        return 1;
    }
    ULONG __stdcall Release() override {
        return 1;
    }
    HRESULT __stdcall DragEnter(IDataObject* data, DWORD, POINTL, DWORD* effect) override {
        FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        app->dropping = data->QueryGetData(&f) == S_OK;
        Refresh();
        return DragOver(0, {}, effect);
    }
    HRESULT __stdcall DragOver(DWORD, POINTL, DWORD* effect) override {
        *effect = app->dropping ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        return S_OK;
    }
    HRESULT __stdcall DragLeave() override {
        app->dropping = false;
        Refresh();
        return S_OK;
    }
    HRESULT __stdcall Drop(IDataObject* data, DWORD, POINTL, DWORD* effect) override {
        DragOver(0, {}, effect);
        app->dropping = false;
        FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM medium{};
        std::vector<std::wstring> files;
        if (SUCCEEDED(data->GetData(&f, &medium))) {
            auto drop = static_cast<HDROP>(medium.hGlobal);
            for (UINT i = 0, n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0); i < n; ++i) {
                std::wstring path(size_t(DragQueryFileW(drop, i, nullptr, 0)) + 1, L'\0');
                path.resize(DragQueryFileW(drop, i, path.data(), UINT(path.size())));
                files.push_back(path);
            }
            ReleaseStgMedium(&medium);
        }
        AddFiles(files);
        return S_OK;
    }
};

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        app->hwnd = hwnd;
        app->dpi = float(GetDpiForWindow(hwnd));
        CreateChildren(hwnd);
        MakeFieldFont();
        DarkTitle();
        return 0;
    case WM_PAINT: Paint(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (app->target)
            app->target->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
        Refresh();
        return 0;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {Px(460), Px(420)};
        return 0;
    case WM_DPICHANGED: {
        app->dpi = float(HIWORD(wp));
        if (app->target)
            app->target->SetDpi(app->dpi, app->dpi);
        MakeFieldFont();
        auto* r = reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        ApplyTheme();
        DarkTitle();
        for (HWND h : app->fields)
            InvalidateRect(h, nullptr, TRUE);
        Refresh();
        return 0;
    case WM_CTLCOLOREDIT: {
        const auto &ink = app->theme.ink, &bg = app->theme.bg;
        SetTextColor(HDC(wp), RGB(int(ink.r * 255 + .5f), int(ink.g * 255 + .5f), int(ink.b * 255 + .5f)));
        SetBkColor(HDC(wp), RGB(int(bg.r * 255 + .5f), int(bg.g * 255 + .5f), int(bg.b * 255 + .5f)));
        return LRESULT(app->fieldBrush);
    }
    case WM_COMMAND:
        if (HIWORD(wp) == EN_CHANGE) {
            app->error.clear();
            Refresh();
        }
        return 0;
    case WM_MOUSEMOVE: {
        const Hit* hit = HitAt(Dip(GET_X_LPARAM(lp)), Dip(GET_Y_LPARAM(lp)));
        Act act = hit ? hit->act : Act::None;
        int index = hit ? hit->index : -1;
        if (act != app->hot || index != app->hotIndex) {
            app->hot = act;
            app->hotIndex = index;
            ShowTip(hit);
            Refresh();
        }
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        app->hot = Act::None;
        app->hotIndex = -1;
        Refresh();
        return 0;
    case WM_SETCURSOR:
        if (HWND(wp) == hwnd && LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, app->hot == Act::None ? IDC_ARROW : app->hot == Act::Field ? IDC_IBEAM : IDC_HAND));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN: {
        const Hit* hit = HitAt(Dip(GET_X_LPARAM(lp)), Dip(GET_Y_LPARAM(lp)));
        app->down = hit ? hit->act : Act::None;
        app->downIndex = hit ? hit->index : -1;
        app->showFocus = false;
        if (app->down != Act::Field)
            SetFocus(hwnd);
        app->focus = app->down;
        app->focusIndex = app->downIndex;
        SetCapture(hwnd);
        Refresh();
        return 0;
    }
    case WM_LBUTTONUP: {
        ReleaseCapture();
        const Hit* hit = HitAt(Dip(GET_X_LPARAM(lp)), Dip(GET_Y_LPARAM(lp)));
        if (hit && hit->act == app->down && hit->index == app->downIndex)
            Do(hit->act, hit->index);
        else if (app->confirming)
            Do(Act::None, 0);
        app->down = Act::None;
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &p);
        RECT rc;
        GetClientRect(hwnd, &rc);
        const float width = Dip(rc.right), delta = -GET_WHEEL_DELTA_WPARAM(wp) * 100.f / WHEEL_DELTA;
        const bool panel = Selected() && (width < 720 || Dip(p.x) > width - kPanel);
        (panel ? app->panelScroll : app->scroll) += delta;
        Refresh();
        return 0;
    }
    case WM_KEYDOWN:
        if (Shortcut(wp))
            return 0;
        switch (wp) {
        case VK_RETURN:
        case VK_SPACE:
            if (app->showFocus && Find(app->focus, app->focusIndex))
                Do(app->focus, app->focusIndex);
            return 0;
        case VK_LEFT: MoveBook(-1); return 0;
        case VK_RIGHT: MoveBook(1); return 0;
        case VK_UP: MoveBook(-app->columns); return 0;
        case VK_DOWN: MoveBook(app->columns); return 0;
        case VK_PRIOR: app->scroll -= 500; Refresh(); return 0;
        case VK_NEXT: app->scroll += 500; Refresh(); return 0;
        case VK_HOME: app->scroll = 0; Refresh(); return 0;
        case VK_END: app->scroll = app->contentHeight; Refresh(); return 0;
        }
        break;
    case WM_TIMER:
        if (wp == kToastTimer) {
            KillTimer(hwnd, kToastTimer);
            app->toast.clear();
            Refresh();
        }
        return 0;
    case kNewVersion: Refresh(); return 0;
    case kResult: {
        for (;;) {
            std::function<void()> work;
            {
                std::lock_guard lock(app->mu);
                if (app->results.empty())
                    break;
                work = std::move(app->results.front());
                app->results.pop_front();
            }
            work();
        }
        Refresh();
        return 0;
    }
    case WM_COPYDATA: { // seconde ouverture : les fichiers arrivent ici, séparés par des zéros
        auto* data = reinterpret_cast<COPYDATASTRUCT*>(lp);
        std::wstring_view all(static_cast<const wchar_t*>(data->lpData), data->cbData / sizeof(wchar_t));
        auto files = std::make_shared<std::vector<std::wstring>>();
        while (!all.empty()) {
            size_t end = std::min(all.find(L'\0'), all.size());
            if (end)
                files->emplace_back(all.substr(0, end));
            all.remove_prefix(std::min(end + 1, all.size()));
        }
        OnUi([files] { AddFiles(*files); });
        return TRUE;
    }
    case WM_CLOSE:
        WithoutChanges([hwnd] { DestroyWindow(hwnd); });
        return 0;
    case WM_DESTROY: {
        WINDOWPLACEMENT place{sizeof(place)};
        if (GetWindowPlacement(hwnd, &place))
            WriteFileAtomic(PlacementFile(), std::string_view(reinterpret_cast<char*>(&place), sizeof(place)));
        RevokeDragDrop(hwnd);
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool SendToRunning(const std::vector<std::wstring>& files) {
    HWND other = nullptr;
    for (int i = 0; i < 50 && !other; ++i) { // l'autre fenêtre est peut-être en train de s'ouvrir
        other = FindWindowW(WindowClass().c_str(), nullptr);
        if (!other)
            Sleep(50);
    }
    if (!other)
        return false;
    std::wstring all;
    for (const auto& f : files)
        all += f + L'\0';
    if (!all.empty()) {
        COPYDATASTRUCT data{1, DWORD(all.size() * sizeof(wchar_t)), all.data()};
        SendMessageTimeoutW(other, WM_COPYDATA, 0, LPARAM(&data), SMTO_ABORTIFHUNG, 5000, nullptr);
    }
    if (IsIconic(other))
        ShowWindow(other, SW_RESTORE);
    SetForegroundWindow(other);
    return true;
}

} // namespace

// Une instance lancée avec VELIN_DATA ne doit pas envoyer ses fichiers à la vraie bibliothèque.
const std::wstring& WindowClass() {
    static const std::wstring name = [] {
        std::wstring n = L"VelinWindow";
        if (GetEnvironmentVariableW(L"VELIN_DATA", nullptr, 0) > 0) {
            uint32_t hash = 2166136261u;
            for (wchar_t c : Lower(DataDir()))
                hash = (hash ^ c) * 16777619u;
            n += L"-" + std::to_wstring(hash);
        }
        return n;
    }();
    return name;
}

int Run(const std::vector<std::wstring>& files) {
    // Une seule fenêtre : deux processus se marcheraient dessus dans la bibliothèque.
    HANDLE single = CreateMutexW(nullptr, TRUE, (L"Local\\" + WindowClass()).c_str());
    if (GetLastError() == ERROR_ALREADY_EXISTS && SendToRunning(files))
        return 0;

    OleInitialize(nullptr);
    App instance;
    app = &instance;
    try {
        app->library = std::make_unique<Library>(DataDir());
    } catch (const Error& e) {
        MessageBoxW(nullptr, (e.message + L"\n" + DataDir()).c_str(), L"Vélin", MB_ICONERROR);
        return 1;
    }
    app->server = std::make_unique<Server>(*app->library);
    app->books = app->library->List();
    LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&controls);
    CreateResources();
    ApplyTheme();

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    wc.hIconSm = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                               GetSystemMetrics(SM_CYSMICON), 0));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = WindowClass().c_str();
    RegisterClassExW(&wc);
    const float scale = GetDpiForSystem() / 96.f;
    if (!CreateWindowExW(0, WindowClass().c_str(), L"Vélin", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, int(1160 * scale),
                         int(780 * scale), nullptr, nullptr, wc.hInstance, nullptr))
        return 1;
    static DropFiles drop;
    RegisterDragDrop(app->hwnd, &drop);
    app->importer = std::make_unique<Worker>();
    app->actions = std::make_unique<Worker>();

    std::string saved;
    WINDOWPLACEMENT place{};
    if (ReadFileBytes(PlacementFile(), saved) && saved.size() == sizeof(place)) {
        memcpy(&place, saved.data(), sizeof(place));
        place.length = sizeof(place);
        if (place.showCmd != SW_SHOWMAXIMIZED)
            place.showCmd = SW_SHOWNORMAL;
        if (MonitorFromRect(&place.rcNormalPosition, MONITOR_DEFAULTTONULL))
            SetWindowPlacement(app->hwnd, &place);
    }
    ShowWindow(app->hwnd, place.showCmd == SW_SHOWMAXIMIZED ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    WatchUpdates();
    if (app->library->Repaired())
        Toast(L"L'index de la bibliothèque était abîmé : il a été reconstruit");
    if (!files.empty())
        AddFiles(files);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    // Conversions et exports en cours : interrompus proprement, sans laisser de fichier à moitié écrit.
    app->quitting = true;
    for (const auto& i : app->imports)
        *i->cancel = true;
    app->importer.reset();
    app->actions.reset();
    app->server.reset();
    DropTarget();
    CloseHandle(single);
    OleUninitialize();
    return int(msg.wParam);
}

} // namespace velin::ui
