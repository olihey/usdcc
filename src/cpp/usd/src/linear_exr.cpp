#include "usdcc/usd/linear_exr.h"

#ifdef USDCC_HAS_OPENEXR
#include <OpenEXR/ImfChannelList.h>
#include <OpenEXR/ImfFrameBuffer.h>
#include <OpenEXR/ImfHeader.h>
#include <OpenEXR/ImfInputPart.h>
#include <OpenEXR/ImfMultiPartInputFile.h>
#include <OpenEXR/ImfMultiPartOutputFile.h>
#include <OpenEXR/ImfOutputFile.h>
#include <OpenEXR/ImfOutputPart.h>
#include <OpenEXR/ImfPartType.h>
#include <OpenEXR/ImfStandardAttributes.h>
#include <OpenEXR/ImfStringAttribute.h>
#endif

#include <algorithm>
#include <cstddef>
#include <exception>
#include <set>

namespace usdcc::usd {

bool linearExrAvailable() {
#ifdef USDCC_HAS_OPENEXR
    return true;
#else
    return false;
#endif
}

bool writeLinearExr(const std::string& path, const float* rgba, int width, int height, std::string* error,
                    size_t rowFloats) {
    const auto fail = [error](std::string why) {
        if (error) *error = std::move(why);
        return false;
    };
    if (!rgba || width < 1 || height < 1) return fail("no pixels");
#ifdef USDCC_HAS_OPENEXR
    if (rowFloats == 0) rowFloats = size_t(width) * 4;
    try {
        Imf::Header header(width, height);
        header.compression() = Imf::ZIP_COMPRESSION;
        // The working space: linear Rec.709 primaries, D65 (OpenEXR's default chromaticities).
        Imf::addChromaticities(header, Imf::Chromaticities());
        Imf::FrameBuffer frame;
        const char* names[] = {"R", "G", "B", "A"};
        for (int c = 0; c < 4; ++c) {
            header.channels().insert(names[c], Imf::Channel(Imf::FLOAT));
            frame.insert(names[c], Imf::Slice(Imf::FLOAT, reinterpret_cast<char*>(const_cast<float*>(rgba + c)),
                                              sizeof(float) * 4, sizeof(float) * rowFloats));
        }
        Imf::OutputFile file(path.c_str(), header);
        file.setFrameBuffer(frame);
        file.writePixels(height);
        return true;
    } catch (const std::exception& exception) {
        return fail(exception.what());
    }
#else
    (void)path;
    (void)rowFloats;
    return fail("usdcc was built without OpenEXR");
#endif
}

bool writeLinearExrLayers(const std::string& path, const std::vector<LinearExrLayer>& layers, int width, int height,
                          std::string* error) {
    const auto fail = [error](std::string why) {
        if (error) *error = std::move(why);
        return false;
    };
    if (layers.empty() || width < 1 || height < 1) return fail("no pixels");
#ifdef USDCC_HAS_OPENEXR
    try {
        struct Part {
            std::string name;
            Imf::Header header;
            Imf::FrameBuffer frame;
        };
        std::vector<Part> parts;
        for (const LinearExrLayer& layer : layers) {
            if (!layer.rgba) return fail("a layer without pixels");
            const bool plain = layer.name.empty() || layer.name == "color";
            const std::string partName = !layer.part.empty() ? layer.part : plain ? "color"
                                                                                  : layer.name;
            auto part = std::find_if(parts.begin(), parts.end(), [&](const Part& p) { return p.name == partName; });
            if (part == parts.end()) {
                part = parts.insert(parts.end(), {partName, Imf::Header(width, height), {}});
                part->header.compression() = Imf::ZIP_COMPRESSION;
                part->header.setName(partName);
                part->header.setType(Imf::SCANLINEIMAGE);
                Imf::addChromaticities(part->header, Imf::Chromaticities());
            }
            for (const auto& [name, value] : layer.metadata) {
                part->header.insert(name, Imf::StringAttribute(value));
                parts.front().header.insert(name, Imf::StringAttribute(value));
            }
            const std::string prefix = plain ? std::string() : layer.name + ".";
            const char* rgbaNames[] = {"R", "G", "B", "A"};
            const int count = layer.channels == 1 ? 1 : 4;
            for (int c = 0; c < count; ++c) {
                const std::string name = prefix + (count == 1 ? "Y" : rgbaNames[c]);
                if (part->header.channels().findChannel(name)) return fail("two layers named " + layer.name);
                part->header.channels().insert(name, Imf::Channel(Imf::FLOAT));
                part->frame.insert(name, Imf::Slice(Imf::FLOAT, reinterpret_cast<char*>(const_cast<float*>(layer.rgba + c)),
                                                    sizeof(float) * 4, sizeof(float) * 4 * size_t(width)));
            }
        }
        std::vector<Imf::Header> headers;
        headers.reserve(parts.size());
        for (const Part& part : parts) headers.push_back(part.header);
        Imf::MultiPartOutputFile file(path.c_str(), headers.data(), static_cast<int>(headers.size()));
        for (size_t p = 0; p < parts.size(); ++p) {
            Imf::OutputPart out(file, static_cast<int>(p));
            out.setFrameBuffer(parts[p].frame);
            out.writePixels(height);
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(exception.what());
    }
#else
    (void)path;
    return fail("usdcc was built without OpenEXR");
#endif
}

bool readLinearExr(const std::string& path, std::vector<float>& rgba, int& width, int& height, std::string* error,
                   const std::string& layer) {
    const auto fail = [error](std::string why) {
        if (error) *error = std::move(why);
        return false;
    };
#ifdef USDCC_HAS_OPENEXR
    try {
        Imf::MultiPartInputFile parts(path.c_str());
        // The part with the layer asked for; else the first.
        int part = 0;
        if (!layer.empty()) {
            for (int p = 0; p < parts.parts(); ++p) {
                const Imf::ChannelList& channels = parts.header(p).channels();
                if (!channels.findChannel(layer + ".R") && !channels.findChannel(layer + ".Y")) continue;
                part = p;
                break;
            }
        }
        Imf::InputPart file(parts, part);
        const Imath::Box2i window = file.header().dataWindow();
        width = window.max.x - window.min.x + 1;
        height = window.max.y - window.min.y + 1;
        if (width < 1 || height < 1) return fail("the image is empty");
        // The layer asked for; else the plain channels, else the first layer's ("diffuse.R"...).
        const Imf::ChannelList& channels = file.header().channels();
        std::string prefix;
        if (!layer.empty()) {
            prefix = layer + ".";
            if (!channels.findChannel((prefix + "R").c_str()) && !channels.findChannel((prefix + "Y").c_str())) {
                return fail("no layer '" + layer + "'");
            }
        } else if (!channels.findChannel("R") && !channels.findChannel("Y")) {
            std::set<std::string> layers;
            channels.layers(layers);
            if (!layers.empty()) prefix = *layers.begin() + ".";
        }
        const bool gray = !channels.findChannel((prefix + "R").c_str()) && channels.findChannel((prefix + "Y").c_str());
        rgba.assign(size_t(width) * size_t(height) * 4, 0.0f);
        Imf::FrameBuffer frame;
        // The slices are addressed by the data window's coordinates.
        const std::ptrdiff_t pixel = std::ptrdiff_t(sizeof(float) * 4);
        char* base = reinterpret_cast<char*>(rgba.data()) -
                     (std::ptrdiff_t(window.min.x) + std::ptrdiff_t(window.min.y) * width) * pixel;
        const char* rgbaNames[] = {"R", "G", "B", "A"};
        std::vector<std::string> names;
        names.reserve(4);
        for (int c = 0; c < 4; ++c) {
            // Grey: Y into R only (a frame buffer keeps one slice a channel), copied to G and B
            // below.
            if (gray && (c == 1 || c == 2)) continue;
            names.push_back(prefix + (gray && c == 0 ? std::string("Y") : std::string(rgbaNames[c])));
            frame.insert(names.back().c_str(), Imf::Slice(Imf::FLOAT, base + sizeof(float) * c, sizeof(float) * 4,
                                                          sizeof(float) * 4 * size_t(width), 1, 1, c == 3 ? 1.0 : 0.0));
        }
        file.setFrameBuffer(frame);
        file.readPixels(window.min.y, window.max.y);
        if (gray) {
            for (size_t i = 0; i < rgba.size(); i += 4) rgba[i + 1] = rgba[i + 2] = rgba[i];
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(exception.what());
    }
#else
    (void)path;
    (void)layer;
    rgba.clear();
    width = height = 0;
    return fail("usdcc was built without OpenEXR");
#endif
}

}  // namespace usdcc::usd
