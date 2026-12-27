#pragma once
// Copie des livres vers un dossier, une carte SD ou une liseuse USB.
#include "core/library.h"

namespace velin {

struct Volume {
    std::wstring name, path;
};
std::vector<Volume> RemovableVolumes();

struct ExportReport {
    int copied = 0;
    std::vector<std::wstring> conflicts; // un fichier différent porte déjà ce nom : rien n'est remplacé sans accord
};
ExportReport ExportBooks(const Library& library, const std::vector<std::wstring>& ids, const std::wstring& dir, bool replace,
                         const CancelFlag& cancel);

} // namespace velin
