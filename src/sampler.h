// Reads one sensor on its own thread, as often as asked, into a histogram.
#pragma once
#include "sensors.h"

#include <windows.h>

#include <mutex>
#include <thread>

namespace mtn {

class Sampler {
public:
    struct State {
        SensorInfo info;
        Health health = Health::Starting;
        Histogram hist{1};
        bool hasNow = false;
        double now = 0;
        double rate = 0;       // readings per second, measured
        uint64_t version = 0;  // changes whenever anything above does
    };

    Sampler() = default;
    Sampler(const Sampler&) = delete;
    ~Sampler() { stop(); }

    // `seed` is data to continue from; an empty histogram starts fresh.
    // `prefillSeconds` only applies to simulated sensors.
    void start(const std::string& id, int hz, Histogram seed, double prefillSeconds = 0);
    void stop();
    void setPaused(bool paused);

    Histogram take();               // returns the data and starts over
    void restore(Histogram saved);  // puts data back, dropping what came since
    bool update(State& state);      // copies only if something changed
    Histogram copy();

private:
    void run(std::string id, int hz, double prefill);
    void setHealth(Health h);

    std::thread thread_;
    HANDLE stop_ = nullptr;
    std::mutex lock_;
    State state_;
    bool paused_ = false;
};

}  // namespace mtn
