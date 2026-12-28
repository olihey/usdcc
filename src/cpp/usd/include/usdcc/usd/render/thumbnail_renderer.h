#pragma once

// Thumbnails of USD files, drawn by Storm on a thread of its own (docs/in-progress/ASSET_BROWSER.md
// §4.2): a shader Storm hasn't seen takes seconds to compile, and nothing can stop it. The file is
// opened there too, without a layer the app has open (usdcc/usd/private_stage.h). One at a time, in
// the order they are asked for. From the UI thread only.

#include "usdcc/core/export.h"
#include "usdcc/usd/private_stage.h"

#include <pxr/usd/ar/resolverContext.h>

#include <QImage>
#include <QObject>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace usdcc::render {

struct ThumbnailJob {
    std::string file;  // on disk, a server's logical path, or a format a plugin reads
    PXR_NS::ArResolverContext context;
    std::uint64_t maxBytes = 0;  // of the file and the layers it brings in; 0: any size
    int side = 512;
    std::string shape;  // what a material is shown on
    std::string hdri;
    // What the opened file needs before it is looked at. Called on the render thread.
    std::function<void(const usdcc::usd::PrivateStage& file)> prepare;
};

struct ThumbnailResult {
    enum class Kind {
        Drawn,
        Nothing,      // the file has nothing to show
        TooLarge,     // for the job's maxBytes
        Failed,       // it couldn't be read or drawn
        Unavailable,  // Storm can't draw on this machine, this file or any other
    };
    Kind kind = Kind::Failed;
    QImage image;  // square, its background transparent
    std::string why;
};

class USDCC_RENDER_API ThumbnailRenderer : public QObject {
    Q_OBJECT

public:
    explicit ThumbnailRenderer(QObject* parent = nullptr);
    // Waits for the call to Storm that is running. What wasn't done by then never is.
    ~ThumbnailRenderer() override;

    // Calls `done` on the UI thread.
    void render(ThumbnailJob job, std::function<void(const ThumbnailResult&)> done);
    // Whether one is being made or waits.
    bool busy() const { return m_unfinished > 0; }

private:
    class Thread;
    std::unique_ptr<Thread> m_thread;  // from the first render() on
    int m_unfinished = 0;
};

}  // namespace usdcc::render
