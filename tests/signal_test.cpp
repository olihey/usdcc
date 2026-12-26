// usdcc::core::Signal: connecting, disconnecting, and what a callback may do to the signal
// while it fires (docs/in-progress/STABILITY.md §2.2).
#include "test_harness.h"

#include "usdcc/core/signal.h"

#include <memory>
#include <string>
#include <vector>

using usdcc::core::Signal;

namespace {
// What a panel is to a StageManager: it listens while it lives, and its callback uses it.
struct Listener {
    Listener(Signal<int>& signal, std::vector<std::string>& calls, std::string name) : m_calls(calls), m_name(std::move(name)) {
        m_connection = signal.connect([this](int value) { m_calls.push_back(m_name + std::to_string(value)); });
    }
    std::vector<std::string>& m_calls;
    std::string m_name;
    Signal<int>::Connection m_connection;
};
}  // namespace

USDCC_TEST(signal_calls_what_is_connected_in_order) {
    Signal<int> signal;
    std::vector<std::string> calls;
    Listener a(signal, calls, "a");
    Listener b(signal, calls, "b");
    signal(1);
    CHECK(calls == (std::vector<std::string>{"a1", "b1"}), "both, in the order connected");
}

USDCC_TEST(signal_connection_disconnects_when_it_goes) {
    Signal<int> signal;
    std::vector<std::string> calls;
    {
        Listener a(signal, calls, "a");
        signal(1);
    }
    signal(2);
    CHECK(calls == (std::vector<std::string>{"a1"}), "nothing after the listener is gone");

    int count = 0;
    Signal<int>::Connection connection = signal.connect([&count](int) { ++count; });
    Signal<int>::Connection moved = std::move(connection);
    signal(3);
    CHECK(count == 1, "a moved connection is still the one connection");
    moved.disconnect();
    moved.disconnect();
    signal(4);
    CHECK(count == 1, "disconnect() ends it, and twice is harmless");
}

USDCC_TEST(signal_outlived_by_its_connection) {
    Signal<int>::Connection connection;
    {
        Signal<int> signal;
        connection = signal.connect([](int) {});
    }
    connection.disconnect();
    CHECK(true, "disconnecting from a signal that is gone does nothing");
}

// A panel closed by another's reaction to the same change: its callback must not run, as it
// would use the panel.
USDCC_TEST(signal_skips_a_listener_destroyed_while_firing) {
    Signal<int> signal;
    std::vector<std::string> calls;
    std::unique_ptr<Listener> victim;
    Signal<int>::Connection killer = signal.connect([&](int) {
        calls.push_back("killer");
        victim.reset();
    });
    victim = std::make_unique<Listener>(signal, calls, "victim");
    Listener after(signal, calls, "after");

    signal(1);
    CHECK(calls == (std::vector<std::string>{"killer", "after1"}), "the destroyed listener isn't called, the one after it is (%zu calls)",
          calls.size());
    signal(2);
    CHECK(calls.size() == 4 && calls[3] == "after2", "and the next firing is as usual");
}

USDCC_TEST(signal_callback_disconnects_itself) {
    Signal<int> signal;
    int count = 0;
    Signal<int>::Connection once;
    once = signal.connect([&](int) {
        ++count;
        once.disconnect();
    });
    int others = 0;
    Signal<int>::Connection other = signal.connect([&others](int) { ++others; });
    signal(1);
    signal(2);
    CHECK(count == 1, "called once (%d)", count);
    CHECK(others == 2, "the others aren't affected (%d)", others);
}

USDCC_TEST(signal_connected_while_firing_waits_for_the_next) {
    Signal<int> signal;
    int late = 0;
    bool connected = false;
    Signal<int>::Connection added;
    Signal<int>::Connection adder = signal.connect([&](int) {
        if (connected) return;
        connected = true;
        added = signal.connect([&late](int) { ++late; });
    });
    signal(1);
    CHECK(late == 0, "not in the firing that connected it");
    signal(2);
    CHECK(late == 1, "from the next one on (%d)", late);
}

// A stage closed by a reaction to its own change: the rest of the firing still has a list.
USDCC_TEST(signal_destroyed_while_firing) {
    auto signal = std::make_unique<Signal<int>>();
    int after = 0;
    Signal<int>::Connection destroyer = signal->connect([&signal](int) { signal.reset(); });
    Signal<int>::Connection later = signal->connect([&after](int) { ++after; });
    (*signal)(1);
    CHECK(!signal, "it is gone");
    CHECK(after == 1, "and what was still connected was called (%d)", after);
    destroyer.disconnect();
    later.disconnect();
    CHECK(true, "the connections outlive it");
}
