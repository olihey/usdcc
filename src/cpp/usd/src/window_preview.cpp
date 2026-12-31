#include "usdcc/usd/window_preview.h"

#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/shading_preview_widget.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <QPainter>
#include <QPixmap>
#include <QWidget>

namespace usdcc::usd {

QImage captureWindowPreview(QWidget* window) {
    if (!window) return {};
    // The widgets draw themselves, whatever covers the window or wherever it is
    // (minimized, on a locked screen). A viewport is a native window of its own that
    // grab() leaves black, so its last frame goes in its place: a panel's, and the
    // Material Editor's preview. One that isn't exposed draws nothing, and is left as
    // grab() has it rather than shown with a frame from before.
    QImage image = window->grab().toImage();
    if (image.isNull()) return image;
    QPainter painter(&image);
    const QPoint origin = window->mapToGlobal(QPoint(0, 0));
    // A floating panel is a window of its own, in front of this one or beside it: its
    // viewport isn't in the picture.
    const QWidget* top = window->window();
    const auto paintFrame = [&painter, origin, top](const QWidget* owner, HydraViewportWindow* viewport) {
        if (!owner->isVisible() || owner->window() != top) return;
        if (!viewport || !viewport->isVisible() || !viewport->isExposed()) return;
        const QImage frame = viewport->grabFrame();
        if (frame.isNull()) return;
        const QRect where(viewport->mapToGlobal(QPoint(0, 0)) - origin, viewport->size());
        painter.drawImage(where, frame);
    };
    for (const ViewportViewPanel* panel : window->findChildren<ViewportViewPanel*>()) {
        paintFrame(panel, panel->hydraWindow());
    }
    // With nothing to show, the preview hides its viewport and has a text in its place.
    for (const ShadingPreviewWidget* preview : window->findChildren<ShadingPreviewWidget*>()) {
        paintFrame(preview, preview->viewport());
    }
    return image;
}

}  // namespace usdcc::usd
