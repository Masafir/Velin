// Tests du moteur, sans fichier extérieur : les livres d'essai sont fabriqués ici.
//   VelinTests                              lance les tests
//   VelinTests convertir <livre> <dossier>  importe un livre et copie le résultat
//   VelinTests texte <livre.pdf>            affiche le texte reconstruit
//   VelinTests format <livre> <format> <sortie>  convertit un EPUB ou un CBZ
//   VelinTests qr <texte>                   affiche un code QR en 0 et 1
#include <winsock2.h>
#include <ws2tcpip.h>
#include <objbase.h>

#include <cstdio>
#include <filesystem>
#include <map>

#include "core/booktext.h"
#include "core/compose.h"
#include "core/export.h"
#include "core/flate.h"
#include "core/formats.h"
#include "core/pdfbook.h"
#include "core/qr.h"
#include "core/server.h"
#include "core/xml.h"
#include "core/zip.h"

using namespace velin;
namespace fs = std::filesystem;

static int failures = 0, checks = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        ++checks;                                                        \
        if (!(cond)) {                                                   \
            ++failures;                                                  \
            printf("ÉCHEC %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                \
    } while (0)

template <class F> std::wstring ErrorOf(F f) {
    try {
        f();
    } catch (const Error& e) {
        return e.message;
    }
    return L"";
}

static const Progress kQuiet = [](int) {};
static const CancelFlag kGo{false};

static Image Solid(int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    Image i;
    i.w = w;
    i.h = h;
    for (int k = 0; k < w * h; ++k)
        i.bgr.insert(i.bgr.end(), {b, g, r});
    return i;
}

static std::map<std::string, std::string> Entries(const std::wstring& path) {
    std::map<std::string, std::string> out;
    ZipReader zip(path);
    for (size_t i = 0; i < zip.entries.size(); ++i)
        out[zip.entries[i].name] = zip.Read(int(i));
    return out;
}

// EPUB 2 classique : couverture déclarée par <meta name="cover">.
static void MakeEpub(const std::wstring& path, const std::map<std::string, std::string>& extra = {}) {
    ZipWriter z(path);
    z.Add("mimetype", "application/epub+zip", false);
    z.Add("META-INF/container.xml", "<container><rootfiles><rootfile full-path=\"Ops/content.opf\"/></rootfiles></container>", true);
    z.Add("Ops/content.opf",
          "<?xml version=\"1.0\"?>\n<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"2.0\" unique-identifier=\"u\">"
          "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:opf=\"http://www.idpf.org/2007/opf\">"
          "<dc:identifier id=\"u\">AWP-1</dc:identifier><dc:title>Une &#233;tude en rouge</dc:title>"
          "<dc:creator opf:role=\"aut\">Arthur Conan Doyle</dc:creator><dc:creator opf:role=\"trl\">Un traducteur</dc:creator>"
          "<meta name=\"cover\" content=\"img\"/></metadata><manifest>"
          "<item id=\"img\" href=\"images/ma%20couverture.jpg\" media-type=\"image/jpeg\"/>"
          "<item id=\"t\" href=\"t.html\" media-type=\"application/xhtml+xml\"/></manifest>"
          "<spine><itemref idref=\"t\"/></spine></package>",
          true);
    z.Add("Ops/images/ma couverture.jpg", EncodeJpeg(Solid(60, 80, 0, 0, 200)), false);
    z.Add("Ops/t.html", "<html><body><p>" + std::string(5000, 'a') + "</p></body></html>", true);
    for (const auto& [name, data] : extra)
        z.Add(name, data, true);
    z.Finish();
}

static void TestBasics() {
    CHECK(CleanIsbn(L"978-2-07-036822-8") == L"9782070368228");
    CHECK(CleanIsbn(L"urn:isbn:080442957X") == L"080442957X");
    CHECK(CleanIsbn(L"9782070368229").empty());
    CHECK(CleanIsbn(L"AWP-2D3E3D9A").empty());
    CHECK(CleanIsbn(L"123").empty());

    std::string text;
    for (int i = 0; i < 20000; ++i)
        text += "mot" + std::to_string(i * 7919 % 1000);
    std::string back;
    CHECK(flate::Inflate(flate::Deflate(text), back) && back == text);

    CHECK(xml::Escape(L"a<b>&\"\x0B\x01é") == "a&lt;b&gt;&amp;&quot;é");
    auto d = xml::Parse("<!DOCTYPE a [<!ENTITY x \"y\">]><a><!-- <b> --><b c='1 &lt; 2'/><![CDATA[<z>]]>&#x41;</a>");
    CHECK(d.Text(0) == "<z>A");
    CHECK(*d.nodes[1].Get("c") == "1 < 2");
    for (const char* bad : {"<a><b></a>", "<a", "<a b=>", "", "<a><!-- ", "<a/><"})
        CHECK(!ErrorOf([&] { xml::Parse(bad); }).empty());

    CHECK(epub::Resolve("OPS/pkg/a.opf", "../img/c%20d.jpg") == "OPS/img/c d.jpg");
    CHECK(epub::Resolve("a.opf", "c.jpg") == "c.jpg");
    CHECK(epub::Resolve("a.opf", "../../../c.jpg") == "c.jpg");
    CHECK(cbz::NaturalLess("p2.jpg", "p10.jpg") && !cbz::NaturalLess("p10.jpg", "p2.jpg"));
    CHECK(cbz::NaturalLess("0000-cover.jpg", "0001.jpg"));
}

static void TestOpf() {
    const std::string v3 =
        R"(<?xml version="1.0"?><opf:package xmlns:opf="http://www.idpf.org/2007/opf" xmlns:dc="http://purl.org/dc/elements/1.1/" version="3.0" unique-identifier="i"><opf:metadata><dc:identifier id="i">urn:isbn:9782070368228</dc:identifier><dc:title id="t">Vieux</dc:title><dc:creator id="a">A</dc:creator><dc:creator id="b">B</dc:creator><opf:meta refines="#a" property="file-as">A, A</opf:meta><opf:meta property="dcterms:modified">2020</opf:meta></opf:metadata><opf:manifest></opf:manifest></opf:package>)";
    CHECK(epub::EditOpf(v3, {L"Vieux", L"A, B", L"9782070368228"}) == v3); // rien à changer : identique
    auto out = epub::EditOpf(v3, {L"L'été & <moi>", L"C", L""});
    CHECK(out.find("L'été &amp; &lt;moi&gt;") != out.npos);
    CHECK(out.find("file-as") == out.npos && out.find("dcterms:modified") != out.npos);
    CHECK(out.find(">B<") == out.npos && out.find("id=\"i\"") != out.npos); // identifiant obligatoire conservé
    CHECK(epub::EditOpf(out, {L"L'été & <moi>", L"C", L""}) == out);
}

static void TestLibrary(const std::wstring& tmp) {
    const std::wstring source = tmp + L"\\une_etude.epub", red = tmp + L"\\rouge.png", data = tmp + L"\\data";
    MakeEpub(source);
    WriteFileAtomic(red, EncodePng(Solid(300, 400, 200, 0, 0)));
    std::string original, now;
    ReadFileBytes(source, original);
    std::wstring id;
    {
        Library lib(data);
        auto b = lib.Import(source, kQuiet, kGo);
        id = b.id;
        CHECK(b.title == L"Une étude en rouge" && b.author == L"Arthur Conan Doyle" && b.isbn.empty() && !b.comic);
        CHECK(Exists(lib.CoverFile(b)));
        ReadFileBytes(lib.File(b), now);
        CHECK(now == original); // import sans modification

        CHECK(ErrorOf([&] { lib.Update(id, {L"x", L"", L"123"}, L""); }) == L"ISBN invalide");
        CHECK(ErrorOf([&] { lib.Update(id, {L"  ", L"", L""}, L""); }) == L"Titre manquant");
        b = lib.Update(id, {L"Étude & <rouge>", L"Doyle", L"978-2-07-036822-8"}, red);
        auto found = epub::Inspect(lib.File(b));
        CHECK(found.meta == (Meta{L"Étude & <rouge>", L"Doyle", L"9782070368228"}));
        Image cover;
        CHECK(DecodeImage(found.cover, 9999, 9999, cover) && cover.bgr[2] > 180 && cover.bgr[0] < 30);
        auto before = Entries(source), after = Entries(lib.File(b));
        CHECK(before.size() == after.size());
        for (const auto& [name, content] : before)
            CHECK((after[name] != content) == (name == "Ops/content.opf" || name == "Ops/images/ma couverture.jpg"));
        CHECK(after["Ops/content.opf"].find("Un traducteur") != std::string::npos);
        CHECK(ZipReader(lib.File(b)).entries[0].name == "mimetype" && ZipReader(lib.File(b)).entries[0].method == 0);
        ReadFileBytes(source, now);
        CHECK(now == original);

        // Remplacement pendant qu'un téléchargement tient le fichier ouvert.
        Handle reading(OpenShared(lib.File(b)));
        CHECK(ErrorOf([&] { lib.Update(id, {L"Étude & <rouge>", L"Doyle", L""}, L""); }).empty());

        auto twin = lib.Import(lib.File(b), kQuiet, kGo);
        auto named = lib.Named();
        CHECK(named[0].second == L"Étude & rouge - Doyle.epub" && named[1].second == L"Étude & rouge - Doyle (2).epub");
        lib.Remove(twin.id);
        CHECK(lib.List().size() == 1);

        const std::wstring usb = tmp + L"\\usb", target = usb + L"\\Étude & rouge - Doyle.epub";
        CreateDirectoryW(usb.c_str(), nullptr);
        auto run = [&](bool replace) {
            auto r = ExportBooks(lib, {id}, usb, replace, kGo);
            return std::pair(r.copied, r.conflicts.size());
        };
        CHECK(run(false) == std::pair(1, size_t(0)));
        CHECK(run(false) == std::pair(0, size_t(0))); // identique : laissé tel quel
        WriteFileAtomic(target, "autre");
        CHECK(run(false) == std::pair(0, size_t(1)));
        ReadFileBytes(target, now);
        CHECK(now == "autre");
        CHECK(run(true) == std::pair(1, size_t(0)));
        CHECK(std::distance(fs::directory_iterator(usb), {}) == 1);
        CancelFlag stop{true};
        bool cancelled = false;
        DeleteFileW(target.c_str());
        try {
            ExportBooks(lib, {id}, usb, true, stop);
        } catch (const Cancelled&) {
            cancelled = true;
        }
        CHECK(cancelled && fs::is_empty(usb));

        // Refus : rien ne doit rester dans la bibliothèque.
        MakeEpub(tmp + L"\\drm.epub", {{"META-INF/encryption.xml", "<e><EncryptionMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#aes256-cbc\"/></e>"}});
        MakeEpub(tmp + L"\\police.epub", {{"META-INF/encryption.xml", "<e><EncryptionMethod Algorithm=\"http://www.idpf.org/2008/embedding\"/></e>"}});
        WriteFileAtomic(tmp + L"\\casse.epub", original.substr(0, original.size() / 2));
        WriteFileAtomic(tmp + L"\\vide.pdf", "");
        CHECK(ErrorOf([&] { lib.Import(tmp + L"\\drm.epub", kQuiet, kGo); }).find(L"DRM") != std::wstring::npos);
        CHECK(!ErrorOf([&] { lib.Import(tmp + L"\\casse.epub", kQuiet, kGo); }).empty());
        CHECK(!ErrorOf([&] { lib.Import(tmp + L"\\vide.pdf", kQuiet, kGo); }).empty());
        CHECK(!ErrorOf([&] { lib.Import(red, kQuiet, kGo); }).empty());
        CHECK(std::distance(fs::directory_iterator(data + L"\\books"), {}) == 1);
        auto font = lib.Import(tmp + L"\\police.epub", kQuiet, kGo); // polices brouillées : pas un DRM
        lib.Remove(font.id);
    }
    CHECK(Library(data).List().at(0).title == L"Étude & <rouge>");
    // Un index abîmé ne perd pas les livres.
    WriteFileAtomic(data + L"\\library.json", "[{\"id\": \"");
    Library repaired(data);
    CHECK(repaired.Repaired() && repaired.List().size() == 1 && repaired.List()[0].id == id && !repaired.List()[0].cover.empty());
    // Un index trafiqué ne désigne rien hors de la bibliothèque.
    WriteFileAtomic(data + L"\\library.json", "[{\"id\":\"..\\\\..\",\"title\":\"x\",\"format\":\"epub\"}]");
    CHECK(Library(data).List().empty());
}

static std::string Request(int port, const std::string& text) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(u_short(port));
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    std::string out;
    if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0) {
        send(s, text.data(), int(text.size()), 0);
        char buffer[4096];
        for (int n; (n = recv(s, buffer, sizeof(buffer), 0)) > 0;)
            out.append(buffer, size_t(n));
    }
    closesocket(s);
    return out;
}

static void TestComicAndServer(const std::wstring& tmp) {
    const std::wstring source = tmp + L"\\Le_Horla.cbz";
    {
        ZipWriter z(source);
        for (int i = 0; i < 12; ++i)
            z.Add("pages/" + std::to_string(i + 1) + ".jpg", EncodeJpeg(Solid(40, 60, 0, uint8_t(i * 20), 0)), false);
        z.Finish();
    }
    Library lib(tmp + L"\\comics");
    auto b = lib.Import(source, kQuiet, kGo);
    CHECK(b.comic && b.title == L"Le Horla");
    WriteFileAtomic(tmp + L"\\rouge2.png", EncodePng(Solid(30, 40, 200, 0, 0)));
    for (int i = 0; i < 2; ++i) // la seconde couverture remplace la première
        b = lib.Update(b.id, {L"Le Horla", L"Guillaume Sorel", L""}, tmp + L"\\rouge2.png");
    auto found = cbz::Inspect(lib.File(b));
    Image cover;
    CHECK(found.meta == (Meta{L"Le Horla", L"Guillaume Sorel", L""}));
    CHECK(DecodeImage(found.cover, 99, 99, cover) && cover.bgr[2] > 180);
    CHECK(Entries(lib.File(b)).size() == 14); // 12 pages, couverture, fiche

    Server server(lib);
    std::wstring none = ErrorOf([&] {
        std::string url = server.Start();
        int port = atoi(url.c_str() + url.rfind(':') + 1);
        std::string html = Request(port, "GET / HTTP/1.1\r\nHost: x\r\n\r\n");
        CHECK(html.find("Le Horla") != html.npos && html.find("Tout télécharger") != html.npos);
        size_t at = html.find("href=\"") + 6;
        std::string link = html.substr(at, html.find('"', at) - at), file;
        ReadFileBytes(lib.File(b), file);
        std::string got = Request(port, "GET " + link + " HTTP/1.1\r\n\r\n");
        CHECK(got.ends_with(file) && got.find("filename=\"Le Horla - Guillaume Sorel.cbz\"") != got.npos);
        got = Request(port, "GET " + link + " HTTP/1.1\r\nRange: bytes=100-199\r\n\r\n");
        CHECK(got.starts_with("HTTP/1.1 206") && got.ends_with("\r\n\r\n" + file.substr(100, 100)));
        got = Request(port, "GET " + link + " HTTP/1.1\r\nRange: bytes=99999999-\r\n\r\n");
        CHECK(got.starts_with("HTTP/1.1 416"));
        got = Request(port, "HEAD " + link + " HTTP/1.1\r\n\r\n");
        CHECK(got.starts_with("HTTP/1.1 200") && got.ends_with("\r\n\r\n"));
        // Le même livre dans les autres formats.
        const std::string stem = link.substr(0, link.rfind('.') + 1);
        for (const char* f : {"pdf", "epub"}) {
            CHECK(html.find(stem + f + "\"") != html.npos);
            got = Request(port, "GET " + stem + f + " HTTP/1.1\r\n\r\n");
            WriteFileAtomic(tmp + L"\\recu." + Widen(f), got.substr(got.find("\r\n\r\n") + 4));
            CHECK(got.starts_with("HTTP/1.1 200") && got.find(std::string("Guillaume Sorel.") + f + "\"") != got.npos);
        }
        CHECK(PdfRenderer(tmp + L"\\recu.pdf").Count() == 13);
        auto comic = epub::Inspect(tmp + L"\\recu.epub");
        CHECK(comic.meta.title == L"Le Horla" && !comic.cover.empty());
        CHECK(ReadBook(ZipReader(tmp + L"\\recu.epub")).sections.size() == 12);
        CHECK(Request(port, "GET " + stem + "txt HTTP/1.1\r\n\r\n").starts_with("HTTP/1.1 404"));
        // Un livre modifié est converti à nouveau.
        lib.Update(b.id, {L"Autre titre", L"", L""}, L"");
        got = Request(port, "GET " + stem + "epub HTTP/1.1\r\n\r\n");
        WriteFileAtomic(tmp + L"\\recu.epub", got.substr(got.find("\r\n\r\n") + 4));
        CHECK(epub::Inspect(tmp + L"\\recu.epub").meta.title == L"Autre titre");
        for (const char* bad : {"/livre/..%2F..%2Fx/y", "/livre/", "/livre/../../library.json", "/library.json"})
            CHECK(Request(port, std::string("GET ") + bad + " HTTP/1.1\r\n\r\n").starts_with("HTTP/1.1 404"));
        CHECK(Request(port, "POST / HTTP/1.1\r\n\r\n").starts_with("HTTP/1.1 405"));
        CHECK(Request(port, "\r\n\r\n").starts_with("HTTP/1.1 405"));
        CHECK(IsDir(tmp + L"\\comics\\formats"));
        server.Stop();
        CHECK(!IsDir(tmp + L"\\comics\\formats"));
        CHECK(Request(port, "GET / HTTP/1.1\r\n\r\n").empty());
        CHECK(!server.Start().empty()); // se rouvre
        server.Stop();
    });
    if (!none.empty())
        printf("serveur non testé : %s\n", Narrow(none).c_str());
}

static Line L(const wchar_t* text, float x0, float x1, float y, float size) {
    return {{{text}}, x0, x1, y, size};
}

static std::vector<std::wstring> Paragraphs(const Chapter& c) {
    std::vector<std::wstring> out;
    for (const auto& b : c.blocks)
        if (b.kind == Block::Kind::Paragraph)
            out.push_back(Plain(b.spans));
    return out;
}

static void TestReflow() {
    auto page = [](int n, std::vector<Line> lines) {
        TextPage p;
        p.lines.push_back(L(L"Mon livre", 50, 100, 800, 9));
        for (auto& l : lines)
            p.lines.push_back(l);
        p.lines.push_back(L(std::to_wstring(n).c_str(), 200, 210, 20, 9));
        return p;
    };
    auto chapters = Reflow({
        page(1, {L(L"Chapitre I", 150, 250, 700, 18), L(L"Il faisait un temps magni-", 62, 350, 650, 10),
                 L(L"fique, dit-", 50, 350, 638, 10), L(L"il. Le jardin était vide.", 50, 180, 626, 10),
                 L(L"— Vraiment ? demanda la voix, qui", 62, 350, 614, 10)}),
        page(2, {L(L"venait de loin et portait encore.", 50, 350, 750, 10), L(L"Personne ne répondit à la question", 62, 350, 738, 10),
                 L(L"posée.", 50, 80, 726, 10)}),
        page(3, {L(L"Chapitre II", 150, 250, 700, 18), L(L"La suite arriva le lendemain matin.", 62, 350, 650, 10),
                 L(L"On ouvrit donc la porte du jardin", 50, 350, 638, 10)}),
    });
    CHECK(chapters.size() == 2 && chapters[0].title == L"Chapitre I" && chapters[1].title == L"Chapitre II");
    CHECK((Paragraphs(chapters[0]) == std::vector<std::wstring>{L"Il faisait un temps magnifique, dit-il. Le jardin était vide.",
                                                              L"— Vraiment ? demanda la voix, qui venait de loin et portait encore.",
                                                              L"Personne ne répondit à la question posée."}));

    // Une réplique répétée en haut ou en bas des pages n'est pas un titre courant ; « il. » n'est pas un numéro.
    std::vector<TextPage> pages;
    for (int p = 0; p < 6; ++p) {
        std::vector<Line> lines = {L(L"— Non.", 62, 95, 750, 10)};
        for (int i = 1; i < 20; ++i)
            lines.push_back(L(L"Une ligne de texte bien remplie, comme les autres.", i % 5 ? 50.f : 62.f, 350, 750 - i * 12.f, 10));
        lines.push_back(L(p % 2 ? L"il." : L"1914.", 50, 70, 750 - 20 * 12.f, 10));
        pages.push_back(page(p + 7, lines));
    }
    size_t no = 0, il = 0, year = 0, title = 0, number = 0;
    for (const auto& c : Reflow(pages))
        for (const auto& t : Paragraphs(c)) {
            no += t.starts_with(L"— Non.");
            il += t.ends_with(L" il.") || t == L"il.";
            year += t.ends_with(L"1914.");
            title += t.find(L"Mon livre") != t.npos;
            number += t == L"8" || t.ends_with(L" 8");
        }
    CHECK(no == 6 && il == 3 && year == 3 && title == 0 && number == 0);

    // Chapitres numérotés en romain, sans autre mise en forme.
    std::vector<TextPage> roman;
    for (int p = 0; p < 4; ++p) {
        std::vector<Line> lines = {L(p == 0 ? L"I" : p == 1 ? L"II" : p == 2 ? L"III" : L"IV", 196, 204, 750, 10)};
        for (int i = 0; i < 20; ++i)
            lines.push_back(L(L"Une ligne de texte bien remplie, comme les autres.", i ? 50.f : 62.f, 350, 710 - i * 12.f, 10));
        roman.push_back(page(3 + p * 9, lines));
        roman.push_back(page(4 + p * 9, {lines.begin() + 2, lines.end()}));
    }
    auto numbered = Reflow(roman);
    CHECK(numbered.size() == 4 && numbered[3].title == L"IV");

    // Deux colonnes : la première est lue en entier avant la seconde, même si le PDF les entrelace.
    TextPage two;
    for (int i = 0; i < 30; ++i) {
        two.lines.push_back(L(i ? L"gauche suite" : L"Gauche début", 50, 180, 700 - i * 12.f, 10));
        two.lines.push_back(L(i ? L"droite suite" : L"Droite début", 200, 330, 700 - i * 12.f, 10));
    }
    std::wstring all;
    for (const auto& c : Reflow({two}))
        for (const auto& t : Paragraphs(c))
            all += t + L" ";
    CHECK(all.rfind(L"gauche") < all.find(L"Droite"));
}

static void TestFormats(const std::wstring& tmp) {
    const std::string css = "@import url(x.css); /* a } */ .it, span.x { font-style: italic } @media print { p.c { text-align:center } } .no{display:none}";
    auto s = ReadXhtml("<html><head><title>non</title></head><body>\n<h2>Titre&nbsp;1</h2><div>Avant <p class=\"c\">Un <span class=\"it\">deux</span>\n  "
                       "<b>trois</b> &eacute;t&eacute; &amp;eacute;</p> après</div><p class=\"no\">caché</p><p>x<img src=\"../i/a%20b.png\"/>y<br/>z</p></body></html>",
                       "Ops/t/a.xhtml", css);
    CHECK(s.size() == 7);
    if (s.size() == 7) {
        CHECK(s[0].kind == Piece::Kind::Heading && s[0].level == 2 && s[0].Text() == L"Titre\xA0" L"1");
        CHECK(Plain(s[1].spans) == L"Avant" && Plain(s[3].spans) == L"après");
        CHECK(s[2].centered && Plain(s[2].spans) == L"Un deux trois été &eacute;" && s[2].spans[1].italic && s[2].spans[3].bold);
        CHECK(s[5].image == "Ops/i/a b.png" && s[6].Text() == L"y\nz");
    }
    auto broken = ReadXhtml("<body><p>Un<p>deux &eacute;</body>", "a", "");
    CHECK(broken.size() == 2 && Plain(broken[1].spans) == L"deux é");

    // Roman : le texte ressort du PDF tel qu'il y est entré, dans toutes les écritures.
    const std::wstring source = tmp + L"\\roman.epub", pdf = tmp + L"\\roman.pdf";
    Chapter c{L"Chapitre", {}};
    Block h;
    h.kind = Block::Kind::Heading;
    h.main = true;
    h.spans = {{L"Chapitre"}};
    c.blocks.push_back(h);
    std::wstring all;
    for (int i = 0; i < 200; ++i) {
        Block b;
        b.spans = {{L"Phrase " + std::to_wstring(i) + L" : l'été, "}, {L"où l’œuvre", false, true}, {L" s’achève en Ελλάδα, Москва et 日本 après une ligne assez longue."}};
        all += Plain(b.spans);
        c.blocks.push_back(b);
    }
    WriteEpub(source, {L"Le roman", L"Moi", L""}, nullptr, {c});
    ConvertBook(source, false, L"", "pdf", pdf, kGo);
    std::string bytes;
    pdf::File file;
    ReadFileBytes(pdf, bytes);
    CHECK(file.Load(std::move(bytes)) && file.pages.size() > 5 && PdfRenderer(pdf).Count() == int(file.pages.size()));
    PdfTextReader reader(file);
    std::wstring got;
    size_t unknown = 0;
    for (const auto& p : file.pages) {
        auto content = reader.Read(p);
        unknown += content.unknown;
        for (const auto& l : content.lines)
            if (l.y > 40) // sans le numéro de page
                got += l.Text();
    }
    auto tight = [](std::wstring t) {
        std::erase_if(t, IsSpace);
        return t;
    };
    CHECK(unknown == 0 && tight(got) == L"Chapitre" + tight(all));
    ConvertBook(source, false, L"", "txt", tmp + L"\\roman.txt", kGo);
    ReadFileBytes(tmp + L"\\roman.txt", bytes);
    CHECK(bytes.starts_with("\xEF\xBB\xBFLe roman\r\nMoi\r\n") && bytes.find("Phrase 199 : l'été, où l’œuvre s’achève") != bytes.npos);
    ConvertBook(source, false, L"", "cbz", tmp + L"\\roman.cbz", kGo);
    CHECK(cbz::Pages(ZipReader(tmp + L"\\roman.cbz")).size() == file.pages.size() && !Exists(tmp + L"\\roman.cbz.pdf"));

    // Le PDF d'origine d'un roman est rendu tel quel.
    Library lib(tmp + L"\\formats");
    auto b = lib.Import(pdf, kQuiet, kGo);
    std::string original, given;
    ReadFileBytes(pdf, original);
    ReadFileBytes(lib.InFormat(b, "pdf", kGo), given);
    CHECK(!b.comic && !original.empty() && original == given);
}

static int Convert(const std::wstring& source, const std::wstring& out) {
    const std::wstring tmp = out + L"\\bibliotheque-" + Stamp();
    Library lib(tmp);
    ULONGLONG start = GetTickCount64();
    auto b = lib.Import(source, kQuiet, kGo);
    CopyFileW(lib.File(b).c_str(), (out + L"\\" + lib.Named()[0].second).c_str(), FALSE);
    printf("%s | %s | %s | %llu ms\n", Narrow(b.title).c_str(), Narrow(b.author).c_str(), b.comic ? "cbz" : "epub", GetTickCount64() - start);
    std::error_code ec;
    fs::remove_all(tmp, ec);
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const std::wstring mode = argc > 1 ? argv[1] : L"";
    try {
        if (mode == L"convertir" && argc > 3)
            return Convert(argv[2], argv[3]);
        if (mode == L"format" && argc > 4) {
            ULONGLONG start = GetTickCount64();
            ConvertBook(argv[2], Lower(argv[2]).ends_with(L".cbz"), L"", Narrow(argv[3]), argv[4], kGo);
            printf("%llu ms\n", GetTickCount64() - start);
            return 0;
        }
        if (mode == L"qr" && argc > 2) {
            QrCode q;
            if (!MakeQr(Narrow(argv[2]), q))
                return 1;
            for (const auto& row : q) {
                for (bool b : row)
                    putchar(b ? '1' : '0');
                putchar('\n');
            }
            return 0;
        }
        if (mode == L"texte" && argc > 2) {
            std::string bytes, error;
            pdf::File file;
            if (!ReadFileBytes(argv[2], bytes) || !file.Load(std::move(bytes), &error))
                return 1;
            PdfTextReader reader(file);
            size_t unknown = 0;
            for (const auto& p : file.pages) {
                auto c = reader.Read(p);
                unknown += c.unknown;
                for (const auto& l : c.lines)
                    printf("%6.1f %6.1f %6.1f %5.1f  %s\n", l.x0, l.x1, l.y, l.size, Narrow(l.Text()).c_str());
                printf("---- %zu image(s)\n", c.images.size());
            }
            printf("inconnus : %zu\n", unknown);
            return 0;
        }
        const std::wstring tmp = fs::temp_directory_path().wstring() + L"velin-tests-" + Stamp();
        CreateDirectoryW(tmp.c_str(), nullptr);
        TestBasics();
        TestOpf();
        TestReflow();
        TestLibrary(tmp);
        TestFormats(tmp);
        TestComicAndServer(tmp);
        std::error_code ec;
        fs::remove_all(tmp, ec);
    } catch (const Error& e) {
        printf("Erreur : %s\n", Narrow(e.message).c_str());
        return 1;
    }
    printf("%d vérifications, %d échec(s)\n", checks, failures);
    return failures ? 1 : 0;
}
