#pragma once

#include "usdcc/core/export.h"
#include "usdcc/usd/usda_syntax.h"

#include <QString>

#include <functional>
#include <string>
#include <vector>

namespace usdcc::usd::usda {

// Completion while editing USDA (docs/in-progress/USDA_VIEW.md §11.4): what fits where the cursor
// is, worked out from the text around it and USD's registries at the time, so plugins and
// generated schema libraries count. Kept apart from any widget, so it's tested on text.
struct CompletionItem {
    QString text;    // what goes in
    QString kind;    // "keyword", "type", "prim type", "api", "property", "metadata", "token", "path", "file"
    QString detail;  // an attribute's type and documentation, ...
};

struct CompletionResult {
    int start = -1;  // the column in the cursor's line where the replaced text starts
    std::vector<CompletionItem> items;
};

// The text, a line at a time, so a big document isn't copied for each keystroke.
struct CompletionSource {
    int lineCount = 0;
    std::function<QString(int line)> line;  // without its line end
    // The state line `line` starts in, as the highlighter left it; none: Outside.
    std::function<State(int line)> lineState;
    // Prim paths for </...>: the stage's, or else the ones the text defines. None: no paths.
    std::function<std::vector<std::string>()> primPaths;
    // Where a relative asset path starts from (the layer's folder); empty: no files offered.
    QString assetDirectory;
    // A schema library's schema.usda (docs/done/SCHEMAS.md): usdGenSchema's customData keys too.
    bool schemaFile = false;
};

// What fits at `column` of `line` (0-based, UTF-16). Not `explicitly` (as you type), a name
// needs two characters typed first; a string, a path or an asset path opens at once.
USDCC_USD_UI_API CompletionResult completions(const CompletionSource& source, int line, int column, bool explicitly);

}  // namespace usdcc::usd::usda
