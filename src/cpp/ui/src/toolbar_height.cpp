#include "usdcc/ui/toolbar_height.h"

#include "usdcc/ui/scaled_metrics.h"

#include <QAbstractScrollArea>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QToolButton>

namespace usdcc::ui::toolbar {

namespace {
// The app's UI scale controller, if there is one; never made here: UiScaleController::instance()
// would make one that outlives a test's own.
UiScaleController* scaleController() {
    return qApp ? qApp->findChild<UiScaleController*>(QString(), Qt::FindDirectChildrenOnly) : nullptr;
}

int controlHeight() {
    const UiScaleController* scale = scaleController();
    return scale ? scale->pixels(kControlHeight) : kControlHeight;
}

bool isControlKind(const QWidget* widget) {
    return qobject_cast<const QComboBox*>(widget) || qobject_cast<const QLineEdit*>(widget) ||
           qobject_cast<const QAbstractSpinBox*>(widget) || qobject_cast<const QToolButton*>(widget) ||
           qobject_cast<const QPushButton*>(widget);
}

// Sizes toolbar controls when they're polished, restyled or shown: a panel may polish a control
// in its constructor, before it's in its toolbar, and the stylesheet sets a minimum height of
// its own whenever it polishes.
class HeightRule final : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        const QEvent::Type type = event->type();
        if ((type == QEvent::Polish || type == QEvent::Show || type == QEvent::StyleChange) && watched->isWidgetType()) {
            auto* widget = static_cast<QWidget*>(watched);
            // Again each time: the stylesheet sets its own minimum height when it polishes.
            const int height = controlHeight();
            if ((widget->minimumHeight() != height || widget->maximumHeight() != height) && isToolbarControl(widget)) fit(widget);
        }
        return QObject::eventFilter(watched, event);
    }
};
}  // namespace

bool isToolbarControl(const QWidget* widget) {
    if (!widget || !isControlKind(widget) || widget->isWindow()) return false;
    if (widget->property("usdccToolbarFitted").toBool()) return true;  // fit() said so
    for (const QWidget* parent = widget->parentWidget(); parent; parent = parent->parentWidget()) {
        if (parent->objectName() == QLatin1String("panelToolbar")) return true;
        // Part of another control, or of a list, a view or a menu in the row: theirs.
        if (isControlKind(parent) || qobject_cast<const QAbstractScrollArea*>(parent) || qobject_cast<const QMenu*>(parent) ||
            parent->isWindow()) {
            return false;
        }
    }
    return false;
}

void fit(QWidget* control) {
    if (!control) return;
    control->setProperty("usdccToolbarFitted", true);
    if (scaleController()) {
        scaled::fixedHeight(control, kControlHeight);  // and again at each UI scale
    } else {
        control->setFixedHeight(kControlHeight);
    }
}

void installHeightRule(QApplication& app) {
    // Once: theme::apply() can run again (tests do).
    if (app.property("usdccToolbarHeightRule").toBool()) return;
    app.setProperty("usdccToolbarHeightRule", true);
    app.installEventFilter(new HeightRule(&app));
}

}  // namespace usdcc::ui::toolbar
