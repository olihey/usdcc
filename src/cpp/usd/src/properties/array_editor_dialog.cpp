#include "usdcc/usd/properties/array_editor_dialog.h"

#include "usdcc/ui/scaled_metrics.h"
#include "usdcc/usd/properties/value_clipboard.h"
#include "usdcc/usd/properties/value_menu.h"
#include "usdcc/usd/value_convert.h"

#include <QAbstractTableModel>
#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QVBoxLayout>

#include <algorithm>
#include <optional>
#include <set>

namespace usdcc::usd::properties {

using namespace PXR_NS;

// Rows are array elements; the only column is the element's value. Element
// text is produced on demand, so huge arrays cost nothing until scrolled to.
class ArrayModel : public QAbstractTableModel {
public:
    ArrayModel(VtValue array, SdfValueTypeName elementType, QObject* parent)
        : QAbstractTableModel(parent), m_array(std::move(array)), m_elementType(std::move(elementType)) {}

    const VtValue& array() const { return m_array; }
    const SdfValueTypeName& elementType() const { return m_elementType; }

    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : static_cast<int>(arraySize(m_array));
    }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : 1; }

    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid() || (role != Qt::DisplayRole && role != Qt::ToolTipRole)) return {};
        return QString::fromStdString(formatValue(element(index.row()), 4));
    }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (role != Qt::DisplayRole) return {};
        return orientation == Qt::Horizontal ? QVariant(tr("Value")) : QVariant(section);
    }
    Qt::ItemFlags flags(const QModelIndex& index) const override {
        return QAbstractTableModel::flags(index) | Qt::ItemIsEditable;
    }

    VtValue element(int row) const { return arrayElement(m_array, static_cast<size_t>(row)); }
    void setElement(int row, const VtValue& value) {
        if (setArrayElement(m_array, static_cast<size_t>(row), value)) {
            Q_EMIT dataChanged(index(row, 0), index(row, 0));
        }
    }
    void insertAt(int row, const VtValue& value) {
        beginInsertRows({}, row, row);
        insertArrayElement(m_array, static_cast<size_t>(row), value);
        endInsertRows();
    }
    void removeAt(int row) {
        beginRemoveRows({}, row, row);
        removeArrayElement(m_array, static_cast<size_t>(row));
        endRemoveRows();
    }
    void reset(VtValue array) {
        beginResetModel();
        m_array = std::move(array);
        endResetModel();
    }
    void resizeTo(size_t size) {
        VtValue copy = m_array;
        resizeArray(copy, size);
        reset(std::move(copy));
    }

private:
    VtValue m_array;
    SdfValueTypeName m_elementType;
};

namespace {

// Edits one element with the element type's own PropertyEditor.
class ElementDelegate : public QStyledItemDelegate {
public:
    ElementDelegate(EditorHints hints, QObject* parent) : QStyledItemDelegate(parent), m_hints(std::move(hints)) {}

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const override {
        const auto* model = static_cast<const ArrayModel*>(index.model());
        PropertyEditor* editor = createPropertyEditor(model->elementType(), m_hints, parent);
        editor->setAutoFillBackground(true);
        // Commit as soon as an edit gesture ends, not only when the cell loses focus.
        connect(editor, &PropertyEditor::editFinished, this,
                [this, editor]() { const_cast<ElementDelegate*>(this)->commitData(editor); });
        return editor;
    }
    void setEditorData(QWidget* editor, const QModelIndex& index) const override {
        static_cast<PropertyEditor*>(editor)->setValue(static_cast<const ArrayModel*>(index.model())->element(index.row()));
    }
    void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override {
        static_cast<ArrayModel*>(model)->setElement(index.row(), static_cast<PropertyEditor*>(editor)->value());
    }
    void updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option, const QModelIndex&) const override {
        editor->setGeometry(option.rect.adjusted(2, 1, -2, -1));
    }

private:
    EditorHints m_hints;
};

}  // namespace

ArrayEditorDialog::ArrayEditorDialog(const VtValue& array, const SdfValueTypeName& arrayType, EditorHints hints,
                                     const QString& title, QWidget* parent)
    : QDialog(parent), m_arrayType(arrayType), m_hints(hints) {
    setWindowTitle(tr("Edit %1").arg(title));
    resize(520, 480);

    m_model = new ArrayModel(array.IsEmpty() ? emptyArray(arrayType) : array, arrayType.GetScalarType(), this);
    m_view = new QTableView(this);
    m_view->setModel(m_model);
    m_view->setItemDelegate(new ElementDelegate(std::move(hints), m_view));
    m_view->horizontalHeader()->setStretchLastSection(true);
    usdcc::ui::UiScaleController::instance().bind(m_view->verticalHeader(), "rowHeight", [this]() {
        m_view->verticalHeader()->setDefaultSectionSize(usdcc::ui::scaled::pixels(24));
    });
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                            QAbstractItemView::SelectedClicked);

    auto* add = new QPushButton(tr("Add"), this);
    auto* insert = new QPushButton(tr("Insert"), this);
    auto* remove = new QPushButton(tr("Remove"), this);
    auto* resizeButton = new QPushButton(tr("Resize\xE2\x80\xA6"), this);
    auto* copyButton = new QPushButton(tr("Copy"), this);
    copyButton->setObjectName(QStringLiteral("copyButton"));
    copyButton->setToolTip(tr("Copy the selected elements, or all of them without a selection"));
    auto* pasteButton = new QPushButton(tr("Paste"), this);
    pasteButton->setObjectName(QStringLiteral("pasteButton"));
    pasteButton->setToolTip(tr(
        "A copied array replaces the elements, a copied value is added as one more,\n"
        "and text replaces them with one element per line"));
    m_countLabel = new QLabel(this);

    auto* tools = new QHBoxLayout;
    tools->addWidget(add);
    tools->addWidget(insert);
    tools->addWidget(remove);
    tools->addWidget(resizeButton);
    tools->addWidget(copyButton);
    tools->addWidget(pasteButton);
    tools->addStretch(1);
    tools->addWidget(m_countLabel);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(tools);
    layout->addWidget(m_view, 1);
    layout->addWidget(buttons);

    connect(add, &QPushButton::clicked, this, &ArrayEditorDialog::addElement);
    connect(insert, &QPushButton::clicked, this, &ArrayEditorDialog::insertElement);
    connect(remove, &QPushButton::clicked, this, &ArrayEditorDialog::removeElements);
    connect(resizeButton, &QPushButton::clicked, this, &ArrayEditorDialog::resizeElements);
    connect(copyButton, &QPushButton::clicked, this, &ArrayEditorDialog::copy);
    connect(pasteButton, &QPushButton::clicked, this, &ArrayEditorDialog::paste);
    updateCount();
}

VtValue ArrayEditorDialog::array() const { return m_model->array(); }

void ArrayEditorDialog::updateCount() { m_countLabel->setText(tr("%n element(s)", nullptr, m_model->rowCount())); }

void ArrayEditorDialog::addElement() {
    const int rows = m_model->rowCount();
    // A copy of the last element is usually a better start than zero.
    VtValue element = rows > 0 ? m_model->element(rows - 1) : VtValue();
    if (element.IsEmpty()) {
        VtValue one = emptyArray(m_arrayType);
        resizeArray(one, 1);
        element = arrayElement(one, 0);
    }
    m_model->insertAt(rows, element);
    m_view->selectRow(rows);
    m_view->scrollToBottom();
    updateCount();
}

void ArrayEditorDialog::insertElement() {
    const QModelIndex current = m_view->currentIndex();
    const int row = current.isValid() ? current.row() : 0;
    VtValue one = emptyArray(m_arrayType);
    resizeArray(one, 1);
    m_model->insertAt(row, arrayElement(one, 0));
    m_view->selectRow(row);
    updateCount();
}

void ArrayEditorDialog::removeElements() {
    std::set<int> rows;
    for (const QModelIndex& index : m_view->selectionModel()->selectedRows()) rows.insert(index.row());
    for (auto it = rows.rbegin(); it != rows.rend(); ++it) m_model->removeAt(*it);
    updateCount();
}

void ArrayEditorDialog::resizeElements() {
    bool ok = false;
    const int size = QInputDialog::getInt(this, tr("Resize Array"), tr("Number of elements:"), m_model->rowCount(), 0,
                                          100000000, 1, &ok);
    if (ok) {
        m_model->resizeTo(static_cast<size_t>(size));
        updateCount();
    }
}

void ArrayEditorDialog::copy() {
    std::vector<std::size_t> rows;
    for (const QModelIndex& index : m_view->selectionModel()->selectedRows()) rows.push_back(static_cast<std::size_t>(index.row()));
    std::sort(rows.begin(), rows.end());
    CopiedProperty copied;
    copied.type = m_arrayType;
    // All of them share the array's data: nothing is copied until it is pasted somewhere else.
    copied.value = rows.empty() ? m_model->array() : arrayElements(m_model->array(), rows);
    copied.colorSpace = m_hints.colorSpace;
    copied.anchor = layerFolder(m_hints.anchorLayer).toStdString();
    copyProperty(copied);
    m_countLabel->setText(tr("%n element(s) copied", nullptr, static_cast<int>(arraySize(copied.value))));
}

void ArrayEditorDialog::pasteCopied(const CopiedProperty& copied) {
    const bool whole = copied.hasValue() ? copied.type.IsArray() : copied.targets.size() > 1;
    const PasteOffer offer = pasteOffer(copied, whole ? m_arrayType : m_arrayType.GetScalarType(), m_hints);
    if (offer.choices.empty()) {
        m_countLabel->setText(offer.reason);
        return;
    }
    const PasteChoice* choice = &offer.choices.front();
    if (!offer.direct()) {
        // Something is lost, or there is a choice: each way shows the value it gives.
        QMenu menu(this);
        for (std::size_t i = 0; i < offer.choices.size(); ++i) {
            const PasteChoice& way = offer.choices[i];
            menu.addAction(swatchIcon(way.value, m_arrayType, m_hints.colorSpace), pasteChoiceText(way))->setData(static_cast<int>(i));
        }
        const QAction* picked = menu.exec(QCursor::pos());
        if (!picked) return;
        choice = &offer.choices[static_cast<std::size_t>(picked->data().toInt())];
    }
    if (whole) {
        m_model->reset(choice->value);
    } else {
        const int rows = m_model->rowCount();
        m_model->insertAt(rows, choice->value);
        m_view->selectRow(rows);
        m_view->scrollToBottom();
    }
    updateCount();
}

void ArrayEditorDialog::paste() {
    // A value copied in usdcc, here or in another window. Text from anywhere else is lines.
    const QMimeData* mime = QApplication::clipboard()->mimeData();
    if (mime && mime->hasFormat(QLatin1String(kValueMimeType))) {
        const std::optional<CopiedProperty> copied = propertyFromMimeData(mime);
        if (copied && (copied->hasValue() || !copied->targets.empty())) return pasteCopied(*copied);
    }
    const QStringList lines = QApplication::clipboard()->text().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    VtValue result = emptyArray(m_arrayType);
    for (const QString& line : lines) {
        const VtValue element = valueFromText(line.trimmed().toStdString(), m_arrayType.GetScalarType());
        if (element.IsEmpty() || !insertArrayElement(result, arraySize(result), element)) {
            m_countLabel->setText(tr("Could not parse \"%1\"").arg(line.left(40)));
            return;
        }
    }
    m_model->reset(result);
    updateCount();
}

}  // namespace usdcc::usd::properties
