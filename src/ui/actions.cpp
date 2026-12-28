// Ce que font les boutons : import, édition, export, serveur.
#include <windows.h>

#include <commctrl.h>
#include <shobjidl.h>

#include <algorithm>
#include <filesystem>

#include "ui/app.h"
#include "ui/update.h"

namespace velin::ui {
namespace {

// Exécute `job` et rend le message d'erreur éventuel, ou rien. Une annulation reste silencieuse.
template <class F> bool Try(F&& job, std::wstring& error) {
    try {
        job();
        return true;
    } catch (const Error& e) {
        error = e.message;
    } catch (const Cancelled&) {
        error.clear();
    } catch (const std::bad_alloc&) {
        error = L"Mémoire insuffisante";
    } catch (...) {
        error = L"Erreur inattendue";
    }
    return false;
}

std::vector<std::wstring> Pick(const wchar_t* title, const COMDLG_FILTERSPEC* filter, FILEOPENDIALOGOPTIONS extra) {
    std::vector<std::wstring> out;
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return out;
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | extra | FOS_FORCEFILESYSTEM);
    dialog->SetTitle(title);
    if (filter)
        dialog->SetFileTypes(1, filter);
    ComPtr<IShellItemArray> items;
    if (FAILED(dialog->Show(app->hwnd)) || FAILED(dialog->GetResults(&items)))
        return out;
    DWORD count = 0;
    items->GetCount(&count);
    for (DWORD i = 0; i < count; ++i) {
        ComPtr<IShellItem> item;
        PWSTR path = nullptr;
        if (SUCCEEDED(items->GetItemAt(i, &item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            out.push_back(path);
        CoTaskMemFree(path);
    }
    return out;
}

int Ask(const std::wstring& question, const std::wstring& detail, const wchar_t* yes, const wchar_t* no, bool cancel) {
    TASKDIALOG_BUTTON buttons[] = {{IDYES, yes}, {IDNO, no}};
    TASKDIALOGCONFIG c{sizeof(c)};
    c.hwndParent = app->hwnd;
    c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    c.pszWindowTitle = L"Vélin";
    c.pszMainInstruction = question.c_str();
    c.pszContent = detail.c_str();
    c.pButtons = buttons;
    c.cButtons = 2;
    c.dwCommonButtons = cancel ? TDCBF_CANCEL_BUTTON : 0;
    int answer = IDCANCEL;
    TaskDialogIndirect(&c, &answer, nullptr, nullptr);
    return answer;
}

void Export(std::vector<std::wstring> ids, std::wstring dir, bool replace) {
    app->exporting = true;
    Toast(L"Export en cours…");
    app->actions->Post([ids = std::move(ids), dir, replace] {
        ExportReport report;
        std::wstring error;
        const bool ok = Try([&] { report = ExportBooks(*app->library, ids, dir, replace, app->quitting); }, error);
        OnUi([=] {
            app->exporting = false;
            if (!ok) {
                Toast(error);
                return;
            }
            const size_t n = report.conflicts.size();
            if (n && Ask(n > 1 ? std::to_wstring(n) + L" fichiers existent déjà" : L"Un fichier existe déjà",
                         L"Des fichiers différents portent déjà le même nom à cet emplacement.", L"Remplacer", L"Garder", false) == IDYES) {
                Export(report.conflicts, dir, true);
                return;
            }
            Toast(report.copied > 1 ? std::to_wstring(report.copied) + L" livres exportés"
                  : report.copied   ? L"Livre exporté"
                  : n               ? L"Rien n'a été remplacé"
                                    : L"Déjà à jour");
        });
    });
    Refresh();
}

} // namespace

void OnUi(std::function<void()> work) {
    {
        std::lock_guard lock(app->mu);
        app->results.push_back(std::move(work));
    }
    PostMessageW(app->hwnd, kResult, 0, 0);
}

const Book* Selected() {
    for (const auto& b : app->books)
        if (b.id == app->selected)
            return &b;
    return nullptr;
}

Meta FieldValues() {
    std::wstring v[3];
    for (int i = 0; i < 3; ++i) {
        v[i].resize(size_t(GetWindowTextLengthW(app->fields[i])) + 1);
        v[i].resize(size_t(GetWindowTextW(app->fields[i], v[i].data(), int(v[i].size()))));
    }
    return {v[0], v[1], v[2]};
}

bool Changed() {
    const Book* b = Selected();
    return b && (!app->newCover.empty() || FieldValues() != Meta{b->title, b->author, b->isbn});
}

void AddFiles(const std::vector<std::wstring>& paths) {
    std::vector<std::wstring> files;
    for (const auto& p : paths) {
        if (!IsDir(p)) {
            files.push_back(p);
            continue;
        }
        std::error_code ec; // un dossier déposé : ses livres, sans descendre plus bas
        for (const auto& e : std::filesystem::directory_iterator(p, ec)) {
            auto ext = Lower(e.path().extension().wstring());
            if (ext == L".epub" || ext == L".pdf" || ext == L".cbz")
                files.push_back(e.path().wstring());
        }
    }
    if (files.empty() && !paths.empty())
        Toast(L"Aucun EPUB, PDF ou CBZ dans ce dossier");
    for (const auto& path : files) {
        // Déjà en cours : pas de doublon. En erreur : nouvel essai.
        auto same = std::find_if(app->imports.begin(), app->imports.end(), [&](const auto& i) { return Lower(i->path) == Lower(path); });
        if (same != app->imports.end()) {
            if ((*same)->error.empty())
                continue;
            app->imports.erase(same);
        }
        auto job = std::make_shared<Import>();
        job->path = path;
        job->name = std::filesystem::path(path).filename().wstring();
        app->imports.push_back(job);
        app->importer->Post([job] {
            std::wstring error;
            bool cancelled = *job->cancel;
            bool ok = !cancelled && Try([&] {
                int shown = -1;
                app->library->Import(job->path, [&](int percent) {
                    if (percent == shown)
                        return;
                    shown = percent;
                    OnUi([job, percent] { job->percent = std::max(1, percent); });
                }, *job->cancel);
            }, error);
            OnUi([job, ok, error] {
                if (!ok && !error.empty()) {
                    job->error = error;
                    return;
                }
                std::erase(app->imports, job);
                app->books = app->library->List();
            });
        });
    }
    Refresh();
}

void PickFiles() {
    const COMDLG_FILTERSPEC filter{L"Livres (EPUB, PDF, CBZ)", L"*.epub;*.pdf;*.cbz"};
    if (auto files = Pick(L"Ajouter des livres", &filter, FOS_ALLOWMULTISELECT); !files.empty())
        AddFiles(files);
}

void StopImport(int index) {
    if (index < 0 || size_t(index) >= app->imports.size())
        return;
    auto job = app->imports[size_t(index)];
    *job->cancel = true;
    if (!job->error.empty() || !job->percent) // rien ne tourne : retiré tout de suite
        std::erase(app->imports, job);
    Refresh();
}

void ToggleServer() {
    if (app->server->Running()) {
        app->server->Stop();
        app->url.clear();
    } else {
        std::wstring error;
        if (!Try([&] {
                std::string url = app->server->Start();
                MakeQr(url, app->qr);
                app->url = Widen(url);
            }, error))
            Toast(error);
    }
    app->scroll = 0;
    Refresh();
}

void CopyUrl() {
    if (!OpenClipboard(app->hwnd))
        return;
    EmptyClipboard();
    const size_t bytes = (app->url.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(h), app->url.c_str(), bytes);
        GlobalUnlock(h);
        if (!SetClipboardData(CF_UNICODETEXT, h))
            GlobalFree(h);
    }
    CloseClipboard();
    Toast(L"Adresse copiée");
}

void WithoutChanges(std::function<void()> then) {
    if (app->saving)
        return;
    if (Changed()) {
        int answer = Ask(L"Enregistrer les modifications ?", L"« " + Selected()->title + L" » a été modifié.", L"Enregistrer",
                         L"Ne pas enregistrer", true);
        if (answer == IDYES)
            SaveBook(then);
        if (answer != IDNO)
            return;
    }
    then();
}

void Select(const std::wstring& id) {
    if (id == app->selected)
        return;
    WithoutChanges([id] {
        app->selected = id;
        app->newCover.clear();
        app->error.clear();
        app->confirming = false;
        app->panelScroll = 0;
        FillFields();
        if (id.empty())
            SetFocus(app->hwnd);
        Refresh();
    });
}

void PickCover() {
    const COMDLG_FILTERSPEC filter{L"Images", L"*.jpg;*.jpeg;*.png;*.webp;*.bmp"};
    if (auto files = Pick(L"Choisir une couverture", &filter, 0); !files.empty()) {
        app->newCover = files[0];
        Refresh();
    }
}

void SaveBook(std::function<void()> then) {
    if (app->saving || !Changed())
        return;
    app->saving = true;
    app->error.clear();
    app->actions->Post([id = app->selected, meta = FieldValues(), cover = app->newCover, then] {
        std::wstring error;
        const bool ok = Try([&] { app->library->Update(id, meta, cover); }, error);
        OnUi([=] {
            app->saving = false;
            app->error = error;
            if (!ok)
                return;
            app->books = app->library->List();
            app->newCover.clear();
            FillFields();
            if (then)
                then();
            else
                Toast(L"Livre enregistré");
        });
    });
    Refresh();
}

void RemoveBook() {
    if (!app->confirming) {
        app->confirming = true;
        app->confirmingSince = GetTickCount64();
        Refresh();
        return;
    }
    // « Confirmer » prend la place de « Supprimer » : un double-clic ne doit pas suffire.
    if (GetTickCount64() - app->confirmingSince < GetDoubleClickTime())
        return;
    app->confirming = false;
    app->saving = true;
    app->actions->Post([id = app->selected] {
        std::wstring error;
        const bool ok = Try([&] { app->library->Remove(id); }, error);
        OnUi([=] {
            app->saving = false;
            app->error = error;
            if (!ok)
                return;
            app->selected.clear();
            app->newCover.clear();
            app->books = app->library->List();
            SetFocus(app->hwnd);
            Toast(L"Livre supprimé de la bibliothèque");
        });
    });
    Refresh();
}

constexpr update::Product kProduct{L"Vélin", L"Velin", VELIN_VERSION};

void WatchUpdates() {
    update::Watch(app->hwnd, kNewVersion, kProduct);
}

void SearchUpdate() {
    if (update::Check(app->hwnd, kProduct))
        WithoutChanges([] {
            update::InstallOnExit();
            DestroyWindow(app->hwnd);
        });
}

void MoreMenu(D2D1_RECT_F anchor) {
    HMENU menu = CreatePopupMenu();
    update::AddToMenu(menu, 1, 3, kProduct);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 2, L"Vélin " VELIN_VERSION);
    POINT p{Px(anchor.right), Px(anchor.bottom + 4)};
    ClientToScreen(app->hwnd, &p);
    const int pick = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN | TPM_TOPALIGN, p.x, p.y, app->hwnd, nullptr);
    DestroyMenu(menu);
    if (pick == 1)
        SearchUpdate();
    else if (pick == 3)
        update::SetDaily(kProduct, !update::Daily(kProduct));
}

void ExportMenu(std::vector<std::wstring> ids, D2D1_RECT_F anchor) {
    if (ids.empty() || app->exporting)
        return;
    auto volumes = RemovableVolumes();
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < volumes.size(); ++i)
        AppendMenuW(menu, MF_STRING, 100 + i, volumes[i].name.c_str());
    if (volumes.empty())
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 1, L"Aucune liseuse ni carte SD branchée");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 2, L"Choisir un dossier…");
    POINT p{Px(anchor.left), Px(anchor.bottom + 4)};
    ClientToScreen(app->hwnd, &p);
    UINT pick = UINT(TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, p.x, p.y, app->hwnd, nullptr));
    DestroyMenu(menu);
    std::wstring dir;
    if (pick >= 100 && pick - 100 < volumes.size())
        dir = volumes[pick - 100].path;
    else if (pick == 2)
        if (auto chosen = Pick(L"Exporter vers", nullptr, FOS_PICKFOLDERS); !chosen.empty())
            dir = chosen[0];
    if (!dir.empty())
        Export(std::move(ids), dir, false);
}

} // namespace velin::ui
