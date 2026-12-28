#pragma once

#include <QObject>
#include <QPoint>
#include <QPointer>

namespace ads {
class CAutoHideDockContainer;
class CFloatingDragPreview;
}  // namespace ads

namespace usdcc::ui {

// Dragging a slid-out panel by its title, in place of ADS's title bar. ADS hides the panel as
// the drag starts. In the app the panel is a native window, and one that is hidden gets no more
// of the mouse, not even the release: ADS's preview of the panel would stay on the screen. Here
// the panel is moved out of the window's sight instead, and hidden once the button is up. The
// preview, the drop areas and the drop are ADS's own.
//
// Private to usdcc_ui. A child of the panel's container.
class SlidOutDrag : public QObject {
public:
    explicit SlidOutDrag(ads::CAutoHideDockContainer* container);
    // Closes the preview of a drag that is under way.
    ~SlidOutDrag() override;

    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void start();
    void finish();
    // Drops nothing: the preview closes, and the panel is collapsed to its tab as it was.
    void cancel();

    ads::CAutoHideDockContainer* m_container;
    QPointer<ads::CFloatingDragPreview> m_preview;  // while dragging
    // From a press on the title bar to the release. A cancelled drag stays held, and drags nothing.
    bool m_held = false;
    bool m_cancelled = false;
    QPoint m_pressedAt;  // on the title bar
};

}  // namespace usdcc::ui
