#pragma once

#include <DockManager.h>

#include <QSize>
#include <Qt>

class QWidget;

// The edges and the centre of the main window's dock layout: what's docked at an edge, and
// docking a view panel at one or between them (docs/done/WORKSPACES.md §7.4).
namespace usdcc::ui {

class ViewPanel;

namespace dock_edges {

// Of the window, for what gets an edge of its own, until the user says otherwise.
inline constexpr double kDefaultShare = 0.25;

bool isVerticalEdge(Qt::DockWidgetArea area);
ads::DockWidgetArea adsArea(Qt::DockWidgetArea area);

// Whether ADS shows anything in `widget`, a dock area or a splitter: also right before the
// window is shown, when nothing in it counts as visible yet.
bool showsPanels(const QWidget* widget);

// Gives `child`, a splitter's, that share of `window`'s width (at a left or right `edge`) or
// height; the others keep their proportions.
void giveShare(QWidget* child, Qt::DockWidgetArea edge, const QSize& window, double share);

// Docks `panel`, which has no place yet, at `edge`: as a tab of the area that's there, else in
// one of its own along the whole edge. Docked side panels stay further out. With `toFront`
// off, the tab in front of an area it joins stays there.
void dockAt(ViewPanel* panel, ads::CDockManager* manager, Qt::DockWidgetArea edge, bool toFront);

// Docks `panel`, which has no place yet, between the edges: as a tab of the viewport area
// (workspace::viewportArea()), else of any area with a viewport, else of the largest one that
// shows view panels. `toFront` as above.
void dockInCentre(ViewPanel* panel, ads::CDockManager* manager, bool toFront);

}  // namespace dock_edges

}  // namespace usdcc::ui
