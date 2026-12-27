#pragma once
#include "core/book.h"
#include "core/reflow.h"

namespace velin {

// Écrit un EPUB 3 (avec table des matières EPUB 2) à partir de chapitres.
void WriteEpub(const std::wstring& path, const Meta& meta, const Image* cover, const std::vector<Chapter>& chapters);

} // namespace velin
