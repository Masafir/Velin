#pragma once
// Conversion d'un livre de la bibliothèque vers un autre format, à la demande.
#include <string>
#include <string_view>
#include <vector>

#include "core/book.h"

namespace velin {

// Formats proposés, celui de la bibliothèque en premier.
const std::vector<std::string>& Formats(bool comic);

// Écrit `out` au format `format`. `pdf` : PDF d'origine d'un roman, vide si absent. Lève Error ou Cancelled.
void ConvertBook(const std::wstring& source, bool comic, const std::wstring& pdf, std::string_view format,
                 const std::wstring& out, const CancelFlag& cancel);

} // namespace velin
