#pragma once

#include <cmath>
#include <cstddef>
#include <string>

namespace rad
{
namespace gpu
{
    // Only sizes future, synchronous direct-gather submits. This never
    // resubmits work, handles a failed fence, or changes shader inputs.
    class DirectGatherSchedule
    {
    public:
        static constexpr std::size_t workgroup_items = 64;

        DirectGatherSchedule (std::size_t max_items, std::size_t light_work, int pcf,
                              const std::string &device)
        {
            // Use the same estimates across vendors. A missing adapter
            // description is merely a reason to start more conservatively;
            // actual completed calls govern subsequent sizes.
            const bool unknown_device = device.empty ();
            const std::size_t width = pcf > 1 ? static_cast<std::size_t> (pcf) : 1;
            const std::size_t limit = max_items ? max_items : 1;
            const std::size_t taps = width > limit / width ? limit : width * width;
            ceiling_ = limit / taps;
            if (!ceiling_) ceiling_ = 1;

            const auto work_at_least = [=] (std::size_t v) {
                return light_work >= v / taps + (v % taps ? 1 : 0);
            };
            const bool extreme = work_at_least (400000);
            const bool dense = extreme || work_at_least (65536);
            const bool moderate = dense || work_at_least (16384) || unknown_device;

            if (dense)
            {
                // Do not let one cheap face group ramp a dense workload
                // straight back to the oversized historical batch floor.
                ceiling_ = lesser (ceiling_, extreme ? 64 : 128);
                target_ = 0.15;
                growth_ = 1.25;
            }
            else if (moderate)
            {
                ceiling_ = lesser (ceiling_, unknown_device ? 256 : 512);
                target_ = 0.20;
                growth_ = 1.25;
            }
            first_ = lesser (ceiling_, extreme ? 32 : (dense || unknown_device ? workgroup_items : 128));
            hint_ = first_;
        }

        void begin_chunk ()
        {
            // A new face chunk can have a different PVS and a different
            // cost distribution; keep the conservative global ceiling.
            hint_ = lesser (hint_, first_);
            stable_ = 0;
        }

        std::size_t next (std::size_t remaining) const { return lesser (remaining, hint_); }
        std::size_t ceiling () const { return ceiling_; }
        double target_seconds () const { return target_; }

        void completed (std::size_t count, double seconds)
        {
            if (!count || !(seconds > 1e-6) || !std::isfinite (seconds))
                return;

            // A measured slow call has finished, so it is now safe to use
            // its wall time to size *different* pending work. There is no
            // artificial 256/64-item floor; fewer than one group's worth of
            // active items may be needed on costly faces.
            if (seconds > target_)
            {
                const std::size_t smaller = bounded (static_cast<double> (count) * target_ / seconds);
                if (seconds > 2 * target_)
                    ceiling_ = lesser (ceiling_, smaller);
                hint_ = lesser (hint_, lesser (ceiling_, smaller));
                stable_ = 0;
                return;
            }

            // A short tail is not evidence that a normal batch is cheap.
            if (count != hint_)
                return;
            if (stable_ < 4 && ++stable_ < 4)
                return;
            if (seconds >= 0.8 * target_ || hint_ == ceiling_)
                return;

            const double scale = target_ / seconds < growth_ ? target_ / seconds : growth_;
            const std::size_t estimate = bounded (static_cast<double> (count) * scale);
            hint_ = lesser (ceiling_, estimate > count ? estimate : count + 1);
        }

    private:
        static std::size_t lesser (std::size_t a, std::size_t b) { return a < b ? a : b; }
        std::size_t bounded (double n) const
        {
            return n < 1 ? 1 : (n >= static_cast<double> (ceiling_) ? ceiling_ : static_cast<std::size_t> (n));
        }

        std::size_t first_ = 1;
        std::size_t hint_ = 1;
        std::size_t ceiling_ = 1;
        unsigned stable_ = 0;
        double target_ = 0.25;
        double growth_ = 1.50;
    };
}
}
