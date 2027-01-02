#include "dock_edges.h"

#include "usdcc/ui/main_window.h"
#include "usdcc/ui/panel_maximizer.h"
#include "usdcc/ui/side_panel.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/ui/workspace_applier.h"

#include <DockAreaWidget.h>
#include <DockWidget.h>

#include <QApplication>
#include <QPointer>
#include <QSizePolicy>
#include <QSplitter>
#include <QTimer>
#include <QVariantMap>

#include <algorithm>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

namespace usdcc::ui::dock_edges {

namespace {

// A viewport with an edge of its own is there to be worked in beside the others.
constexpr double kViewportShare = 0.5;

// The splitters around `widget`, the outermost first.
QList<QSplitter*> splittersAround(const QWidget* widget) {
    QList<QSplitter*> around;
    for (auto* splitter = qobject_cast<QSplitter*>(widget->parentWidget()); splitter;
         splitter = qobject_cast<QSplitter*>(splitter->parentWidget())) {
        around.prepend(splitter);
    }
    return around;
}

// The children of a splitter that show view panels.
QList<QWidget*> viewChildren(const QSplitter* splitter) {
    QList<QWidget*> children;
    for (int i = 0; i < splitter->count(); ++i) {
        QWidget* child = splitter->widget(i);
        if (showsPanels(child) && !SidePanel::holdsOnlySidePanels(child)) children << child;
    }
    return children;
}

// The areas in `widget` that show view panels, from the top left.
void collectViewAreas(QWidget* widget, QList<ads::CDockAreaWidget*>* areas) {
    if (auto* area = qobject_cast<ads::CDockAreaWidget*>(widget)) {
        *areas << area;
    } else if (auto* splitter = qobject_cast<QSplitter*>(widget)) {
        for (QWidget* child : viewChildren(splitter)) collectViewAreas(child, areas);
    }
}

QList<ads::CDockAreaWidget*> viewAreas(const ads::CDockManager* manager) {
    QList<ads::CDockAreaWidget*> areas;
    for (ads::CDockAreaWidget* area : manager->openedDockAreas()) {
        if (area->isAutoHide()) continue;
        const QList<QSplitter*> around = splittersAround(area);
        if (!around.isEmpty() && !viewChildren(around.front()).isEmpty()) collectViewAreas(around.front(), &areas);
        break;
    }
    return areas;
}

bool holdsViewport(const ads::CDockAreaWidget* area) {
    const QList<ads::CDockWidget*> open = area->openedDockWidgets();
    return std::any_of(open.begin(), open.end(), [](ads::CDockWidget* dock) {
        const auto* panel = qobject_cast<ViewPanel*>(dock);
        return panel && workspace::isViewport(panel);
    });
}

bool leadsTo(const QWidget* child, const ads::CDockAreaWidget* area) { return child == area || child->isAncestorOf(area); }

// How deep in the layout an area is at an edge, and how many others are further out: the
// smallest is the outermost.
using Depth = std::pair<int, int>;

// Where `area` is at `edge`; nothing when it isn't. With `centre` (the other areas with viewports),
// it is when it's on that side of them, even if something else runs along the whole of another
// edge. Without, when nothing is between it and the edge, and something is on its other side.
std::optional<Depth> depthAt(ads::CDockAreaWidget* area, Qt::DockWidgetArea edge,
                             const QList<ads::CDockAreaWidget*>& centre) {
    const Qt::Orientation along = isVerticalEdge(edge) ? Qt::Horizontal : Qt::Vertical;
    const bool first = edge == Qt::LeftDockWidgetArea || edge == Qt::TopDockWidgetArea;
    const QList<QSplitter*> around = splittersAround(area);
    std::optional<Depth> found;
    for (int level = 0; level < around.size(); ++level) {
        QList<QWidget*> children = viewChildren(around[level]);
        if (!first) std::reverse(children.begin(), children.end());
        int mine = -1;
        int nearest = -1;  // the first child from the edge that leads to the centre
        for (int i = 0; i < children.size(); ++i) {
            if (leadsTo(children[i], area)) {
                mine = i;
            } else if (nearest < 0 && std::any_of(centre.begin(), centre.end(), [&](const auto* one) { return leadsTo(children[i], one); })) {
                nearest = i;
            }
        }
        if (!centre.isEmpty()) {
            // The innermost split between it and the centre says which side it's on.
            if (nearest < 0) continue;
            found.reset();
            if (around[level]->orientation() == along && mine < nearest) found = Depth(level, mine);
        } else if (around[level]->orientation() == along && children.size() > 1) {
            if (mine != 0) return std::nullopt;
            if (!found) found = Depth(level, 0);
        }
    }
    return found;
}

// The area `panel` is a tab of at `edge`: one with a panel of its class first, then the
// outermost. Null when nothing is there.
ads::CDockAreaWidget* areaAt(const ViewPanel* panel, const ads::CDockManager* manager, Qt::DockWidgetArea edge) {
    const QList<ads::CDockAreaWidget*> areas = viewAreas(manager);
    QList<ads::CDockAreaWidget*> viewports;
    std::copy_if(areas.begin(), areas.end(), std::back_inserter(viewports), holdsViewport);
    ads::CDockAreaWidget* best = nullptr;
    std::pair<bool, Depth> bestRank;
    for (ads::CDockAreaWidget* area : areas) {
        QList<ads::CDockAreaWidget*> centre = viewports;
        // Only a viewport joins viewports, those on that side of the others: the only ones are
        // the centre, at no edge.
        if (centre.removeOne(area) && (centre.isEmpty() || !workspace::isViewport(panel))) continue;
        const std::optional<Depth> depth = depthAt(area, edge, centre);
        if (!depth) continue;
        const QList<ads::CDockWidget*> open = area->openedDockWidgets();
        const bool sameClass = std::any_of(open.begin(), open.end(), [panel](const ads::CDockWidget* dock) {
            return dock->metaObject() == panel->metaObject();
        });
        const std::pair<bool, Depth> rank(!sameClass, *depth);
        if (!best || rank < bestRank) {
            best = area;
            bestRank = rank;
        }
    }
    return best;
}

void joinArea(ViewPanel* panel, ads::CDockManager* manager, ads::CDockAreaWidget* area, bool toFront) {
    ads::CDockWidget* front = area->currentDockWidget();
    manager->addDockWidgetTabToArea(panel, area);
    (toFront || !front ? panel : front)->setAsCurrentTab();
}

// The side panels docked at the edges, off them while a view panel is docked at one: ADS puts
// that outside everything else.
class SidePanelsAside {
public:
    explicit SidePanelsAside(const MainWindow* window) {
        if (!window) return;
        for (SidePanel* panel : window->sidePanels()) {
            if (panel->isCollapsed() || panel->isFloating() || panel->area() == Qt::NoDockWidgetArea) continue;
            ads::CDockAreaWidget* area = panel->dockAreaWidget();
            m_panels.push_back({panel, panel->place(), int(splittersAround(area).size()), int(area->dockWidgets().indexOf(panel)),
                                area->currentDockWidget() == panel});
        }
        // The innermost first, as each goes outside those before it; then in tab order.
        std::stable_sort(m_panels.begin(), m_panels.end(), [](const Aside& a, const Aside& b) {
            return std::pair(-a.depth, a.tab) < std::pair(-b.depth, b.tab);
        });
        for (const Aside& aside : m_panels) aside.panel->setCollapsed(true);
    }
    void putBack() const {
        for (const Aside& aside : m_panels) aside.panel->setPlace(aside.place);
        for (const Aside& aside : m_panels) {
            if (aside.inFront) aside.panel->setAsCurrentTab();
        }
    }

private:
    struct Aside {
        SidePanel* panel;
        QVariantMap place;
        int depth;
        int tab;
        bool inFront;
    };
    std::vector<Aside> m_panels;
};

}  // namespace

bool isVerticalEdge(Qt::DockWidgetArea area) { return area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea; }

ads::DockWidgetArea adsArea(Qt::DockWidgetArea area) {
    switch (area) {
        case Qt::LeftDockWidgetArea:
            return ads::LeftDockWidgetArea;
        case Qt::RightDockWidgetArea:
            return ads::RightDockWidgetArea;
        case Qt::TopDockWidgetArea:
            return ads::TopDockWidgetArea;
        default:
            return ads::BottomDockWidgetArea;
    }
}

bool showsPanels(const QWidget* widget) {
    if (auto* area = qobject_cast<const ads::CDockAreaWidget*>(widget)) return area->openDockWidgetsCount() > 0;
    auto* splitter = qobject_cast<const QSplitter*>(widget);
    if (!splitter) return false;
    for (int i = 0; i < splitter->count(); ++i) {
        if (showsPanels(splitter->widget(i))) return true;
    }
    return false;
}

void giveShare(QWidget* child, Qt::DockWidgetArea edge, const QSize& window, double share) {
    auto* splitter = child ? qobject_cast<QSplitter*>(child->parentWidget()) : nullptr;
    if (!splitter) return;
    const QList<int> current = splitter->sizes();
    int total = 0;
    int others = 0;
    for (int i = 0; i < splitter->count(); ++i) {
        if (!showsPanels(splitter->widget(i))) continue;
        total += current[i];
        if (splitter->widget(i) != child) others += current[i];
    }
    const bool laidOut = total >= 100;
    const int want = laidOut ? std::min(total - 1, int(share * (isVerticalEdge(edge) ? window.width() : window.height())))
                             : int(share * 10000);
    if (!laidOut) total = 10000;
    QList<int> sizes;
    for (int i = 0; i < splitter->count(); ++i) {
        if (!showsPanels(splitter->widget(i))) {
            sizes << 0;
        } else if (splitter->widget(i) == child) {
            sizes << want;
        } else {
            sizes << std::max(1, others > 0 ? int(double(total - want) * current[i] / others) : total - want);
        }
    }
    splitter->setSizes(sizes);
}

void dockAt(ViewPanel* panel, ads::CDockManager* manager, Qt::DockWidgetArea edge, bool toFront) {
    if (ads::CDockAreaWidget* area = areaAt(panel, manager, edge)) {
        joinArea(panel, manager, area, toFront);
        return;
    }

    auto* window = qobject_cast<MainWindow*>(manager->window());
    // A maximized area hides the rest of the layout, and restores sizes that fit it as it was.
    if (window && window->panelMaximizer()) window->panelMaximizer()->restore();
    const bool updates = manager->updatesEnabled();
    manager->setUpdatesEnabled(false);
    // Moved, a panel passes its focus on, and the current stage follows the focus to another
    // panel's stage (CurrentStageTracker).
    QPointer<QWidget> focus = QApplication::focusWidget();
    if (focus && !manager->isAncestorOf(focus)) focus.clear();
    if (focus) focus->clearFocus();
    // How the view panels share a change of the window's size, which docking a side panel resets.
    std::vector<std::pair<QPointer<QWidget>, QSizePolicy>> policies;
    for (ads::CDockAreaWidget* area : viewAreas(manager)) {
        policies.emplace_back(area, area->sizePolicy());
        for (QSplitter* splitter : splittersAround(area)) policies.emplace_back(splitter, splitter->sizePolicy());
    }

    const SidePanelsAside sidePanels(window);
    manager->addDockWidget(adsArea(edge), panel);
    sidePanels.putBack();

    const double share = workspace::isViewport(panel) ? kViewportShare : kDefaultShare;
    const auto resize = [panel, manager, edge, share, policies]() {
        for (const auto& [widget, policy] : policies) {
            if (widget) widget->setSizePolicy(policy);
        }
        giveShare(panel->dockAreaWidget(), edge, manager->window()->size(), share);
    };
    // Now, and once the window has laid it out.
    resize();
    QTimer::singleShot(0, panel, [panel, guard = QPointer<ads::CDockManager>(manager), resize]() {
        if (guard && panel->dockContainer() == guard && !panel->isAutoHide()) resize();
    });
    if (focus) focus->setFocus();
    manager->setUpdatesEnabled(updates);
}

void dockInCentre(ViewPanel* panel, ads::CDockManager* manager, bool toFront) {
    ads::CDockAreaWidget* centre = workspace::viewportArea(manager);
    if (!centre) {
        const auto rank = [](const ads::CDockAreaWidget* area) {
            return std::pair(holdsViewport(area), area->width() * area->height());
        };
        const QList<ads::CDockAreaWidget*> areas = viewAreas(manager);
        const auto largest = std::max_element(areas.begin(), areas.end(),
                                              [&rank](const auto* a, const auto* b) { return rank(a) < rank(b); });
        if (largest != areas.end()) centre = *largest;
    }
    if (centre) {
        joinArea(panel, manager, centre, toFront);
    } else {
        manager->addDockWidget(ads::CenterDockWidgetArea, panel);
        panel->setAsCurrentTab();
    }
}

}  // namespace usdcc::ui::dock_edges
