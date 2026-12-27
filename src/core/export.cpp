#include "core/export.h"

#include <algorithm>

namespace velin {
namespace {

bool SameContent(const std::wstring& a, const std::wstring& b) {
    Handle x(OpenShared(a)), y(OpenShared(b));
    LARGE_INTEGER n{}, m{};
    if (!x || !y || !GetFileSizeEx(x.Get(), &n) || !GetFileSizeEx(y.Get(), &m) || n.QuadPart != m.QuadPart)
        return false;
    std::vector<char> p(1 << 18), q(1 << 18);
    for (;;) {
        DWORD r = 0, s = 0;
        if (!ReadFile(x.Get(), p.data(), DWORD(p.size()), &r, nullptr) || !ReadFile(y.Get(), q.data(), DWORD(q.size()), &s, nullptr) ||
            r != s || memcmp(p.data(), q.data(), r) != 0)
            return false;
        if (!r)
            return true;
    }
}

void Copy(const std::wstring& from, const std::wstring& to, const CancelFlag& cancel) {
    const std::wstring tmp = to + L".velin-tmp";
    DWORD error = 0;
    {
        Handle in(OpenShared(from));
        Handle out(CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!in || !out)
            error = GetLastError() ? GetLastError() : ERROR_OPEN_FAILED;
        std::vector<char> buffer(1 << 20);
        while (!error) {
            DWORD read = 0, written = 0;
            if (cancel) {
                error = ERROR_CANCELLED;
            } else if (!ReadFile(in.Get(), buffer.data(), DWORD(buffer.size()), &read, nullptr)) {
                error = GetLastError();
            } else if (!read) {
                // Écrit réellement sur la carte avant d'annoncer la fin.
                if (!FlushFileBuffers(out.Get()))
                    error = GetLastError();
                break;
            } else if (!WriteFile(out.Get(), buffer.data(), read, &written, nullptr) || written != read) {
                error = GetLastError() ? GetLastError() : ERROR_DISK_FULL;
            }
        }
    }
    if (!error && !ReplaceWith(tmp, to))
        error = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
    if (!error)
        return;
    DeleteFileW(tmp.c_str());
    switch (error) {
    case ERROR_CANCELLED: throw Cancelled{};
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL: throw Error{L"Espace insuffisant à cet emplacement"};
    case ERROR_ACCESS_DENIED:
    case ERROR_WRITE_PROTECT: throw Error{L"Écriture refusée à cet emplacement"};
    case ERROR_NOT_READY:
    case ERROR_DEV_NOT_EXIST:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_NO_SUCH_DEVICE: throw Error{L"L'appareil a été débranché"};
    default: throw Error{L"Export impossible (erreur " + std::to_wstring(error) + L")"};
    }
}

} // namespace

std::vector<Volume> RemovableVolumes() {
    std::vector<Volume> out;
    DWORD before = 0;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, &before); // un lecteur de cartes vide n'ouvre pas de message
    DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        std::wstring root = std::wstring(1, wchar_t(L'A' + i)) + L":\\";
        if (!(drives & (1u << i)) || GetDriveTypeW(root.c_str()) != DRIVE_REMOVABLE)
            continue;
        wchar_t label[MAX_PATH + 1] = L"";
        if (!GetVolumeInformationW(root.c_str(), label, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0))
            continue; // vide
        out.push_back({(label[0] ? std::wstring(label) : L"Disque amovible") + L" (" + root.substr(0, 2) + L")", root});
    }
    SetThreadErrorMode(before, nullptr);
    return out;
}

ExportReport ExportBooks(const Library& library, const std::vector<std::wstring>& ids, const std::wstring& dir, bool replace,
                         const CancelFlag& cancel) {
    if (!IsDir(dir))
        throw Error{L"Emplacement introuvable"};
    ExportReport report;
    for (const auto& [book, name] : library.Named()) {
        if (std::find(ids.begin(), ids.end(), book.id) == ids.end())
            continue;
        const std::wstring from = library.File(book), to = dir + (dir.back() == L'\\' ? L"" : L"\\") + name;
        if (Exists(to)) {
            if (SameContent(from, to))
                continue;
            if (!replace) {
                report.conflicts.push_back(book.id);
                continue;
            }
        }
        Copy(from, to, cancel);
        ++report.copied;
    }
    return report;
}

} // namespace velin
