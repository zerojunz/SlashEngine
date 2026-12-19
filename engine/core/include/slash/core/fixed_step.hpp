#pragma once

namespace slash {

class FixedStep {
public:
    explicit FixedStep(double tick_hz, int max_ticks_per_advance = 8);

    int advance(double elapsed_seconds);

    [[nodiscard]] double tick_seconds() const noexcept { return tick_seconds_; }

    [[nodiscard]] double alpha() const noexcept { return accumulator_ / tick_seconds_; }

private:
    double tick_seconds_;
    int max_ticks_per_advance_;
    double accumulator_ = 0.0;
};

}
