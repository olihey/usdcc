#pragma once

#include "usdcc/core/export.h"

class QApplication;
class QWidget;

namespace usdcc::ui::toolbar {

// One height for every control in a panel toolbar (a #panelToolbar widget, styled by
// theme/app.qss): buttons, dropdowns, text fields and spin boxes, so a row lines up
// whatever each control's style would make of it. In base pixels, scaled with the UI scale.
constexpr int kControlHeight = 24;

// Whether `widget` is such a control: one of those kinds, inside a #panelToolbar, and not
// part of another control (a line edit's clear button) or of a list or a menu in the row;
// or one fit() was given.
USDCC_UI_API bool isToolbarControl(const QWidget* widget);

// Gives `control` the toolbar height: for a row of buttons that isn't a #panelToolbar (the
// Schema Editor's Save, Generate and More).
USDCC_UI_API void fit(QWidget* control);

// Applies the height to each toolbar control as it's first shown, app-wide. theme::apply()
// installs it.
USDCC_UI_API void installHeightRule(QApplication& app);

}  // namespace usdcc::ui::toolbar
