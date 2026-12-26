#pragma once

#include "usdcc/core/export.h"
#include "usdcc/core/signal.h"
#include "usdcc/usd/render/render_pass.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/sdf/path.h>

#include <QWidget>

#include <functional>
#include <vector>

class QButtonGroup;
class QLabel;
class QPushButton;

namespace usdcc::ui {
class CategorySection;
}

namespace usdcc::usd {
class PrimPathList;
class StageManager;
struct StageChanges;
}  // namespace usdcc::usd

namespace usdcc::render {

// The Render Settings panel's Pass tab (docs/in-progress/RENDER_PASSES.md §5.2): which objects a
// RenderPass renders, and what it removes, hides from the camera or holds out. Beside each list,
// what the stage makes of it: lights left out, the camera removed, prims that aren't there.
class USDCC_USD_UI_API RenderPassTab : public QWidget {
    Q_OBJECT

public:
    // Makes one undo step of an edit; it returns whether it changed anything.
    using Edit = std::function<void(const QString& description, const std::function<bool()>& edit)>;

    RenderPassTab(usdcc::usd::StageManager* stageManager, Edit edit, QWidget* parent = nullptr);

    // Shows `pass`, and `camera` as the one it is rendered through (empty: the viewport's).
    void show(const usdcc::usd::StageRefPtr& stage, const PXR_NS::SdfPath& pass, const PXR_NS::SdfPath& camera);
    // Has the next show() count again, when `changes` could have altered a list or its prims.
    void stageChanged(const usdcc::usd::StageChanges& changes);

    // What the buttons do. The paths already in the list stay once.
    void setObjects(PassObjects objects);
    void addPaths(PassList list, const std::vector<PXR_NS::SdfPath>& paths);
    void removePaths(PassList list, const std::vector<PXR_NS::SdfPath>& paths);
    // The lights "Only These" leaves out, unless the pass removes them.
    void addAllLights();
    // False, changing nothing, when `expression` can't be read.
    bool setExpression(PassList list, const std::string& expression);
    void selectMembers(PassList list);

    usdcc::usd::PrimPathList* list(PassList list) const { return row(list).list; }
    // The note beside a list, empty for none.
    QString note(PassList list) const;

private:
    struct ListRow {
        PassList which = PassList::Objects;
        usdcc::usd::PrimPathList* list = nullptr;
        QLabel* note = nullptr;
        QPushButton* add = nullptr;
        QPushButton* expression = nullptr;
        QPushButton* toList = nullptr;  // an expression's members as a list
        usdcc::ui::CategorySection* section = nullptr;  // none for Objects
        QString title;
    };
    const ListRow& row(PassList list) const { return m_rows[static_cast<std::size_t>(list)]; }
    void makeList(PassList which, const QString& title, QWidget* parent);
    void refresh();
    void refreshList(const ListRow& row);
    void refreshShown();
    QString noteFor(PassList list, const PassListState& state) const;
    void editExpression(PassList list);
    PXR_NS::UsdPrim pass() const;
    PassObjects shownObjects() const;

    usdcc::usd::StageManager* m_stageManager;
    Edit m_edit;
    usdcc::usd::StageRefPtr m_stage;
    PXR_NS::SdfPath m_pass;
    PXR_NS::SdfPath m_camera;
    bool m_stale = true;
    // Everything Except was chosen and nothing is listed yet: on the prim that is Everything.
    bool m_exceptNothing = false;
    std::vector<ListRow> m_rows;  // by PassList
    QButtonGroup* m_objects = nullptr;
    QPushButton* m_addLights = nullptr;
    QPushButton* m_showInViewport = nullptr;  // down while the viewport shows this pass
    usdcc::core::Signal<>::Connection m_viewportsConnection;
};

}  // namespace usdcc::render
