#pragma once

#include "usdcc/core/export.h"

#include <pxr/usd/sdf/path.h>

#include <QIcon>
#include <QString>
#include <QWidget>

#include <vector>

class QLabel;
class QPushButton;
class QTreeWidget;

namespace usdcc::ui {
class FlowLayout;
}

namespace usdcc::usd {

// A list of prims that belongs to something, a render pass's collection say
// (docs/in-progress/RENDER_PASSES.md §5.2): a row for each path, prims dropped from the Outliner
// added, and the selected rows removed with Delete or the button. It only asks: whoever owns it
// edits the stage and sets the rows again.
class USDCC_USD_UI_API PrimPathList : public QWidget {
    Q_OBJECT

public:
    struct Row {
        PXR_NS::SdfPath path;
        QIcon icon;
        QString detail;   // beside it: "148 prims"
        QString problem;  // why it isn't as it seems, in the theme's warning color; empty: nothing
    };

    explicit PrimPathList(QWidget* parent = nullptr);

    // Rows with the same paths as before keep the selection.
    void setRows(const std::vector<Row>& rows);
    std::vector<PXR_NS::SdfPath> paths() const;
    std::vector<PXR_NS::SdfPath> selectedPaths() const;

    // Shows `text` in place of the rows, for what isn't a list (an expression), and takes no
    // prims meanwhile. Empty: the rows again.
    void setDescription(const QString& text);
    bool isList() const { return m_list; }

    // A button of the owner's in the row below, before Remove.
    void addButton(QPushButton* button);

    QTreeWidget* tree() const { return m_tree; }

Q_SIGNALS:
    // Dropped here: those not in the list yet, without the pseudo-root.
    void addRequested(const std::vector<PXR_NS::SdfPath>& paths);
    void removeRequested(const std::vector<PXR_NS::SdfPath>& paths);

private:
    void updateButtons();
    void removeSelected();

    QTreeWidget* m_tree = nullptr;
    QLabel* m_description = nullptr;
    usdcc::ui::FlowLayout* m_buttons = nullptr;
    QPushButton* m_remove = nullptr;
    bool m_list = true;
};

}  // namespace usdcc::usd
