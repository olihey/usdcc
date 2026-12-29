#pragma once

#include <QObject>
#include <QPoint>
#include <QPointer>

namespace ads {
class CAutoHideDockContainer;
class CAutoHideTab;
class CFloatingDragPreview;
}  // namespace ads

namespace usdcc::ui {

// Dragging a slid-out panel by its title, in place of ADS's title bar. ADS hides the panel as
// the drag starts. In the app the panel is a native window, and one that is hidden gets no more
// of the mouse, not even the release: ADS's preview of the panel would stay on the screen. Here
// the panel is moved out of the window's sight instead, and hidden once the button is up. The
// preview, the drop areas and the drop are ADS's own: the panel's tab at the edge, which can be
// dragged too and hides nothing, is given the drag.
//
// Dropped from either, the panel gets its tab back.
//
// Private to usdcc_ui. A child of the panel's container.
class SlidOutDrag : public QObject {
    Q_OBJECT

public:
    explicit SlidOutDrag(ads::CAutoHideDockContainer* container);
    // Closes the preview of a drag that is under way.
    ~SlidOutDrag() override;

    bool eventFilter(QObject* watched, QEvent* event) override;

private Q_SLOTS:
    // By Escape, or by another app coming to the front.
    void dragCancelled();

private:
    void start();
    void finish();
    // What ends the tab's part of a drag. It drops the panel, unless the drag was cancelled.
    void releaseTab();
    // Drops nothing: the preview closes, and the panel is collapsed to its tab as it was.
    void cancel();

    ads::CAutoHideDockContainer* m_container;
    QPointer<ads::CAutoHideTab> m_tab;
    // While dragging. ADS's library doesn't export its class: only what is virtual can be called,
    // and only QObject's own of it can be asked for (no `qobject_cast`, no `&Class::signal`).
    QPointer<ads::CFloatingDragPreview> m_preview;
    // From a press on the title bar to the release. A cancelled drag stays held, and drags nothing.
    bool m_held = false;
    bool m_cancelled = false;
    QPoint m_pressedAt;  // on the title bar
};

}  // namespace usdcc::ui
