// usdcc::ui::DeferredRefresh, behind ViewPanel::scheduleRefresh(): a refresh once changes
// pause, and none while the view is hidden, until it's shown (docs/CODE_ASSESSMENT.md §2.2).
#include "test_harness.h"

#include "usdcc/ui/deferred_refresh.h"

#include <QTest>
#include <QWidget>

using usdcc::ui::DeferredRefresh;

USDCC_TEST(deferred_refresh_debounces) {
    QWidget view;
    view.show();
    int runs = 0;
    // Far longer than the changes are apart, so that a busy machine doesn't make a pause of one.
    DeferredRefresh refresh(&view, [&] { ++runs; }, nullptr, 500);
    for (int i = 0; i < 5; ++i) {
        refresh.schedule();
        QTest::qWait(10);
    }
    CHECK(runs == 0 && refresh.isPending(), "not while the changes keep coming");
    CHECK(QTest::qWaitFor([&] { return runs > 0; }, 5000), "once they pause");
    CHECK(runs == 1 && !refresh.isPending(), "one refresh for all of them");

    refresh.schedule();
    refresh.cancel();
    QTest::qWait(600);
    CHECK(runs == 1, "a cancelled one doesn't run");

    refresh.runNowOrWhenShown();
    CHECK(runs == 2, "shown: now");
}

USDCC_TEST(deferred_refresh_waits_while_hidden) {
    QWidget window;
    auto* view = new QWidget(&window);
    window.show();
    int runs = 0;
    DeferredRefresh refresh(view, [&] { ++runs; }, view, 20);

    window.hide();
    refresh.schedule();
    QTest::qWait(100);
    CHECK(runs == 0 && refresh.isPending(), "hidden (its window, here): it waits");
    refresh.runNowOrWhenShown();
    CHECK(runs == 0, "and so does one asked for now");

    window.show();
    CHECK(runs == 1, "shown again: one refresh, as it shows");
    QTest::qWait(50);
    CHECK(runs == 1 && !refresh.isPending(), "only one");

    window.hide();
    window.show();
    QTest::qWait(50);
    CHECK(runs == 1, "shown with nothing waiting: nothing");
}

USDCC_TEST(deferred_refresh_without_a_view) {
    int runs = 0;
    DeferredRefresh refresh(nullptr, [&] { ++runs; }, nullptr, 0);
    refresh.schedule();
    refresh.schedule();
    CHECK(runs == 0, "not inside the change");
    CHECK(QTest::qWaitFor([&] { return runs == 1; }, 1000), "the next pass of the event loop, once");
}
