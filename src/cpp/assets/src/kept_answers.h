#pragma once

// Answers of servers a menu reads without waiting (docs/done/ASSET_PATH_ACTIONS.md §7): what the
// user may do, the revisions of a path. One not known yet is asked on another thread, once
// however often it's read, and the answer listener (no_wait.h) told when it comes. A good
// answer, or a server's "not supported", is kept for `keep`; a failure for `retry`, so a
// server that was down is asked again soon.

#include "usdcc/assets/no_wait.h"
#include "usdcc/assets/result.h"

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>

namespace usdcc::assets {

template <typename T>
class KeptAnswers {
public:
    using Answer = Result<T>;
    using Clock = std::chrono::steady_clock;

    KeptAnswers(Clock::duration keep, Clock::duration retry) : m_keep(keep), m_retry(retry) {}

    // The answer for `key` as it is now: nothing while nobody knows, and then `ask` runs on
    // another thread. An answer that's too old is still given while it's asked again.
    std::optional<Answer> known(const std::string& key, std::function<Answer()> ask) {
        std::optional<Answer> before;
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            const auto kept = m_known.find(key);
            if (kept != m_known.end()) {
                if (fresh(kept->second)) return kept->second.answer;
                before = kept->second.answer;
            }
            if (!m_asking.insert(key).second) return before;
        }
        std::thread([this, key, ask = std::move(ask)]() {
            const Answer answer = ask();
            {
                const std::lock_guard<std::mutex> lock(m_mutex);
                if (answer.status != Status::Cancelled) m_known[key] = {answer, Clock::now()};
                m_asking.erase(key);
            }
            tellAnswerListener();
        }).detach();
        return before;
    }

    void keep(const std::string& key, const Answer& answer) {
        if (answer.status == Status::Cancelled) return;
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_known[key] = {answer, Clock::now()};
    }

    // Those whose key starts with `prefix`, or all.
    void forget(const std::string& prefix = {}) {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (prefix.empty()) {
            m_known.clear();
            return;
        }
        for (auto it = m_known.lower_bound(prefix); it != m_known.end() && it->first.compare(0, prefix.size(), prefix) == 0;) {
            it = m_known.erase(it);
        }
    }

private:
    struct Kept {
        Answer answer;
        Clock::time_point when;
    };

    bool fresh(const Kept& kept) const {
        const auto age = Clock::now() - kept.when;
        return kept.answer.ok() || kept.answer.status == Status::NotSupported ? age < m_keep : age < m_retry;
    }

    Clock::duration m_keep, m_retry;
    std::mutex m_mutex;
    std::map<std::string, Kept> m_known;
    std::set<std::string> m_asking;
};

}  // namespace usdcc::assets
