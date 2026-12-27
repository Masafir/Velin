#include "core/pdfbook.h"

#include <shcore.h>
#include <wrl/client.h>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Storage.Streams.h>

#include "core/compose.h"
#include "core/zip.h"

namespace velin {

using Microsoft::WRL::ComPtr;
using namespace winrt::Windows::Data::Pdf;
using namespace winrt::Windows::Storage::Streams;
using winrt::Windows::Graphics::Imaging::BitmapEncoder;

namespace {
constexpr size_t kMinLetters = 100; // par page en moyenne : en dessous, les pages sont des images
constexpr int kPageHeight = 1920, kPictureHeight = 2400, kPictureSide = 1600;
} // namespace

struct PdfRenderer::Impl {
    PdfDocument doc{nullptr};
    double ratio = 1; // Windows applique l'échelle d'affichage à la taille demandée : on la compense

    Image Render(int page, int height) {
        auto p = doc.GetPage(uint32_t(page));
        const double w = std::max(1.f, p.Size().Width), h = std::max(1.f, p.Size().Height);
        double wide = height * w / h, tall = height;
        if (wide > 2.0 * height) {
            tall *= 2.0 * height / wide;
            wide = 2.0 * height;
        }
        PdfPageRenderOptions options;
        options.DestinationWidth(uint32_t(std::max(1.0, wide / ratio + 0.5)));
        options.DestinationHeight(uint32_t(std::max(1.0, tall / ratio + 0.5)));
        options.BitmapEncoderId(BitmapEncoder::BmpEncoderId());
        InMemoryRandomAccessStream stream;
        p.RenderToStreamAsync(stream, options).get();
        stream.Seek(0);
        ComPtr<IStream> data;
        Image out;
        if (FAILED(CreateStreamOverRandomAccessStream(winrt::get_unknown(stream), IID_PPV_ARGS(&data))) ||
            !DecodeStream(data.Get(), 2 * height, height, out))
            throw Error{L"Page du PDF illisible"};
        return out;
    }
};

PdfRenderer::PdfRenderer(const std::wstring& path) : impl_(std::make_unique<Impl>()) {
    try {
        winrt::com_ptr<::IUnknown> unknown;
        winrt::check_hresult(CreateRandomAccessStreamOnFile(path.c_str(), 0 /* FileAccessMode_Read */,
                                                            winrt::guid_of<IRandomAccessStream>(), unknown.put_void()));
        impl_->doc = PdfDocument::LoadFromStreamAsync(unknown.as<IRandomAccessStream>()).get();
        if (impl_->doc.PageCount() == 0)
            throw Error{L"PDF illisible"};
        Image probe;
        PdfPageRenderOptions options;
        options.DestinationWidth(100);
        options.DestinationHeight(100);
        options.BitmapEncoderId(BitmapEncoder::BmpEncoderId());
        InMemoryRandomAccessStream stream;
        impl_->doc.GetPage(0).RenderToStreamAsync(stream, options).get();
        stream.Seek(0);
        ComPtr<IStream> data;
        if (SUCCEEDED(CreateStreamOverRandomAccessStream(winrt::get_unknown(stream), IID_PPV_ARGS(&data))) &&
            DecodeStream(data.Get(), 10000, 10000, probe))
            impl_->ratio = std::max(1.0, probe.w / 100.0);
    } catch (const winrt::hresult_error& e) {
        bool locked = e.code() == HRESULT_FROM_WIN32(ERROR_WRONG_PASSWORD) || e.code() == HRESULT_FROM_WIN32(ERROR_INVALID_PASSWORD);
        throw Error{locked ? L"PDF protégé par mot de passe" : L"PDF illisible"};
    }
}
PdfRenderer::~PdfRenderer() = default;

int PdfRenderer::Count() const {
    return int(impl_->doc.PageCount());
}

Image PdfRenderer::Render(int page, int maxHeight) {
    try {
        return impl_->Render(page, maxHeight);
    } catch (const winrt::hresult_error&) {
        throw Error{L"Page " + std::to_wstring(page + 1) + L" du PDF illisible"};
    }
}

namespace {

std::wstring InfoText(pdf::File& file, const char* key) {
    const pdf::Obj* ref = file.trailer.Get("Info");
    pdf::Obj info = ref ? file.Resolve(*ref) : pdf::Obj();
    const pdf::Obj* o = info.Get(key);
    pdf::Obj v = o ? file.Resolve(*o) : pdf::Obj();
    if (v.t != pdf::T::Str)
        return {};
    std::wstring w;
    if (v.s.starts_with("\xFE\xFF")) {
        for (size_t i = 2; i + 1 < v.s.size(); i += 2)
            w += wchar_t((uint8_t(v.s[i]) << 8) | uint8_t(v.s[i + 1]));
    } else if (v.s.starts_with("\xEF\xBB\xBF")) {
        w = Widen(std::string_view(v.s).substr(3));
    } else {
        w.resize(v.s.size());
        MultiByteToWideChar(1252, 0, v.s.data(), int(v.s.size()), w.data(), int(w.size()));
    }
    std::erase_if(w, [](wchar_t c) { return c < 32 && !IsSpace(c); });
    return Squeeze(w);
}

struct Book {
    std::vector<TextPage> pages;
    std::vector<std::vector<PdfPageContent::Box>> boxes; // illustrations à découper, par page
    std::vector<bool> whole;                             // page gardée en image
    std::vector<float> heights;
};

// Lit le texte de tout le document. Rien si le PDF doit être traité en images.
std::optional<Book> ReadText(pdf::File& file, const Progress& progress, const CancelFlag& cancel) {
    if (file.encrypted) // le texte est chiffré ; Windows sait en revanche afficher les pages
        return std::nullopt;
    Book book;
    PdfTextReader reader(file);
    size_t letters = 0, unknown = 0, count = file.pages.size();
    for (size_t i = 0; i < count; ++i) {
        if (cancel)
            throw Cancelled{};
        auto content = reader.Read(file.pages[i]);
        letters += content.letters;
        unknown += content.unknown;
        // Inutile de lire 300 planches de BD pour conclure.
        if (i == 19 && letters + unknown < 20 * 10)
            return std::nullopt;
        std::vector<PdfPageContent::Box> kept;
        bool whole = false;
        for (const auto& b : content.images) {
            float w = (b.x1 - b.x0) / content.width, h = (b.y1 - b.y0) / content.height;
            if (content.letters < 30 && w * h > 0.05f)
                whole = true; // page d'illustration : gardée entière
            // Une image de fond ou un simple ornement n'est pas une illustration.
            if (w >= 0.15f && h >= 0.05f && w * h <= 0.7f)
                kept.push_back(b);
        }
        TextPage page;
        if (!whole)
            page.lines = std::move(content.lines);
        book.pages.push_back(std::move(page));
        book.boxes.push_back(whole ? std::vector<PdfPageContent::Box>() : std::move(kept));
        book.whole.push_back(whole);
        book.heights.push_back(content.height);
        progress(int(i * 40 / count));
    }
    if (letters < kMinLetters * count || unknown * 10 > letters)
        return std::nullopt;
    return book;
}

Image Fit(Image image) {
    if (image.w <= kPictureSide && image.h <= kPictureHeight)
        return image;
    Image out;
    return DecodeImage(EncodeJpeg(image, 0.95f), kPictureSide, kPictureHeight, out) ? out : image;
}

// Le rendu est séquentiel, la compression en JPEG est répartie sur plusieurs fils.
void WritePages(PdfRenderer& renderer, const std::wstring& path, const Progress& progress, const CancelFlag& cancel) {
    const int count = renderer.Count();
    ZipWriter zip(path);
    std::mutex mu;
    std::condition_variable changed;
    std::deque<std::pair<int, Image>> todo;
    std::map<int, std::string> ready;
    bool stop = false;
    const size_t workers = std::clamp<size_t>(std::thread::hardware_concurrency() / 2, 1, 6);
    std::vector<std::thread> threads;
    struct Join {
        std::function<void()> run;
        ~Join() {
            run();
        }
    } join{[&] {
        {
            std::lock_guard lock(mu);
            stop = true;
        }
        changed.notify_all();
        for (auto& t : threads)
            t.join();
    }};
    for (size_t k = 0; k < workers; ++k)
        threads.emplace_back([&] {
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            for (;;) {
                std::unique_lock lock(mu);
                changed.wait(lock, [&] { return stop || !todo.empty(); });
                if (stop)
                    break;
                auto [index, image] = std::move(todo.front());
                todo.pop_front();
                lock.unlock();
                auto data = EncodeJpeg(image);
                lock.lock();
                ready[index] = std::move(data);
                changed.notify_all();
            }
            CoUninitialize();
        });
    int written = 0;
    auto flush = [&](int until) { // écrit dans l'ordre les pages prêtes, en attendant au besoin
        while (written < until) {
            std::unique_lock lock(mu);
            changed.wait(lock, [&] { return ready.count(written) > 0; });
            std::string data = std::move(ready[written]);
            ready.erase(written);
            lock.unlock();
            if (data.empty())
                throw Error{L"Page " + std::to_wstring(written + 1) + L" du PDF illisible"};
            char name[16];
            snprintf(name, sizeof(name), "%04d.jpg", ++written);
            zip.Add(name, data, false);
        }
    };
    for (int i = 0; i < count; ++i) {
        if (cancel)
            throw Cancelled{};
        Image image = renderer.Render(i, kPageHeight);
        {
            std::lock_guard lock(mu);
            todo.emplace_back(i, std::move(image));
        }
        changed.notify_all();
        flush(i + 1 - int(workers) * 2); // borne la mémoire utilisée
        progress((i + 1) * 100 / count);
    }
    flush(count);
    zip.Finish();
}

} // namespace

void PdfToCbz(const std::wstring& source, const std::wstring& cbzPath, const CancelFlag& cancel) {
    PdfRenderer renderer(source);
    WritePages(renderer, cbzPath, [](int) {}, cancel);
}

PdfResult ConvertPdf(const std::wstring& source, const std::wstring& epubPath, const std::wstring& cbzPath,
                     const std::wstring& fallback, const Progress& progress, const CancelFlag& cancel) {
    PdfRenderer renderer(source);
    PdfResult result;
    std::optional<Book> book;
    {
        std::string bytes;
        pdf::File file;
        if (!ReadFileBytes(source, bytes))
            throw Error{L"PDF illisible"};
        if (file.Load(std::move(bytes))) {
            if (!file.encrypted) {
                result.meta = {InfoText(file, "Title"), InfoText(file, "Author"), L""};
                // Certains convertisseurs signent à la place de l'auteur.
                if (Lower(result.meta.author).find(L"convert") != std::wstring::npos)
                    result.meta.author.clear();
            }
            if (int(file.pages.size()) == renderer.Count())
                book = ReadText(file, progress, cancel);
        }
    }
    if (result.meta.title.empty())
        result.meta.title = fallback;
    if (!book) {
        WritePages(renderer, cbzPath, progress, cancel);
        return result;
    }
    result.text = true;
    const size_t count = book->pages.size();
    for (size_t i = 0; i < count; ++i) {
        if (cancel)
            throw Cancelled{};
        if (book->whole[i]) {
            book->pages[i].pictures.push_back({book->heights[i], Fit(renderer.Render(int(i), kPictureHeight))});
        } else if (!book->boxes[i].empty()) {
            Image page = renderer.Render(int(i), kPictureHeight);
            float s = page.h / book->heights[i];
            for (const auto& b : book->boxes[i])
                book->pages[i].pictures.push_back(
                    {b.y1, Fit(Crop(page, int(b.x0 * s), int(page.h - b.y1 * s), int((b.x1 - b.x0) * s), int((b.y1 - b.y0) * s)))});
        }
        progress(int(40 + i * 55 / count));
    }
    Image cover = Fit(renderer.Render(0, kPictureHeight));
    WriteEpub(epubPath, result.meta, &cover, Reflow(std::move(book->pages)));
    return result;
}

} // namespace velin
