#pragma once

#include "usdcc/core/export.h"

#include <QObject>
#include <QPointer>
#include <QTimer>

#include <functional>

class QWidget;

namespace usdcc::ui {

// A refresh asked for by changes (Stage::changed, a theme change), run once they pause,
// and only while `view` can be seen: one that falls due while it is hidden (a panel
// behind another tab, a closed dialog) waits, and runs as `view` is shown again.
// One debounce for every panel, in place of a QTimer and a hidden check written again in
// each (docs/CODE_ASSESSMENT.md §2.2). ViewPanel::scheduleRefresh() is the usual way in.
//
// `view` may be null: then only the debounce, for a model with no widget of its own.
// Owned by `parent` (usually `view`); it doesn't outlive it.
class USDCC_UI_API DeferredRefresh : public QObject {
public:
    // How long changes have to pause: long enough for a drag's notices to be one
    // refresh, short enough not to be noticed.
    static constexpr int kDelayMs = 100;

    DeferredRefresh(QWidget* view, std::function<void()> refresh, QObject* parent, int delayMs = kDelayMs);

    // (Re)starts the wait: `refresh` runs `delayMs` after the last call, or once `view`
    // is shown if it's hidden then.
    void schedule();
    // Runs `refresh` now if `view` can be seen, else as soon as it's shown.
    void runNowOrWhenShown();
    // Forgets a scheduled run. A refresh that runs some other way (a Refresh action, a new
    // stage) calls it, so the same work isn't done twice.
    void cancel();
    // Scheduled, or waiting for `view` to be shown.
    bool isPending() const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    bool canRun() const;
    void run();

    QPointer<QWidget> m_view;
    bool m_hasView;  // given one: it gone, nothing runs any more
    std::function<void()> m_refresh;
    int m_delayMs;
    QTimer m_timer;
    bool m_waitingForShow = false;
};

}  // namespace usdcc::ui
