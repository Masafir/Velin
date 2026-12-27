#pragma once
#include <windows.h>

#include <atomic>
#include <functional>
#include <string>
#include <string_view>

namespace velin {

// Erreur destinée à l'utilisateur : le message est affiché tel quel.
struct Error {
    std::wstring message;
};
// Traitement interrompu à la demande de l'utilisateur ou à la fermeture.
struct Cancelled {};

using CancelFlag = std::atomic<bool>;
using Progress = std::function<void(int percent)>;

std::wstring Widen(std::string_view utf8);
std::string Narrow(std::wstring_view s);
std::wstring Lower(std::wstring s);
bool IsSpace(wchar_t c); // espaces insécables comprises
std::wstring Trim(std::wstring_view s);
std::wstring Squeeze(std::wstring_view s); // Trim, et une seule espace entre les mots

// Dossier des données : %LOCALAPPDATA%\Velin, ou la variable VELIN_DATA (tests).
std::wstring DataDir();
bool Exists(const std::wstring& path);
bool IsDir(const std::wstring& path);
bool ReadFileBytes(const std::wstring& path, std::string& out);
bool WriteFileAtomic(const std::wstring& path, std::string_view bytes);
// Remplace `to`, même si le serveur est en train de l'envoyer (sémantique POSIX).
bool ReplaceWith(const std::wstring& from, const std::wstring& to);
std::wstring Stamp(); // identifiant unique, croissant

class Handle {
public:
    explicit Handle(HANDLE h = INVALID_HANDLE_VALUE) : h_(h) {}
    ~Handle() {
        Close();
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const {
        return h_ != INVALID_HANDLE_VALUE;
    }
    HANDLE Get() const {
        return h_;
    }
    void Close() {
        if (h_ != INVALID_HANDLE_VALUE)
            CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
    }

private:
    HANDLE h_;
};
// Lecture partagée : le fichier peut être remplacé ou supprimé pendant ce temps.
HANDLE OpenShared(const std::wstring& path);

} // namespace velin
