<div align="center">

<img src="assets/velin.png" alt="Vélin icon" width="128" />

# Vélin

**Get your books ready on the PC, then onto any e-reader.**

A small native Windows app: drop in an EPUB, a PDF or a CBZ, fix the title and cover, and pick it up from your e-reader, phone or tablet over Wi-Fi or USB. No account, no cloud.

![Version](https://img.shields.io/badge/version-1.2.0-648cff)
![Windows](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-0078D4)
![C++](https://img.shields.io/badge/C%2B%2B-20-00599C)
![License](https://img.shields.io/badge/license-MIT-38a169)

<br />

[![Download Vélin for Windows](https://img.shields.io/badge/Download-V%C3%A9lin%201.2.0%20for%20Windows-2D68DC?style=for-the-badge&logo=windows&logoColor=white)](https://github.com/Masafir/Velin/releases/download/v1.2.0/Velin-1.2.0-Setup.exe)

<sub>Installer, 2.5 MB · [Portable version (zip)](https://github.com/Masafir/Velin/releases/download/v1.2.0/Velin-1.2.0-x64.zip) · [All versions](https://github.com/Masafir/Velin/releases)</sub>

<sub>The interface is in French for now.</sub>

<br />

<img src="assets/library.png" alt="The library, light theme" width="49%" /> <img src="assets/edit.png" alt="Editing a book, dark theme" width="49%" />

</div>

---

## What it does

- **Text PDFs become real books.** Vélin rebuilds paragraphs and chapters, joins hyphenated words, follows columns, and drops page numbers and running headers. The result is an EPUB whose text adapts to the screen.
- **Comics and scanned PDFs become CBZ**, one image per page, scaled down to 1920 px high.
- **EPUB and CBZ files are taken as they are.**
- **Title, author, ISBN and cover are written into the file itself**, so they follow the book to every device. The rest of the file is left untouched.
- **Wi-Fi:** open the server and scan the QR code, or type the address on the e-reader. The page is plain HTML and also works without JavaScript. Interrupted downloads can resume.
- **Pick the format on the web page.** Novels come as EPUB, PDF, TXT or CBZ; comics as CBZ, PDF or EPUB. Vélin converts them on the PC at the first download. A novel imported from a PDF gives back that original PDF.
- **USB or SD card:** plugged-in readers and cards are offered directly, or choose any folder. A different file with the same name is never replaced without asking.

Your original files are **never modified**: Vélin works on its own copies.

C++20, Win32, Direct2D and DirectWrite. PDF pages are rendered by the engine built into Windows; PDF text extraction, EPUB, ZIP, QR code and server are part of the app. It needs no .NET, Electron or browser runtime, and does not connect to any online service, except GitHub once a day to look for a new version (you can turn this off).

## Install

Download **`Velin-1.2.0-Setup.exe`** from the [Releases](https://github.com/Masafir/Velin/releases) page and run it. It installs into your Windows account, without administrator rights, and can add Vélin to “Open with” for EPUB, CBZ and PDF files. Your default apps are not changed. Prefer a portable version? Get `Velin-1.2.0-x64.zip`, unzip it and run `Velin.exe`.

**Updates:** once a day, Vélin asks GitHub for the number of the latest version. If there is a new one, a **“Mise à jour”** (update) button appears at the top of the window: one click downloads it, checks its SHA-256 and installs it. Nothing about you or your files is sent, and nothing is downloaded without a click. To turn the daily check off, untick **“Vérifier les mises à jour une fois par jour”** in the ⋯ menu.

The first time you open the server, Windows may ask whether to allow Vélin on the network: allow **private networks**.

## Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+O`, or drag and drop | Add books |
| `Ctrl+S` | Save the book being edited |
| `Ctrl+E` | Export the whole library |
| Arrow keys, `Enter` | Browse, open a book |
| `Tab` / `Shift+Tab` | Next / previous control |
| `Esc` | Close the panel |

## Build

Requirements: Visual Studio Build Tools 2022 or later with the C++ Desktop component, CMake and the Windows SDK.

```powershell
.\build.ps1
```

The executable is written to `dist\Velin.exe`, with the MSVC runtime linked statically. To produce the installer and the portable archive, run `.\packaging\build-release.ps1`, which needs [Inno Setup 6](https://jrsoftware.org/isinfo.php). Regenerate the icon with `python tools\make_icon.py` (requires Pillow).

Tests: `cmake --build build --config Release --target VelinTests`, then `build\Release\VelinTests.exe`. `VelinTests convertir <book> <folder>` converts a file without opening the app.

The library is stored in `%LOCALAPPDATA%\Velin\`. Set `VELIN_DATA` to use another folder.

| To change | File |
| :--- | :--- |
| PDF reading, text extraction | `src/core/pdf.cpp`, `src/core/pdftext.cpp` |
| Paragraphs, chapters, headers | `src/core/reflow.cpp` |
| Conversion to other formats, PDF typesetting | `src/core/formats.cpp`, `src/core/booktext.cpp`, `src/core/typeset.cpp` |
| EPUB writing | `src/core/compose.cpp` |
| Metadata and cover of existing books | `src/core/epub.cpp`, `src/core/cbz.cpp` |
| Library, export, server | `src/core/library.cpp`, `src/core/export.cpp`, `src/core/server.cpp` |
| Drawing, actions, window | `src/ui/render.cpp`, `src/ui/actions.cpp`, `src/ui/window.cpp` |

## Current limitations

- **The server page has no password.** While the server is open, anyone on the same network can download the books. It is closed when the app starts.
- **No OCR:** a scanned novel is treated as a comic, as page images. So are encrypted PDFs.
- **PDF layout is lost on purpose:** in a text PDF, images are kept in reading order, but tables and footnotes become plain paragraphs.
- **No CBR, no DRM-protected books, no Kindle format.** Kindles do not read EPUB files copied over USB; use Amazon's “Send to Kindle”.
- **A PDF or TXT made from an EPUB is a new, simple layout** (A5, one font). Titles, bold, italics, centering and images are kept; tables, links and the book's own fonts are not.
- Files are limited to 4 GB.
- The executable is **not signed**: Windows SmartScreen may show a warning.

## License

MIT.
