#pragma once

// A file opened as a stage that shares no layer with the rest of the app, to be read on another
// thread (docs/in-progress/ASSET_BROWSER.md §4.2). OpenUSD keeps one SdfLayer per file for the
// whole process: a stage opened on a worker has the same layers as the stage a user opens a moment
// later, and an edit there reaches into the worker's stage while it is read. Qt-free.

#include <pxr/usd/ar/resolverContext.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <cstdint>
#include <string>
#include <vector>

namespace usdcc::usd {

struct PrivateStage {
    PXR_NS::UsdStageRefPtr stage;                   // null when it couldn't be opened
    std::vector<PXR_NS::SdfLayerRefPtr> layers;     // the copies, the file's own first
    std::uint64_t bytes = 0;                        // the size of all of them as files
    bool tooLarge = false;                          // they are more than `maxBytes`: not opened
    std::string error;                              // why there is no stage
};

// `file` (on disk, on a server, or any format a plugin reads) with everything it references, its
// payloads loaded. Each layer is an anonymous copy, a file's as it is on disk and not as it is open
// elsewhere, and their asset paths are absolute. The layers of every variant are read, chosen or
// not. An empty path in an array of them is left out.
// Shared after all: value clips, and a reference with file format arguments.
// `maxBytes` 0: no limit. For any thread, and for one at a time.
PrivateStage openPrivateStage(const std::string& file, const PXR_NS::ArResolverContext& context = {}, std::uint64_t maxBytes = 0);

}  // namespace usdcc::usd
