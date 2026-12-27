#pragma once

#include <chrono>
#include <cstddef>

namespace rad
{
namespace gpu
{
    // Charge an entire submission, including driver overhead and queue waits,
    // to RAD. CPU work between submissions counts towards the required rest.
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

        void completed(Time now)
        {
            // Collecting an already paced asynchronous slot can wait twice.
            if (!pending_)
                return;
            pending_ = false;
            const Duration charged = now - start_;
            busy_ += charged;
            if (charged > longest_) longest_ = charged;
            ++count_;
            resume_ = now + charged * (100 - percent_) / percent_;
        }

        double active_seconds() const { return std::chrono::duration<double>(busy_).count(); }
        double longest_seconds() const { return std::chrono::duration<double>(longest_).count(); }
        std::size_t submissions() const { return count_; }

    private:
        int percent_;
        bool pending_ = false;
        Time start_{}, resume_{};
        Duration busy_{}, longest_{};
        std::size_t count_ = 0;
    };
}
}
