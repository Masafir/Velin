#include "core/library.h"

#include <algorithm>
#include <filesystem>
#include <set>

#include "core/formats.h"
#include "core/json.h"
#include "core/pdfbook.h"

namespace velin {
namespace fs = std::filesystem;
namespace {

constexpr int kCoverW = 1600, kCoverH = 2400, kThumb = 640;
constexpr const wchar_t* kOriginal = L"\\original.pdf";

bool TitleLess(const Book& a, const Book& b) {
    // Tri français, « 2 » avant « 10 ».
    int c = CompareStringEx(L"fr-FR", LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS, a.title.c_str(), -1, b.title.c_str(), -1,
                            nullptr, nullptr, 0);
    return c != CSTR_EQUAL ? c == CSTR_LESS_THAN : a.id < b.id;
}

// Nom lisible, accepté aussi par les cartes SD et clés USB (FAT).
std::wstring FileStem(const Book& b) {
    std::wstring name = b.author.empty() ? b.title : b.title + L" - " + b.author;
    for (auto& c : name)
        if (c < 32 || wcschr(L"/\\:*?\"<>|", c))
            c = L' ';
    if (name.size() > 120)
        name.resize(name[119] >= 0xD800 && name[119] < 0xDC00 ? 119 : 120); // pas au milieu d'un caractère
    name = Squeeze(name);
    while (!name.empty() && (name.back() == L'.' || name.back() == L' '))
        name.pop_back();
    while (!name.empty() && (name.front() == L'.' || name.front() == L' '))
        name.erase(0, 1);
    static const std::set<std::wstring> reserved = {L"con",  L"prn",  L"aux",  L"nul",  L"com1", L"com2", L"com3", L"com4",
                                                    L"com5", L"com6", L"com7", L"com8", L"com9", L"lpt1", L"lpt2", L"lpt3",
                                                    L"lpt4", L"lpt5", L"lpt6", L"lpt7", L"lpt8", L"lpt9"};
    if (reserved.count(Lower(name.substr(0, name.find(L'.')))))
        name = L"Livre " + name;
    return name.empty() ? L"Livre" : name;
}

bool SafeName(const std::wstring& s) { // l'index ne doit jamais désigner un fichier hors de la bibliothèque
    return !s.empty() && s.find_first_of(L"/\\:") == s.npos && s != L"." && s != L"..";
}

} // namespace

Library::Library(std::wstring dir) : dir_(std::move(dir)) {
    std::error_code ec;
    fs::create_directories(dir_ + L"\\books", ec);
    if (!IsDir(dir_ + L"\\books"))
        throw Error{L"Impossible de créer le dossier de la bibliothèque"};
    const std::wstring index = dir_ + L"\\library.json";
    if (!Exists(index)) {
        Rebuild(); // premier lancement, ou index effacé
        return;
    }
    std::string bytes;
    json::Value v;
    if (!ReadFileBytes(index, bytes) || !json::Parse(bytes, v) || v.t != json::Value::T::Arr) {
        ReplaceWith(index, dir_ + L"\\library-" + Stamp() + L".abime.json");
        Rebuild();
        repaired_ = true;
        return;
    }
    for (const auto& item : v.arr) {
        Book b;
        b.id = Widen(item.StrOr("id"));
        b.title = Widen(item.StrOr("title"));
        b.author = Widen(item.StrOr("author"));
        b.isbn = Widen(item.StrOr("isbn"));
        b.comic = item.StrOr("format") == "cbz";
        b.cover = Widen(item.StrOr("cover"));
        if (!b.cover.empty() && !SafeName(b.cover))
            b.cover.clear();
        if (SafeName(b.id))
            books_.push_back(std::move(b));
    }
}

void Library::Rebuild() {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir_ + L"\\books", ec)) {
        Book b;
        b.id = entry.path().filename().wstring();
        b.comic = Exists(entry.path().wstring() + L"\\book.cbz");
        if (!Exists(File(b)))
            continue;
        try {
            auto found = b.comic ? cbz::Inspect(File(b)) : epub::Inspect(File(b));
            b.title = found.meta.title.empty() ? L"Sans titre" : found.meta.title;
            b.author = found.meta.author;
            b.isbn = found.meta.isbn;
        } catch (const Error&) {
            continue; // laissé sur le disque
        }
        for (const auto& f : fs::directory_iterator(entry.path(), ec))
            if (f.path().filename().wstring().starts_with(L"cover-") && f.path().extension() == L".jpg")
                b.cover = f.path().filename().wstring();
        books_.push_back(std::move(b));
    }
    if (!books_.empty())
        Save(books_);
}

void Library::Save(std::vector<Book> books) {
    using json::Value;
    Value v = Value::Arr();
    for (const auto& b : books) {
        Value item = Value::Obj();
        item.Add("id", Value::Str(Narrow(b.id)));
        item.Add("title", Value::Str(Narrow(b.title)));
        item.Add("author", Value::Str(Narrow(b.author)));
        item.Add("isbn", Value::Str(Narrow(b.isbn)));
        item.Add("format", Value::Str(b.comic ? "cbz" : "epub"));
        item.Add("cover", b.cover.empty() ? Value() : Value::Str(Narrow(b.cover)));
        v.arr.push_back(std::move(item));
    }
    if (!WriteFileAtomic(dir_ + L"\\library.json", json::Dump(v)))
        throw Error{L"Impossible d'enregistrer la bibliothèque"};
    books_ = std::move(books);
}

std::vector<Book> Library::List() const {
    std::vector<Book> list;
    {
        std::lock_guard lock(mu_);
        list = books_;
    }
    std::sort(list.begin(), list.end(), TitleLess);
    return list;
}

std::vector<std::pair<Book, std::wstring>> Library::Named() const {
    std::vector<std::pair<Book, std::wstring>> out;
    std::set<std::wstring> used; // FAT ne distingue pas les majuscules
    for (auto& b : List()) {
        std::wstring stem = FileStem(b), ext = std::wstring(L".") + b.Extension(), name = stem + ext;
        for (int n = 2; !used.insert(Lower(name)).second; ++n)
            name = stem + L" (" + std::to_wstring(n) + L")" + ext;
        out.emplace_back(std::move(b), std::move(name));
    }
    return out;
}

std::wstring Library::Folder(const std::wstring& id) const {
    return dir_ + L"\\books\\" + id;
}
std::wstring Library::File(const Book& b) const {
    return Folder(b.id) + L"\\book." + b.Extension();
}
std::wstring Library::CoverFile(const Book& b) const {
    return b.cover.empty() ? L"" : Folder(b.id) + L"\\" + b.cover;
}

std::wstring Library::InFormat(const Book& b, const std::string& format, const CancelFlag& cancel) const {
    const std::wstring source = File(b), ext = Widen(format), original = Folder(b.id) + kOriginal;
    if (ext == b.Extension())
        return source;
    const std::wstring pdf = !b.comic && Exists(original) ? original : L"";
    if (format == "pdf" && !pdf.empty())
        return pdf;
    std::lock_guard one(convert_);
    if (cancel)
        throw Cancelled{};
    // La date du fichier fait partie du nom : un livre modifié entre-temps est converti à nouveau.
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(source.c_str(), GetFileExInfoStandard, &info))
        throw Error{L"Livre introuvable"};
    const std::wstring dir = dir_ + L"\\formats", stem = dir + L"\\" + b.id + L"-" + std::to_wstring(info.ftLastWriteTime.dwHighDateTime) + L"-" +
                                                       std::to_wstring(info.ftLastWriteTime.dwLowDateTime),
                       out = stem + L"." + ext, part = stem + L".part";
    if (Exists(out))
        return out;
    CreateDirectoryW(dir.c_str(), nullptr);
    ConvertBook(source, b.comic, pdf, format, part, cancel);
    if (!ReplaceWith(part, out))
        throw Error{L"Impossible d'écrire dans la bibliothèque"};
    return out;
}

void Library::ClearConverted() const {
    std::lock_guard one(convert_);
    std::error_code ec;
    fs::remove_all(dir_ + L"\\formats", ec);
}

Book Library::Find(const std::wstring& id) const {
    std::lock_guard lock(mu_);
    for (const auto& b : books_)
        if (b.id == id)
            return b;
    throw Error{L"Livre introuvable"};
}

std::wstring Library::Thumbnail(const std::wstring& id, const Image& image) const {
    Image small;
    std::string data = EncodeJpeg(image);
    if (DecodeImage(data, kThumb, kThumb, small))
        data = EncodeJpeg(small);
    std::wstring name = L"cover-" + Stamp() + L".jpg";
    return !data.empty() && WriteFileAtomic(Folder(id) + L"\\" + name, data) ? name : L"";
}

Book Library::Import(const std::wstring& source, const Progress& progress, const CancelFlag& cancel) {
    Book b;
    b.id = Stamp();
    const std::wstring folder = Folder(b.id);
    if (!CreateDirectoryW(folder.c_str(), nullptr))
        throw Error{L"Impossible d'écrire dans la bibliothèque"};
    try {
        const fs::path path(source);
        const std::wstring ext = Lower(path.extension().wstring());
        std::wstring stem = path.stem().wstring();
        std::replace(stem.begin(), stem.end(), L'_', L' ');
        const std::wstring fallback = Squeeze(stem);
        Meta known;
        if (ext == L".pdf") {
            auto r = ConvertPdf(source, folder + L"\\book.epub", folder + L"\\book.cbz", fallback, progress, cancel);
            b.comic = !r.text;
            known = r.meta;
            if (r.text) // sa mise en page d'origine reste disponible au téléchargement
                CopyFileW(source.c_str(), (folder + kOriginal).c_str(), FALSE);
        } else if (ext == L".epub" || ext == L".cbz") {
            b.comic = ext == L".cbz";
            struct Context {
                const Progress& progress;
                const CancelFlag& cancel;
            } context{progress, cancel};
            auto step = [](LARGE_INTEGER total, LARGE_INTEGER done, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE,
                           LPVOID data) -> DWORD {
                auto& c = *static_cast<Context*>(data);
                if (total.QuadPart)
                    c.progress(int(done.QuadPart * 90 / total.QuadPart));
                return c.cancel ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
            };
            if (!CopyFileExW(source.c_str(), File(b).c_str(), step, &context, nullptr, 0)) {
                DWORD error = GetLastError();
                if (cancel)
                    throw Cancelled{};
                throw Error{error == ERROR_DISK_FULL ? L"Espace disque insuffisant" : L"Copie impossible"};
            }
            SetFileAttributesW(File(b).c_str(), FILE_ATTRIBUTE_NORMAL); // l'original était peut-être en lecture seule
        } else {
            throw Error{ext == L".cbr" ? L"Les CBR ne sont pas pris en charge : convertissez-le en CBZ" : L"Format non pris en charge"};
        }
        auto found = b.comic ? cbz::Inspect(File(b)) : epub::Inspect(File(b));
        Meta meta = found.meta;
        if (!known.title.empty())
            meta = {known.title, known.author, L""};
        if (meta.title.empty())
            meta.title = fallback.empty() ? L"Sans titre" : fallback;
        if (meta != found.meta)
            b.comic ? cbz::Update(File(b), meta, nullptr) : epub::Update(File(b), meta, nullptr);
        Image image;
        if (!found.cover.empty() && DecodeImage(found.cover, kCoverW, kCoverH, image))
            b.cover = Thumbnail(b.id, image);
        b.title = meta.title;
        b.author = meta.author;
        b.isbn = meta.isbn;
        if (cancel)
            throw Cancelled{};
        std::lock_guard lock(mu_);
        auto books = books_;
        books.push_back(b);
        Save(std::move(books));
        return b;
    } catch (...) {
        std::error_code ec;
        fs::remove_all(folder, ec);
        throw;
    }
}

Book Library::Update(const std::wstring& id, Meta meta, const std::wstring& newCover) {
    std::lock_guard one(update_);
    Book b = Find(id);
    meta.title = Trim(meta.title);
    meta.author = Trim(meta.author);
    if (meta.title.empty())
        throw Error{L"Titre manquant"};
    if (meta.isbn = Trim(meta.isbn); !meta.isbn.empty()) {
        meta.isbn = CleanIsbn(meta.isbn);
        if (meta.isbn.empty())
            throw Error{L"ISBN invalide"};
    }
    Image image;
    if (!newCover.empty()) {
        std::string bytes;
        if (!ReadFileBytes(newCover, bytes) || !DecodeImage(bytes, kCoverW, kCoverH, image))
            throw Error{L"Image illisible"};
    }
    const Image* cover = newCover.empty() ? nullptr : &image;
    b.comic ? cbz::Update(File(b), meta, cover) : epub::Update(File(b), meta, cover);
    const std::wstring old = CoverFile(b);
    if (cover)
        b.cover = Thumbnail(id, image);
    b.title = meta.title;
    b.author = meta.author;
    b.isbn = meta.isbn;
    std::lock_guard lock(mu_);
    auto books = books_;
    for (auto& x : books)
        if (x.id == id)
            x = b;
    Save(std::move(books));
    if (cover && !old.empty())
        DeleteFileW(old.c_str());
    return b;
}

void Library::Remove(const std::wstring& id) {
    std::lock_guard one(update_);
    Find(id);
    {
        std::lock_guard lock(mu_);
        auto books = books_;
        std::erase_if(books, [&](const Book& b) { return b.id == id; });
        Save(std::move(books));
    }
    std::error_code ec;
    fs::remove_all(Folder(id), ec);
}

} // namespace velin
