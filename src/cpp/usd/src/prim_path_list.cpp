#include "usdcc/usd/prim_path_list.h"

#include "usdcc/ui/flow_layout.h"
#include "usdcc/ui/theme.h"
#include "usdcc/usd/usd_prim_tree_model.h"

#include <QAction>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QHeaderView>
#include <QLabel>
#include <QMimeData>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <utility>

namespace usdcc::usd {

namespace {

// Takes prims dragged from the Outliner; the rows themselves aren't dragged.
class DropTree : public QTreeWidget {
public:
    DropTree(QWidget* parent, std::function<void(std::vector<PXR_NS::SdfPath>)> dropped)
        : QTreeWidget(parent), m_dropped(std::move(dropped)) {
        setAcceptDrops(true);
    }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override { take(event); }
    void dragMoveEvent(QDragMoveEvent* event) override { take(event); }
    void dropEvent(QDropEvent* event) override {
        if (take(event)) m_dropped(draggedPrimPaths(event->mimeData()));
    }

private:
    static bool take(QDropEvent* event) {
        const bool prims = event->mimeData()->hasFormat(QString::fromLatin1(kPrimPathsMimeType));
        event->setAccepted(prims);
        if (prims) event->acceptProposedAction();
        return prims;
    }

    std::function<void(std::vector<PXR_NS::SdfPath>)> m_dropped;
};

constexpr int kPathRole = Qt::UserRole;
constexpr int kProblemRole = Qt::UserRole + 1;

PXR_NS::SdfPath pathOf(const QTreeWidgetItem* item) { return PXR_NS::SdfPath(item->data(0, kPathRole).toString().toStdString()); }

}  // namespace

PrimPathList::PrimPathList(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_tree = new DropTree(this, [this](std::vector<PXR_NS::SdfPath> dropped) {
        const std::vector<PXR_NS::SdfPath> have = paths();
        std::erase_if(dropped, [&have](const PXR_NS::SdfPath& path) {
            return !path.IsPrimPath() || std::find(have.begin(), have.end(), path) != have.end();
        });
        if (!dropped.empty()) Q_EMIT addRequested(dropped);
    });
    m_tree->setColumnCount(2);
    m_tree->setHeaderHidden(true);
    m_tree->setRootIsDecorated(false);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setTextElideMode(Qt::ElideMiddle);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->setToolTip(tr("Drag prims here from the Outliner. A prim stands for everything under it."));
    layout->addWidget(m_tree, 1);
    m_description = new QLabel(this);
    m_description->setObjectName(QStringLiteral("primPathListDescription"));
    m_description->setWordWrap(true);
    m_description->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_description->hide();
    layout->addWidget(m_description);
    m_buttons = new usdcc::ui::FlowLayout();
    m_remove = new QPushButton(tr("Remove"), this);
    m_remove->setObjectName(QStringLiteral("primPathListRemove"));
    m_remove->setToolTip(tr("Take the selected rows off the list (Delete)"));
    m_buttons->addWidget(m_remove);
    layout->addLayout(m_buttons);

    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &PrimPathList::updateButtons);
    connect(m_remove, &QPushButton::clicked, this, &PrimPathList::removeSelected);
    // Delete, while the list has the focus.
    auto* del = new QAction(tr("Remove"), m_tree);
    del->setShortcut(QKeySequence::Delete);
    del->setShortcutContext(Qt::WidgetShortcut);
    connect(del, &QAction::triggered, this, &PrimPathList::removeSelected);
    m_tree->addAction(del);
    usdcc::ui::theme::onChanged(m_tree, [this]() {
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            QTreeWidgetItem* item = m_tree->topLevelItem(i);
            if (!item->data(0, kProblemRole).toBool()) continue;
            for (const int column : {0, 1}) item->setForeground(column, usdcc::ui::theme::color(usdcc::ui::theme::Token::Warning));
        }
    });
    updateButtons();
}

void PrimPathList::setRows(const std::vector<Row>& rows) {
    std::vector<PXR_NS::SdfPath> now;
    for (const Row& row : rows) now.push_back(row.path);
    const std::vector<PXR_NS::SdfPath> selected = now == paths() ? selectedPaths() : std::vector<PXR_NS::SdfPath>();
    m_tree->clear();
    for (const Row& row : rows) {
        const QString path = QString::fromStdString(row.path.GetString());
        auto* item = new QTreeWidgetItem(m_tree, {path, row.problem.isEmpty() ? row.detail : row.problem});
        item->setIcon(0, row.icon);
        item->setData(0, kPathRole, path);
        item->setData(0, kProblemRole, !row.problem.isEmpty());
        item->setToolTip(0, path);
        if (!row.problem.isEmpty()) {
            for (const int column : {0, 1}) item->setForeground(column, usdcc::ui::theme::color(usdcc::ui::theme::Token::Warning));
        }
        item->setSelected(std::find(selected.begin(), selected.end(), row.path) != selected.end());
    }
    updateButtons();
}

std::vector<PXR_NS::SdfPath> PrimPathList::paths() const {
    std::vector<PXR_NS::SdfPath> result;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) result.push_back(pathOf(m_tree->topLevelItem(i)));
    return result;
}

std::vector<PXR_NS::SdfPath> PrimPathList::selectedPaths() const {
    std::vector<PXR_NS::SdfPath> result;
    for (const QTreeWidgetItem* item : m_tree->selectedItems()) result.push_back(pathOf(item));
    return result;
}

void PrimPathList::setDescription(const QString& text) {
    m_list = text.isEmpty();
    m_description->setText(text);
    m_description->setVisible(!m_list);
    m_tree->setVisible(m_list);
    m_remove->setVisible(m_list);
}

void PrimPathList::addButton(QPushButton* button) {
    m_buttons->removeWidget(m_remove);
    m_buttons->addWidget(button);
    m_buttons->addWidget(m_remove);
}

void PrimPathList::updateButtons() { m_remove->setEnabled(!m_tree->selectedItems().isEmpty()); }

void PrimPathList::removeSelected() {
    const std::vector<PXR_NS::SdfPath> selected = selectedPaths();
    if (!selected.empty()) Q_EMIT removeRequested(selected);
}

}  // namespace usdcc::usd
