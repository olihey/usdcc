#pragma once

#include "usdcc/core/export.h"

#include "usdcc/usd/properties/property_editor.h"

#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/valueTypeName.h>

#include <QDialog>

class QLabel;
class QTableView;

namespace usdcc::usd::properties {

class ArrayModel;
struct CopiedProperty;

// Edits a copy of an array value (docs/done/ATTRIBUTE_EDITOR.md §4): one row per
// element, each edited with that element type's own PropertyEditor; add,
// insert, remove, resize, copy and paste (docs/done/VALUE_CLIPBOARD.md §6).
// The table is virtual (rows are formatted on demand), so arrays with
// millions of elements open instantly. The caller applies array() as one edit
// when exec() returns Accepted.
class USDCC_USD_UI_API ArrayEditorDialog : public QDialog {
    Q_OBJECT

public:
    ArrayEditorDialog(const PXR_NS::VtValue& array, const PXR_NS::SdfValueTypeName& arrayType, EditorHints hints,
                      const QString& title, QWidget* parent = nullptr);

    PXR_NS::VtValue array() const;

    // The selected rows, or all without a selection, onto the clipboard as an array.
    void copy();
    // From the clipboard: a copied array replaces the contents, converted if its element
    // type is another, a copied value is one more element at the end, and text from anywhere
    // replaces the contents with an element a line. Where a conversion gives a choice, a
    // menu asks which.
    void paste();

private:
    void addElement();
    void insertElement();
    void removeElements();
    void resizeElements();
    void pasteCopied(const CopiedProperty& copied);
    void updateCount();

    PXR_NS::SdfValueTypeName m_arrayType;
    EditorHints m_hints;
    ArrayModel* m_model;
    QTableView* m_view;
    QLabel* m_countLabel;
};

}  // namespace usdcc::usd::properties
