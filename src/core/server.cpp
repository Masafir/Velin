#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <objbase.h>

#include "core/server.h"

#include <algorithm>

#include "core/formats.h"
#include "core/xml.h"

namespace velin {
namespace {

constexpr int kFirstPort = 8700, kPorts = 20;
constexpr size_t kMaxClients = 16;

// Styles et script volontairement anciens : le navigateur des liseuses est rudimentaire.
constexpr const char* kStyle = R"(
body{margin:0 auto;max-width:720px;padding:16px;font-family:sans-serif;font-size:18px;line-height:1.35;color:#000;background:#fff}
h1{font-size:28px;margin:8px 0}
p{margin:0 0 8px;font-size:16px;color:#444}
ul{list-style:none;margin:0;padding:0}
li{padding:16px 0 8px;border-bottom:1px solid #999}
b,small{display:block;word-wrap:break-word;overflow-wrap:anywhere}
small{font-size:16px;color:#444}
a{display:inline-block;min-width:44px;margin:10px 6px 8px 0;padding:11px 14px;border:1px solid #000;border-radius:8px;color:#000;text-align:center;text-decoration:none}
a.own{background:#000;color:#fff}
#tools{display:none;margin:28px 0 16px}
label{display:block;margin-bottom:6px}
select,button{width:100%;box-sizing:border-box;border-radius:8px;font-family:sans-serif}
select{height:52px;margin-bottom:12px;padding:0 12px;border:1px solid #000;background:#fff;color:#000;font-size:18px}
button{padding:20px;border:0;background:#000;color:#fff;font-size:22px;font-weight:bold}
)";
constexpr const char* kScript = R"(
(function(){
var button=document.getElementById('all'),select=document.getElementById('format'),items=document.getElementsByTagName('li');
document.getElementById('tools').style.display='block';
function pick(item){
var links=item.getElementsByTagName('a'),i;
for(i=0;i<links.length;i++)if(links[i].getAttribute('data-format')===select.value)return links[i];
return links[0];
}
button.onclick=function(){
var i=0;button.disabled=true;
(function next(){
if(i>=items.length){button.disabled=false;return;}
pick(items[i++]).click();
setTimeout(next,1500);
})();
};
})();
)";

std::string Upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](char c) { return char(toupper(uint8_t(c))); });
    return s;
}

const char* Type(const std::string& format) {
    return format == "epub" ? "application/epub+zip"
           : format == "pdf" ? "application/pdf"
           : format == "cbz" ? "application/vnd.comicbook+zip"
                             : "text/plain; charset=utf-8";
}

// Nom du fichier, avec l'extension du format demandé.
std::wstring NameIn(const std::wstring& name, const std::string& format) {
    return name.substr(0, name.rfind(L'.') + 1) + Widen(format);
}

std::string Percent(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '.' || c == '_') {
            out += char(c);
        } else {
            char hex[4];
            snprintf(hex, sizeof(hex), "%%%02X", c);
            out += hex;
        }
    }
    return out;
}

bool SendAll(SOCKET s, std::string_view data) {
    while (!data.empty()) {
        int n = send(s, data.data(), int(std::min<size_t>(data.size(), 1 << 20)), 0);
        if (n <= 0)
            return false;
        data.remove_prefix(size_t(n));
    }
    return true;
}

std::string Page(const Library& library) {
    std::string list;
    for (const auto& [b, name] : library.Named()) {
        list += "<li><b>" + xml::Escape(b.title) + "</b>" + (b.author.empty() ? "" : "<small>" + xml::Escape(b.author) + "</small>");
        // Un simple lien par format : le choix marche aussi sans JavaScript.
        for (const auto& f : Formats(b.comic))
            list += "<a href=\"/livre/" + Percent(Narrow(b.id)) + "/" + Percent(Narrow(NameIn(name, f))) + "\" data-format=\"" + f + "\"" +
                    (&f == &Formats(b.comic).front() ? " class=\"own\"" : "") + " download>" + Upper(f) + "</a>\n";
        list += "</li>\n";
    }
    std::string content =
        list.empty() ? "<p>Aucun livre</p>"
                     : "<p>Choisissez un format. En noir, celui du livre ; les autres sont préparés au premier téléchargement, ce qui peut "
                       "prendre une minute.</p>\n<ul>\n" + list +
                           "</ul>\n<div id=\"tools\"><label for=\"format\">Format, quand il existe</label><select id=\"format\">"
                           "<option value=\"\">Celui de chaque livre</option><option value=\"epub\">EPUB</option><option value=\"pdf\">PDF</option>"
                           "<option value=\"cbz\">CBZ</option><option value=\"txt\">TXT</option></select>"
                           "<button id=\"all\" type=\"button\">Tout télécharger</button></div>\n<script>" + kScript + "</script>";
    return std::string("<!DOCTYPE html>\n<html lang=\"fr\">\n<head>\n<meta charset=\"utf-8\">\n<meta name=\"viewport\" "
                       "content=\"width=device-width, initial-scale=1\">\n<title>Livres</title>\n<style>") +
           kStyle + "</style>\n</head>\n<body>\n<h1>Livres</h1>\n" + content + "\n</body>\n</html>\n";
}

// Sans connexion persistante, fermer le serveur coupe vraiment l'accès.
std::string Head(const char* status, const std::string& type, unsigned long long length, const std::string& extra = {}) {
    return std::string("HTTP/1.1 ") + status + "\r\nContent-Type: " + type + "\r\nContent-Length: " + std::to_string(length) +
           "\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n" + extra + "\r\n";
}

std::string Header(const std::string& request, const std::string& name) {
    std::string lower = request;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](char c) { return char(tolower(uint8_t(c))); });
    size_t p = lower.find("\r\n" + name + ":");
    if (p == std::string::npos)
        return {};
    p += name.size() + 3;
    std::string value = request.substr(p, request.find("\r\n", p) - p);
    value.erase(0, value.find_first_not_of(" \t") == std::string::npos ? value.size() : value.find_first_not_of(" \t"));
    return value;
}

void SendBook(SOCKET s, const std::wstring& path, const std::wstring& name, const char* type, const std::string& range, bool body,
              const std::atomic<bool>& stopping) {
    Handle file(OpenShared(path));
    LARGE_INTEGER size{};
    if (!file || !GetFileSizeEx(file.Get(), &size)) {
        SendAll(s, Head("404 Not Found", "text/plain; charset=utf-8", 0));
        return;
    }
    const long long total = size.QuadPart;
    long long from = 0, to = total - 1;
    bool partial = false;
    // Reprise d'un téléchargement interrompu : « bytes=1000- », « bytes=0-99 », « bytes=-500 ».
    if (range.starts_with("bytes=") && range.find(',') == std::string::npos) {
        size_t dash = range.find('-');
        std::string a = range.substr(6, dash == std::string::npos ? 0 : dash - 6), b = dash == std::string::npos ? "" : range.substr(dash + 1);
        if (!a.empty()) {
            from = strtoll(a.c_str(), nullptr, 10);
            if (!b.empty())
                to = std::min(to, strtoll(b.c_str(), nullptr, 10));
            partial = true;
        } else if (!b.empty()) {
            from = std::max(0LL, total - strtoll(b.c_str(), nullptr, 10));
            partial = true;
        }
        if (partial && (from < 0 || from > to)) {
            SendAll(s, Head("416 Range Not Satisfiable", "text/plain; charset=utf-8", 0,
                            "Content-Range: bytes */" + std::to_string(total) + "\r\n"));
            return;
        }
    }
    std::string ascii;
    for (wchar_t c : name)
        ascii += c >= 32 && c < 127 && c != L'"' && c != L'\\' ? char(c) : '_';
    std::string extra = "Accept-Ranges: bytes\r\nContent-Disposition: attachment; filename=\"" + ascii +
                        "\"; filename*=UTF-8''" + Percent(Narrow(name)) + "\r\n";
    if (partial)
        extra += "Content-Range: bytes " + std::to_string(from) + "-" + std::to_string(to) + "/" + std::to_string(total) + "\r\n";
    if (!SendAll(s, Head(partial ? "206 Partial Content" : "200 OK", type,
                         (unsigned long long)(to - from + 1), extra)) ||
        !body)
        return;
    LARGE_INTEGER at{};
    at.QuadPart = from;
    SetFilePointerEx(file.Get(), at, nullptr, FILE_BEGIN);
    std::string buffer(1 << 18, '\0');
    for (long long left = to - from + 1; left > 0 && !stopping;) {
        DWORD read = 0;
        if (!ReadFile(file.Get(), buffer.data(), DWORD(std::min<long long>(left, (long long)buffer.size())), &read, nullptr) || !read ||
            !SendAll(s, std::string_view(buffer).substr(0, read)))
            return;
        left -= read;
    }
}

} // namespace

std::string LocalAddress() {
    ULONG size = 32 * 1024;
    std::string buffer;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 4 && result == ERROR_BUFFER_OVERFLOW; ++i) {
        buffer.resize(size);
        result = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                      nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (result != NO_ERROR)
        return {};
    // Wi-Fi ou câble reliés à une box d'abord : ni VPN, ni cartes virtuelles (WSL, machines virtuelles).
    std::string best;
    int bestScore = -1;
    ULONG bestMetric = 0;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
            continue;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            auto* in = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
            const uint32_t ip = ntohl(in->sin_addr.s_addr);
            if ((ip >> 24) == 127 || (ip >> 16) == 0xA9FE)
                continue;
            const bool lan = (ip >> 24) == 10 || (ip >> 20) == 0xAC1 || (ip >> 16) == 0xC0A8;
            const bool physical = a->IfType == IF_TYPE_IEEE80211 || a->IfType == IF_TYPE_ETHERNET_CSMACD;
            int score = (a->FirstGatewayAddress ? 4 : 0) + (physical ? 2 : 0) + (lan ? 1 : 0);
            if (score > bestScore || (score == bestScore && a->Ipv4Metric < bestMetric)) {
                char text[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &in->sin_addr, text, sizeof(text));
                best = text;
                bestScore = score;
                bestMetric = a->Ipv4Metric;
            }
        }
    }
    return best;
}

std::string Server::Start() {
    static const int ready = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data);
    }();
    std::string ip = ready == 0 ? LocalAddress() : "";
    if (ip.empty())
        throw Error{L"Aucun réseau : connectez le PC au Wi-Fi ou à la box"};
    Stop();
    library_.ClearConverted(); // restes d'une fermeture brutale
    for (int port = kFirstPort; port < kFirstPort + kPorts; ++port) {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET)
            break;
        BOOL on = TRUE;
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<char*>(&on), sizeof(on));
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(u_short(port));
        if (bind(s, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 && listen(s, SOMAXCONN) == 0) {
            stopping_ = false;
            listen_ = s;
            thread_ = std::thread([this] { Accept(); });
            return "http://" + ip + ":" + std::to_string(port);
        }
        closesocket(s);
    }
    throw Error{L"Aucun port libre"};
}

void Server::Stop() {
    if (!Running())
        return;
    stopping_ = true;
    closesocket(listen_);
    thread_.join();
    std::unique_lock lock(mu_);
    for (auto s : clients_)
        shutdown(s, SD_BOTH);
    idle_.wait(lock, [&] { return clients_.empty(); });
    library_.ClearConverted();
    listen_ = ~uintptr_t(0);
}

void Server::Accept() {
    const SOCKET listener = listen_;
    while (!stopping_) {
        SOCKET s = accept(listener, nullptr, nullptr);
        if (s == INVALID_SOCKET) {
            if (stopping_)
                return;
            Sleep(50);
            continue;
        }
        std::lock_guard lock(mu_);
        if (stopping_ || clients_.size() >= kMaxClients) {
            closesocket(s);
            continue;
        }
        clients_.insert(s);
        std::thread([this, s] {
            CoInitializeEx(nullptr, COINIT_MULTITHREADED); // pour les conversions
            try {
                Serve(s);
            } catch (...) {
            }
            CoUninitialize();
            shutdown(s, SD_SEND);
            char rest[512];
            DWORD wait = 1000;
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&wait), sizeof(wait));
            while (!stopping_ && recv(s, rest, sizeof(rest), 0) > 0) // laisse partir les derniers octets
                ;
            std::lock_guard done(mu_);
            closesocket(s);
            clients_.erase(s);
            idle_.notify_all();
        }).detach();
    }
}

void Server::Serve(uintptr_t socket) {
    const SOCKET s = socket;
    DWORD wait = 10'000, slow = 60'000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&wait), sizeof(wait));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<char*>(&slow), sizeof(slow));
    std::string request;
    while (request.find("\r\n\r\n") == std::string::npos) {
        char buffer[2048];
        int n = recv(s, buffer, sizeof(buffer), 0);
        if (n <= 0 || request.size() > 16 * 1024)
            return;
        request.append(buffer, size_t(n));
    }
    const std::string line = request.substr(0, request.find("\r\n"));
    const size_t a = line.find(' '), b = line.find(' ', a + 1);
    const std::string method = line.substr(0, a);
    const std::string path = a == std::string::npos ? "" : line.substr(a + 1, b == std::string::npos ? b : b - a - 1);
    const bool body = method == "GET";
    if (!body && method != "HEAD") {
        SendAll(s, Head("405 Method Not Allowed", "text/plain; charset=utf-8", 0, "Allow: GET, HEAD\r\n"));
        return;
    }
    if (path == "/" || path.starts_with("/?")) {
        std::string html = Page(library_);
        SendAll(s, Head("200 OK", "text/html; charset=utf-8", html.size(), "Cache-Control: no-store\r\n") + (body ? html : ""));
        return;
    }
    if (path.starts_with("/livre/")) {
        // Seul l'identifiant compte, comparé à ceux de la bibliothèque : aucun chemin ne vient du réseau.
        const std::string id = path.substr(7, path.find('/', 7) - 7);
        const std::string clean = path.substr(0, path.find('?')), format = clean.substr(clean.rfind('.') + 1);
        for (const auto& [book, name] : library_.Named()) {
            const auto& known = Formats(book.comic);
            if (Narrow(book.id) != id || std::find(known.begin(), known.end(), format) == known.end())
                continue;
            std::wstring file;
            std::string failure;
            try {
                file = library_.InFormat(book, format, stopping_);
            } catch (const Error& e) {
                failure = Narrow(e.message);
            } catch (const Cancelled&) {
                return;
            } catch (const std::exception&) {
                failure = "Conversion impossible";
            }
            if (failure.empty())
                SendBook(s, file, NameIn(name, format), Type(format), Header(request, "range"), body, stopping_);
            else
                SendAll(s, Head("500 Internal Server Error", "text/plain; charset=utf-8", failure.size()) + (body ? failure : ""));
            return;
        }
    }
    const std::string text = "Livre introuvable";
    SendAll(s, Head("404 Not Found", "text/plain; charset=utf-8", text.size()) + (body ? text : ""));
}

} // namespace velin
