#include <windows.h>

#include <objbase.h>
#include <shellapi.h>

#include "ui/app.h"
#include "ui/update.h"

// Velin.exe [livre…] : importe les fichiers donnés, dans la fenêtre déjà ouverte s'il y en a une.
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::vector<std::wstring> files;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) {
            wchar_t full[32768];
            if (GetFullPathNameW(argv[i], DWORD(std::size(full)), full, nullptr))
                files.push_back(full);
        }
        LocalFree(argv);
    }
    int code = velin::ui::Run(files);
    update::LaunchInstaller();
    CoUninitialize();
    return code;
}
