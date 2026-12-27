#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace rad
{
namespace gpu
{
    // Compute queues can expose fewer than 64 valid timestamp bits. Subtract
    // modulo the advertised range and ignore unavailable or invalid clocks.
    inline double elapsed_gpu_ns(uint64_t first, uint64_t last, unsigned bits, double period)
    {
        if (bits < 36 || bits > 64 || !(period > 0))
            return 0;
        const uint64_t mask = UINT64_MAX >> (64 - bits);
        return double((last - first) & mask) * period;
    }

    // CPU work between submissions counts towards the required rest.
    // No credit accumulates while idle, so a long CPU stage cannot fund a
    // subsequent burst. This controls duty cycle, not instantaneous occupancy.
    class DutyCycle
    {
    public:
        using Clock = std::chrono::steady_clock;
        using Time = Clock::time_point;
        using Duration = Clock::duration;

        explicit DutyCycle(int percent = 100) : percent_(percent) {}
        bool limited() const { return percent_ < 100; }

        Duration delay(Time now) const
        {
            return now < resume_ ? resume_ - now : Duration::zero();
        }

        void submitted(Time now)
        {
            start_ = now;
            pending_ = true;
        }

        void completed(Time now, double device_ns = 0)
        {
            // Collecting an already paced asynchronous slot can wait twice.
            if (!pending_)
                return;
            pending_ = false;
            const Duration wall = now - start_;
            busy_ += wall;
            if (wall > longest_) longest_ = wall;
            Duration charged = wall;
            // A low-priority worker can be descheduled long after the GPU
            // finished. Prefer the queue clock, retaining 10% + 50 us for
            // overhead. Without a valid reading charge the entire wall time.
            using Ns = std::chrono::duration<double, std::nano>;
            if (device_ns > 0 && device_ns <= Ns(wall).count())
            {
                ++measured_count_;
                device_ns_ += device_ns;
                const double padded_ns = device_ns * 1.1 + 50000.0;
                if (padded_ns < Ns(wall).count())
                    charged = std::chrono::duration_cast<Duration>(Ns(padded_ns));
            }
            charged_ += charged;
            ++count_;
            resume_ = now + charged * (100 - percent_) / percent_;
        }

        double active_seconds() const { return std::chrono::duration<double>(busy_).count(); }
        double charged_seconds() const { return std::chrono::duration<double>(charged_).count(); }
        double measured_seconds() const { return device_ns_ * 1e-9; }
        std::size_t measured_count() const { return measured_count_; }
        double longest_seconds() const { return std::chrono::duration<double>(longest_).count(); }
        std::size_t submissions() const { return count_; }

    private:
        int percent_;
        bool pending_ = false;
        Time start_{}, resume_{};
        Duration busy_{}, charged_{}, longest_{};
        std::size_t count_ = 0, measured_count_ = 0;
        double device_ns_ = 0;
    };
}
}
