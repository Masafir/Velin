#pragma once
// Bibliothèque : un dossier par livre (fichier et vignette) et un index library.json.
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "core/book.h"

namespace velin {

struct Book {
    std::wstring id, title, author, isbn;
    bool comic = false;  // CBZ, sinon EPUB
    std::wstring cover;  // nom de la vignette, renouvelé à chaque changement ; vide si absente
    const wchar_t* Extension() const {
        return comic ? L"cbz" : L"epub";
    }
};

class Library {
public:
    // Un index abîmé est mis de côté et reconstruit d'après les livres eux-mêmes.
    explicit Library(std::wstring dir);
    bool Repaired() const {
        return repaired_;
    }

    std::vector<Book> List() const;                              // triée par titre
    std::vector<std::pair<Book, std::wstring>> Named() const;    // avec un nom de fichier lisible et unique
    std::wstring File(const Book& b) const;
    std::wstring CoverFile(const Book& b) const;
    // Livre au format demandé, converti au besoin et gardé jusqu'à ClearConverted. Une conversion à la fois.
    std::wstring InFormat(const Book& b, const std::string& format, const CancelFlag& cancel) const;
    void ClearConverted() const;

    // Toutes lèvent Error. L'original n'est jamais modifié.
    Book Import(const std::wstring& source, const Progress& progress, const CancelFlag& cancel);
    Book Update(const std::wstring& id, Meta meta, const std::wstring& newCover);
    void Remove(const std::wstring& id);

private:
    std::wstring Folder(const std::wstring& id) const;
    std::wstring Thumbnail(const std::wstring& id, const Image& image) const;
    Book Find(const std::wstring& id) const;
    void Save(std::vector<Book> books); // verrou déjà pris
    void Rebuild();

    std::wstring dir_;
    std::vector<Book> books_;
    mutable std::mutex mu_;
    mutable std::mutex convert_;
    std::mutex update_; // une modification à la fois
    bool repaired_ = false;
};

} // namespace velin
