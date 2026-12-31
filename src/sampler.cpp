#include "sampler.h"

#include <algorithm>
#include <cmath>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace mtn {

void Sampler::start(const std::string& id, int hz, Histogram seed, double prefill) {
    stop();
    {
        std::lock_guard<std::mutex> g(lock_);
        const uint64_t v = state_.version + 1;
        state_ = State{};
        state_.version = v;
        state_.hist = std::move(seed);
    }
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    thread_ = std::thread([=] { run(id, hz, prefill); });
}

void Sampler::stop() {
    if (thread_.joinable()) {
        SetEvent(stop_);
        thread_.join();
    }
    if (stop_) CloseHandle(stop_);
    stop_ = nullptr;
}

void Sampler::setPaused(bool p) {
    std::lock_guard<std::mutex> g(lock_);
    paused_ = p;
    ++state_.version;
}

Histogram Sampler::take() {
    std::lock_guard<std::mutex> g(lock_);
    Histogram old = state_.hist;
    state_.hist.clear();
    ++state_.version;
    return old;
}

void Sampler::restore(Histogram h) {
    std::lock_guard<std::mutex> g(lock_);
    state_.hist = std::move(h);
    ++state_.version;
}

Histogram Sampler::copy() {
    std::lock_guard<std::mutex> g(lock_);
    return state_.hist;
}

bool Sampler::update(State& s) {
    std::lock_guard<std::mutex> g(lock_);
    if (s.version == state_.version) return false;
    s = state_;
    return true;
}

void Sampler::setHealth(Health h) {
    std::lock_guard<std::mutex> g(lock_);
    if (state_.health == h) return;
    state_.health = h;
    if (h != Health::Ok) {
        state_.hasNow = false;
        state_.rate = 0;
    }
    ++state_.version;
}

void Sampler::run(std::string id, int hz, double prefill) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);  // short, regular work
    // Ordinary timers tick every 15.6 ms; this kind goes down to about 0.5 ms.
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);

    while (WaitForSingleObject(stop_, 0) == WAIT_TIMEOUT) {
        OpenResult source = openSensor(id);
        {
            std::lock_guard<std::mutex> g(lock_);
            if (!source.info.id.empty()) state_.info = source.info;
            if (source.reader && state_.hist.empty()) state_.hist = Histogram(kindInfo(source.info.kind).fine);
            ++state_.version;
        }
        if (!source.reader) {
            setHealth(source.health);
            if (WaitForSingleObject(stop_, 2000) != WAIT_TIMEOUT) break;
            continue;  // the driver may have been installed meanwhile
        }
        if (prefill > 0) {
            Histogram h(kindInfo(source.info.kind).fine);
            if (prefillSimulated(*source.reader, h, prefill)) restore(std::move(h));
            prefill = 0;
        }

        const KindInfo& kind = kindInfo(source.info.kind);
        const double period = 1.0 / std::min(double(std::max(1, hz)), source.info.maxHz);
        const double longestGap = std::max(0.25, period * 3);
        double next = nowSeconds(), last = next, lastGood = next, rateStart = next;
        unsigned rateCount = 0;
        bool stopping = false;
        for (;;) {
            next += period;
            double t = nowSeconds();
            if (next < t - 10 * period) next = t;  // fell behind (sleep, heavy load): do not rush to catch up
            LARGE_INTEGER due;
            due.QuadPart = -LONGLONG(std::max(0.0, next - t) * 1e7);
            if (due.QuadPart == 0) due.QuadPart = -1;
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            HANDLE waits[] = {stop_, timer};
            if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) == WAIT_OBJECT_0) {
                stopping = true;
                break;
            }

            double v = 0;
            const bool ok = source.reader->read(v) && std::isfinite(v) && v >= kind.lowest && v <= kind.highest;
            t = nowSeconds();
            if (ok) {
                std::lock_guard<std::mutex> g(lock_);
                if (!paused_) {
                    // This reading stands for the time since the previous one.
                    // Long gaps mean the PC slept, and do not count.
                    state_.hist.add(v, std::min(t - last, longestGap));
                }
                state_.health = Health::Ok;
                state_.now = v;
                state_.hasNow = true;
                ++state_.version;
                ++rateCount;
                lastGood = t;
            }
            last = t;
            if (t - rateStart >= std::max(1.0, 2 * period)) {
                std::lock_guard<std::mutex> g(lock_);
                state_.rate = rateCount / (t - rateStart);
                rateCount = 0;
                rateStart = t;
            }
            if (t - lastGood > std::max(3.0, 3 * period)) {  // the sensor went away: look for it again
                setHealth(Health::NoData);
                stopping = WaitForSingleObject(stop_, 1000) != WAIT_TIMEOUT;
                break;
            }
        }
        if (stopping) break;
    }
    CloseHandle(timer);
}

}  // namespace mtn
