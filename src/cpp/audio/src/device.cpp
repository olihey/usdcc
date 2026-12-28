#include "usdcc/audio/device.h"

#include "renderer.h"

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace usdcc::audio {
namespace {

// Asked for: 10 ms at a time. The system may take another number.
constexpr ma_uint32 kPeriodMilliseconds = 10;

// All that reach an output. miniaudio's own list ends with one that is none, which would
// play to nobody on a computer without sound.
constexpr std::array kSystemBackends = {ma_backend_wasapi, ma_backend_dsound, ma_backend_winmm, ma_backend_coreaudio,
                                        ma_backend_pulseaudio, ma_backend_alsa, ma_backend_jack, ma_backend_sndio,
                                        ma_backend_audio4, ma_backend_oss};
constexpr std::array kNoBackends = {ma_backend_null};

ma_result openContext(Output output, ma_context& context) {
    ma_context_config config = ma_context_config_init();
    config.pulse.pApplicationName = "usdcc";
    config.jack.pClientName = "usdcc";
    const ma_backend* backends = output == Output::System ? kSystemBackends.data() : kNoBackends.data();
    const std::size_t count = output == Output::System ? kSystemBackends.size() : kNoBackends.size();
    return ma_context_init(backends, static_cast<ma_uint32>(count), &config, &context);
}

// The outputs of `context`, which keeps them.
std::span<const ma_device_info> outputsOf(ma_context& context) {
    ma_device_info* outputs = nullptr;
    ma_uint32 count = 0;
    if (ma_context_get_devices(&context, &outputs, &count, nullptr, nullptr) != MA_SUCCESS) return {};
    return {outputs, count};
}

// miniaudio blocks in opening, starting, stopping and closing, for 100 ms or more: they are done on
// a thread of the device's own, which goes to whatever was last asked for.
class MiniaudioDevice final : public Device {
public:
    explicit MiniaudioDevice(Output output) : m_output(output) {}
    MiniaudioDevice(const MiniaudioDevice&) = delete;
    MiniaudioDevice& operator=(const MiniaudioDevice&) = delete;

    ~MiniaudioDevice() override {
        if (!m_thread.joinable()) return;
        {
            const std::lock_guard lock(m_mutex);
            m_wantsOpen = false;
            m_quits = true;
        }
        m_asked.notify_one();
        m_thread.join();
    }

    void setOutput(const std::string& name) override {
        {
            const std::lock_guard lock(m_mutex);
            if (name == m_name) return;
            m_name = name;
            if (!m_wantsOpen) return;
            m_state = State::Opening;
            m_problem.clear();
            // The thread may be opening the one before.
            m_changed = true;
        }
        m_asked.notify_one();
    }

    void open() override {
        {
            const std::lock_guard lock(m_mutex);
            if (m_wantsOpen && stateNow() != State::Failed) return;
            m_wantsOpen = true;
            m_state = State::Opening;
            m_problem.clear();
        }
        if (!m_thread.joinable()) m_thread = std::thread([this] { run(); });
        m_asked.notify_one();
    }

    void close() override {
        {
            const std::lock_guard lock(m_mutex);
            m_wantsOpen = false;
            m_state = State::Closed;
        }
        m_asked.notify_one();
    }

    State state() const override {
        const std::lock_guard lock(m_mutex);
        return stateNow();
    }

    std::string problem() const override {
        const std::lock_guard lock(m_mutex);
        return m_state == State::Open && m_stopped ? "The audio output stopped." : m_problem;
    }

    void play(std::unique_ptr<const Playing> playing) override { m_renderer.play(std::move(playing)); }
    std::optional<Position> position() const override { return m_renderer.position(); }

private:
    // With `m_mutex` held.
    State stateNow() const { return m_state == State::Open && m_stopped ? State::Failed : m_state; }

    // The thread: opens and closes as asked, and waits in between.
    void run() {
        bool isOpen = false;
        std::unique_lock lock(m_mutex);
        for (;;) {
            // Opening while it is open: it stopped by itself, and is asked for again, or another
            // output is.
            m_asked.wait(lock, [&] { return m_quits || m_state == State::Opening || (isOpen && !m_wantsOpen); });
            if (isOpen) {
                lock.unlock();
                stop();
                lock.lock();
                isOpen = false;
                // Another output goes on with it: the one before may have taken what was meant for
                // this one.
                if (!m_wantsOpen) m_renderer.clear();
                continue;
            }
            if (m_quits) return;
            m_stopped = false;
            m_changed = false;
            const std::string name = m_name;
            lock.unlock();
            std::string problem = start(name);
            lock.lock();
            isOpen = problem.empty();
            if (m_changed) continue;                  // to another output
            if (m_state != State::Opening) continue;  // closed again meanwhile
            m_state = isOpen ? State::Open : State::Failed;
            m_problem = std::move(problem);
        }
    }

    // Opens the output of that name, or the system's, and starts it. Gives what went wrong.
    std::string start(const std::string& name) {
        ma_result result = openContext(m_output, m_context);
        if (result != MA_SUCCESS) return failed("There is no audio output", result);

        ma_device_config config = ma_device_config_init(ma_device_type_playback);
        config.playback.format = ma_format_f32;
        config.playback.channels = 2;
        config.sampleRate = kSampleRate;
        config.periodSizeInMilliseconds = kPeriodMilliseconds;
        // As many samples as the hardware asks for, when it asks: cut into equal blocks,
        // several would come at once, and the time of each would say nothing.
        config.noFixedSizedCallback = MA_TRUE;
        config.dataCallback = &MiniaudioDevice::onData;
        config.notificationCallback = &MiniaudioDevice::onNotification;
        config.pUserData = this;
        if (!name.empty()) {
            for (const ma_device_info& output : outputsOf(m_context)) {
                if (name != output.name) continue;
                config.playback.pDeviceID = &output.id;
                break;
            }
        }
        result = ma_device_init(&m_context, &config, &m_device);
        if (result != MA_SUCCESS) {
            ma_context_uninit(&m_context);
            return failed("The audio output can't be opened", result);
        }
        const double rate = std::max<ma_uint32>(1, m_device.playback.internalSampleRate);
        m_delay = m_device.playback.internalPeriodSizeInFrames * static_cast<double>(m_device.playback.internalPeriods) / rate;
        m_closing = false;
        result = ma_device_start(&m_device);
        if (result != MA_SUCCESS) {
            stop();
            return failed("The audio output can't be started", result);
        }
        return {};
    }

    void stop() {
        m_closing = true;
        ma_device_uninit(&m_device);
        ma_context_uninit(&m_context);
    }

    static std::string failed(const char* what, ma_result result) {
        return std::string(what) + ": " + ma_result_description(result) + ".";
    }

    static void onData(ma_device* device, void* output, const void* /*input*/, ma_uint32 frames) {
        auto& self = *static_cast<MiniaudioDevice*>(device->pUserData);
        self.m_renderer.render({static_cast<float*>(output), std::size_t{frames} * 2}, std::chrono::steady_clock::now(), self.m_delay);
    }

    // On any thread, and while a call of ours waits: it only leaves a note.
    static void onNotification(const ma_device_notification* notification) {
        auto& self = *static_cast<MiniaudioDevice*>(notification->pDevice->pUserData);
        if (notification->type == ma_device_notification_type_stopped && !self.m_closing) self.m_stopped = true;
    }

    const Output m_output;
    Renderer m_renderer;

    mutable std::mutex m_mutex;
    std::condition_variable m_asked;
    bool m_wantsOpen = false;
    bool m_quits = false;
    bool m_changed = false;  // m_name, since the thread last read it
    std::string m_name;      // the output asked for
    State m_state = State::Closed;
    std::string m_problem;

    // The thread's own, and the callback's while the device runs.
    ma_context m_context{};
    ma_device m_device{};
    double m_delay = 0.0;
    std::atomic<bool> m_closing{false};
    std::atomic<bool> m_stopped{false};

    std::thread m_thread;
};

}  // namespace

std::unique_ptr<Device> makeDevice(Output output) { return std::make_unique<MiniaudioDevice>(output); }

std::vector<std::string> outputNames(Output output) {
    ma_context context{};
    if (openContext(output, context) != MA_SUCCESS) return {};
    std::vector<std::string> names;
    for (const ma_device_info& found : outputsOf(context)) {
        const std::string name = found.name;
        if (!name.empty() && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    }
    ma_context_uninit(&context);
    return names;
}

}  // namespace usdcc::audio
