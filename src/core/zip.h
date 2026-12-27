#pragma once
// Lecture et écriture d'archives ZIP (EPUB, CBZ), au plus 4 Go.
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "core/util.h"

namespace velin {

struct ZipEntry {
    std::string name;
    uint16_t flags = 0, method = 0, time = 0, date = 0x21;
    uint32_t crc = 0, packed = 0, size = 0, attributes = 0, offset = 0;
};

class ZipReader {
public:
    explicit ZipReader(const std::wstring& path); // lève Error si l'archive est abîmée
    int Find(std::string_view name) const;
    std::string Read(int index) const; // décompresse et vérifie la somme de contrôle
    std::string Raw(int index) const;  // contenu tel qu'il est stocké
    std::vector<ZipEntry> entries;

private:
    std::string At(uint64_t offset, size_t size) const;
    Handle file_;
};

class ZipWriter {
public:
    explicit ZipWriter(const std::wstring& path);
    ~ZipWriter(); // efface le fichier si Finish n'a pas été appelé
    void Add(const std::string& name, std::string_view data, bool compress);
    void Copy(const ZipReader& from, int index);
    void Finish();

private:
    void Put(std::string_view bytes);
    void Entry(ZipEntry e, std::string_view packed);
    Handle file_;
    std::wstring path_;
    std::vector<ZipEntry> entries_;
    uint64_t at_ = 0;
    bool done_ = false;
};

// Remplace ou ajoute des entrées ; toutes les autres sont copiées telles quelles.
void RewriteZip(const std::wstring& path, std::map<std::string, std::string> changes);

} // namespace velin
