#include "core/util.h"

#include <shlobj.h>

#include <algorithm>
#include <filesystem>

namespace velin {

std::wstring Widen(std::string_view s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string Narrow(std::wstring_view w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring Lower(std::wstring s) {
    CharLowerBuffW(s.data(), DWORD(s.size()));
    return s;
}

bool IsSpace(wchar_t c) {
    return c == L' ' || (c >= 9 && c <= 13) || c == 0xA0 || c == 0x202F || (c >= 0x2000 && c <= 0x200A) || c == 0x3000;
}

std::wstring Trim(std::wstring_view s) {
    while (!s.empty() && IsSpace(s.front()))
        s.remove_prefix(1);
    while (!s.empty() && IsSpace(s.back()))
        s.remove_suffix(1);
    return std::wstring(s);
}

std::wstring Squeeze(std::wstring_view s) {
    std::wstring out;
    bool space = false;
    for (wchar_t c : s) {
        if (IsSpace(c)) {
            space = !out.empty();
            continue;
        }
        if (space)
            out += L' ';
        space = false;
        out += c;
    }
    return out;
}

std::wstring DataDir() {
    wchar_t custom[MAX_PATH * 4];
    DWORD n = GetEnvironmentVariableW(L"VELIN_DATA", custom, DWORD(std::size(custom)));
    if (n > 0 && n < std::size(custom))
        return custom;
    PWSTR path = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path)))
        dir = std::wstring(path) + L"\\Velin";
    CoTaskMemFree(path);
    return dir;
}

bool Exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool IsDir(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

HANDLE OpenShared(const std::wstring& path) {
    return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
}

bool ReadFileBytes(const std::wstring& path, std::string& out) {
    Handle f(OpenShared(path));
    LARGE_INTEGER size{};
    if (!f || !GetFileSizeEx(f.Get(), &size) || size.QuadPart >= (1LL << 31))
        return false;
    out.resize(size_t(size.QuadPart));
    for (size_t done = 0; done < out.size();) {
        DWORD read = 0, chunk = DWORD(std::min<size_t>(out.size() - done, 1 << 24));
        if (!ReadFile(f.Get(), out.data() + done, chunk, &read, nullptr) || !read)
            return false;
        done += read;
    }
    return true;
}

bool ReplaceWith(const std::wstring& from, const std::wstring& to) {
    {
        Handle f(CreateFileW(from.c_str(), DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (f) {
            size_t bytes = to.size() * sizeof(wchar_t);
            std::string buffer(sizeof(FILE_RENAME_INFO) + bytes + sizeof(wchar_t), '\0');
            auto* info = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
            info->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
            info->FileNameLength = DWORD(bytes);
            memcpy(info->FileName, to.data(), bytes);
            if (SetFileInformationByHandle(f.Get(), FileRenameInfoEx, info, DWORD(buffer.size())))
                return true;
        }
    }
    // FAT et exFAT (cartes SD, liseuses) ne connaissent pas la méthode ci-dessus.
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

bool WriteFileAtomic(const std::wstring& path, std::string_view bytes) {
    std::wstring tmp = path + L".tmp";
    bool ok = false;
    {
        Handle f(CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!f)
            return false;
        ok = true;
        for (size_t done = 0; ok && done < bytes.size();) {
            DWORD written = 0, chunk = DWORD(std::min<size_t>(bytes.size() - done, 1 << 24));
            ok = WriteFile(f.Get(), bytes.data() + done, chunk, &written, nullptr) && written == chunk;
            done += written;
        }
        ok = ok && FlushFileBuffers(f.Get());
    }
    if (ok && ReplaceWith(tmp, path))
        return true;
    DeleteFileW(tmp.c_str());
    return false;
}

std::wstring Stamp() {
    static std::atomic<unsigned long long> last{0};
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    unsigned long long now = (ULONGLONG(ft.dwHighDateTime) << 32) | ft.dwLowDateTime, before = last.load();
    do
        now = std::max(now, before + 1);
    while (!last.compare_exchange_weak(before, now));
    wchar_t buf[24];
    swprintf_s(buf, L"%llx", now);
    return buf;
}

} // namespace velin
