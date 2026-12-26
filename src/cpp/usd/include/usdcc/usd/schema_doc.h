#pragma once

#include <string>

namespace usdcc::usd {

// A schema's documentation, as its schema.usda writes it, as Qt rich text
// (docs/done/SCHEMAS.md §4). USD's docs are plain text with Doxygen and Markdown in
// them: paragraphs, \section titles, "- " and \li lists, \code blocks, \em, \c,
// \b, \ref, \note and \sa, __bold__, *italic*, _italic_, `code`, and a few HTML tags. What can't be
// shown here (\image, \snippet, \anchor, \todo) is left out; any other HTML is
// escaped. Qt-free.
std::string schemaDocHtml(const std::string& text);

}  // namespace usdcc::usd
