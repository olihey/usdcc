#pragma once

// Linear images to and from OpenEXR (docs/done/COLOR_MANAGEMENT.md §6): what a render view panel's
// Save Image writes for "OpenEXR, linear", the renderer's working-space values with no view
// transform. OpenEXR comes from the OpenUSD install, as OpenColorIO does; built without it,
// linearExrAvailable() is false and nothing is written. Qt-free.

#include <map>
#include <string>
#include <vector>

namespace usdcc::usd {

// Whether usdcc was built with OpenEXR.
bool linearExrAvailable();

// Writes `rgba` (width × height pixels of R, G, B, A floats, top row first, `rowFloats`
// floats from one row to the next; 0 for width × 4) to `path`: float R, G, B and A channels,
// ZIP-compressed, with the working space's chromaticities (Rec.709 primaries, D65) in the
// header. False, with `error` saying why, when it can't.
bool writeLinearExr(const std::string& path, const float* rgba, int width, int height, std::string* error = nullptr,
                    size_t rowFloats = 0);

// One layer of a multi-layer EXR: `rgba` as writeLinearExr() takes it. A layer named "" or
// "color" has the plain R, G, B and A channels; another has "<name>.R" and so on, as Nuke
// and OpenEXR's viewers read layers. `channels` 1 writes only "<name>.Y" from R (depth, ids).
struct LinearExrLayer {
    std::string name;
    const float* rgba = nullptr;
    int channels = 4;
    // The part it goes in, with the other layers of that name; "" for one of its own name.
    std::string part;
    // String attributes for its part's header, such as Cryptomatte's manifest. They go in the
    // first part's too, the only one some programs read them from.
    std::map<std::string, std::string> metadata;
};

// Several layers of one image size in one file (final renders' AOVs, docs/done/FINAL_RENDER.md
// §4.3): a file of several parts, so that a program reads only those it needs, or an ordinary
// one when all are in the same part. False, with `error` saying why, when it can't.
bool writeLinearExrLayers(const std::string& path, const std::vector<LinearExrLayer>& layers, int width, int height,
                          std::string* error = nullptr);

// An EXR's plain R, G, B and A channels (a missing one: 0, A: 1) as float RGBA, top row
// first, into `rgba` (width x height x 4 floats). A file without plain channels gives its
// first layer's. Of a file of several parts, the first has those. `layer`, when given, reads that
// layer's ("<layer>.R"..., or "<layer>.Y" into R, G and B) instead, in whichever part it is,
// failing when the file has none. False, with `error` saying why, when it can't be read.
bool readLinearExr(const std::string& path, std::vector<float>& rgba, int& width, int& height,
                   std::string* error = nullptr, const std::string& layer = std::string());

}  // namespace usdcc::usd
