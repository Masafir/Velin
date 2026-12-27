#include "core/zip.h"

#include <algorithm>
#include <array>

#include "core/flate.h"

namespace velin {
namespace {

uint32_t Crc(std::string_view data) {
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char b : data)
        c = table[(c ^ b) & 255] ^ (c >> 8);
    return ~c;
}

uint16_t U16(const std::string& s, size_t p) {
    return uint16_t(uint8_t(s[p]) | (uint8_t(s[p + 1]) << 8));
}
uint32_t U32(const std::string& s, size_t p) {
    return U16(s, p) | (uint32_t(U16(s, p + 2)) << 16);
}
void P16(std::string& s, unsigned v) {
    s += char(v & 255);
    s += char((v >> 8) & 255);
}
void P32(std::string& s, uint32_t v) {
    P16(s, v & 0xFFFF);
    P16(s, v >> 16);
}

[[noreturn]] void Damaged() {
    throw Error{L"Fichier abîmé"};
}

} // namespace

std::string ZipReader::At(uint64_t offset, size_t size) const {
    // Vérifié avant d'allouer : une taille fausse ne doit pas réserver des Go.
    LARGE_INTEGER total{};
    if (!GetFileSizeEx(file_.Get(), &total) || offset + size > uint64_t(total.QuadPart))
        Damaged();
    std::string out(size, '\0');
    for (size_t done = 0; done < size;) {
        OVERLAPPED at{};
        at.Offset = DWORD(offset + done);
        at.OffsetHigh = DWORD((offset + done) >> 32);
        DWORD read = 0;
        if (!ReadFile(file_.Get(), out.data() + done, DWORD(std::min<size_t>(size - done, 1 << 24)), &read, &at) || !read)
            Damaged();
        done += read;
    }
    return out;
}

ZipReader::ZipReader(const std::wstring& path) : file_(OpenShared(path)) {
    LARGE_INTEGER size{};
    if (!file_ || !GetFileSizeEx(file_.Get(), &size))
        throw Error{L"Fichier illisible"};
    size_t tail = size_t(std::min<long long>(size.QuadPart, 65557));
    std::string end = At(uint64_t(size.QuadPart) - tail, tail);
    size_t p = end.rfind("PK\5\6");
    if (p == std::string::npos || p + 22 > end.size())
        Damaged();
    uint32_t count = U16(end, p + 10), length = U32(end, p + 12), start = U32(end, p + 16);
    if (count == 0xFFFF || start == 0xFFFFFFFFu)
        throw Error{L"Les archives de plus de 4 Go ne sont pas prises en charge"};
    std::string dir = At(start, length);
    p = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (p + 46 > dir.size() || U32(dir, p) != 0x02014b50)
            Damaged();
        ZipEntry e;
        e.flags = U16(dir, p + 8);
        e.method = U16(dir, p + 10);
        e.time = U16(dir, p + 12);
        e.date = U16(dir, p + 14);
        e.crc = U32(dir, p + 16);
        e.packed = U32(dir, p + 20);
        e.size = U32(dir, p + 24);
        size_t name = U16(dir, p + 28), extra = U16(dir, p + 30), comment = U16(dir, p + 32);
        e.attributes = U32(dir, p + 38);
        e.offset = U32(dir, p + 42);
        if (p + 46 + name > dir.size())
            Damaged();
        e.name = dir.substr(p + 46, name);
        if (e.packed == 0xFFFFFFFFu || e.size == 0xFFFFFFFFu || e.offset == 0xFFFFFFFFu)
            throw Error{L"Les archives de plus de 4 Go ne sont pas prises en charge"};
        if (e.flags & 1)
            throw Error{L"Archive protégée par mot de passe"};
        entries.push_back(std::move(e));
        p += 46 + name + extra + comment;
    }
}

int ZipReader::Find(std::string_view name) const {
    for (size_t i = 0; i < entries.size(); ++i)
        if (entries[i].name == name)
            return int(i);
    return -1;
}

std::string ZipReader::Raw(int index) const {
    const auto& e = entries[size_t(index)];
    std::string head = At(e.offset, 30);
    if (U32(head, 0) != 0x04034b50)
        Damaged();
    return At(uint64_t(e.offset) + 30 + U16(head, 26) + U16(head, 28), e.packed);
}

std::string ZipReader::Read(int index) const {
    const auto& e = entries[size_t(index)];
    std::string raw = Raw(index), out;
    if (e.method == 0)
        out = std::move(raw);
    else if (e.method != 8 || !flate::Inflate(raw, out))
        Damaged();
    if (out.size() != e.size || Crc(out) != e.crc)
        Damaged();
    return out;
}

ZipWriter::ZipWriter(const std::wstring& path)
    : file_(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)),
      path_(path) {
    if (!file_)
        throw Error{L"Enregistrement impossible"};
}

ZipWriter::~ZipWriter() {
    if (!done_) {
        file_.Close();
        DeleteFileW(path_.c_str());
    }
}

void ZipWriter::Put(std::string_view bytes) {
    if (at_ + bytes.size() > 0xFFFFFFF0u)
        throw Error{L"Livre trop volumineux (4 Go au plus)"};
    for (size_t done = 0; done < bytes.size();) {
        DWORD written = 0, chunk = DWORD(std::min<size_t>(bytes.size() - done, 1 << 24));
        if (!WriteFile(file_.Get(), bytes.data() + done, chunk, &written, nullptr) || written != chunk)
            throw Error{GetLastError() == ERROR_DISK_FULL ? L"Espace disque insuffisant" : L"Enregistrement impossible"};
        done += written;
    }
    at_ += bytes.size();
}

void ZipWriter::Entry(ZipEntry e, std::string_view packed) {
    e.flags &= 0x0806; // UTF-8 et niveau de compression ; plus de descripteur après les données
    e.offset = uint32_t(at_);
    e.packed = uint32_t(packed.size());
    std::string head;
    P32(head, 0x04034b50);
    P16(head, 20);
    P16(head, e.flags);
    P16(head, e.method);
    P16(head, e.time);
    P16(head, e.date);
    P32(head, e.crc);
    P32(head, e.packed);
    P32(head, e.size);
    P16(head, unsigned(e.name.size()));
    P16(head, 0);
    Put(head + e.name);
    Put(packed);
    entries_.push_back(std::move(e));
}

void ZipWriter::Add(const std::string& name, std::string_view data, bool compress) {
    ZipEntry e;
    e.name = name;
    e.flags = 0x0800;
    e.crc = Crc(data);
    e.size = uint32_t(data.size());
    std::string packed;
    if (compress) {
        std::string z = flate::Deflate(data); // format zlib : on retire l'en-tête et la somme finale
        packed = z.substr(2, z.size() - 6);
        compress = packed.size() < data.size();
    }
    e.method = compress ? 8 : 0;
    Entry(std::move(e), compress ? std::string_view(packed) : data);
}

void ZipWriter::Copy(const ZipReader& from, int index) {
    Entry(from.entries[size_t(index)], from.Raw(index));
}

void ZipWriter::Finish() {
    std::string dir;
    for (const auto& e : entries_) {
        P32(dir, 0x02014b50);
        P16(dir, 20);
        P16(dir, 20);
        P16(dir, e.flags);
        P16(dir, e.method);
        P16(dir, e.time);
        P16(dir, e.date);
        P32(dir, e.crc);
        P32(dir, e.packed);
        P32(dir, e.size);
        P16(dir, unsigned(e.name.size()));
        P32(dir, 0); // ni champ additionnel ni commentaire
        P32(dir, 0); // disque et attributs internes
        P32(dir, e.attributes);
        P32(dir, e.offset);
        dir += e.name;
    }
    if (entries_.size() >= 0xFFFF)
        throw Error{L"Livre trop volumineux"};
    uint32_t start = uint32_t(at_), size = uint32_t(dir.size());
    P32(dir, 0x06054b50);
    P32(dir, 0);
    P16(dir, unsigned(entries_.size()));
    P16(dir, unsigned(entries_.size()));
    P32(dir, size);
    P32(dir, start);
    P16(dir, 0);
    Put(dir);
    if (!FlushFileBuffers(file_.Get()))
        throw Error{L"Enregistrement impossible"};
    file_.Close();
    done_ = true;
}

void RewriteZip(const std::wstring& path, std::map<std::string, std::string> changes) {
    std::wstring tmp = path + L".tmp";
    {
        ZipReader in(path);
        ZipWriter out(tmp);
        for (size_t i = 0; i < in.entries.size(); ++i) {
            auto it = changes.find(in.entries[i].name);
            if (it == changes.end()) {
                out.Copy(in, int(i));
            } else {
                out.Add(it->first, it->second, true);
                changes.erase(it);
            }
        }
        for (const auto& [name, data] : changes)
            out.Add(name, data, true);
        out.Finish();
    }
    if (!ReplaceWith(tmp, path)) {
        DeleteFileW(tmp.c_str());
        throw Error{L"Enregistrement impossible"};
    }
}

} // namespace velin
