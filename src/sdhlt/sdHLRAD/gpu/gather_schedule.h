#pragma once

#include <cmath>
#include <cstddef>
#include <string>

namespace rad
{
namespace gpu
{
    // A fixed number of rays pays a high driver cost for open rooms, yet
    // can take too long near a detailed mesh. Learn separate BSP and mesh
    // batch sizes from fenced submissions, excluding the pacing rests.
    class AOBatchSchedule
    {
    public:
        explicit AOBatchSchedule(bool models) : initial_(models ? 32768 : 262144), rays_(initial_) {}

        std::size_t limit(std::size_t directions, std::size_t capacity, bool paced) const
        {
            const std::size_t budget = paced ? rays_ : 16 * initial_;
            const std::size_t n = budget / (directions ? directions : 1);
            return n > capacity ? capacity : n ? n : 1;
        }

        void completed(std::size_t count, std::size_t requested, double seconds)
        {
            if (seconds > 0.005 && rays_ > initial_ / 4)
                rays_ /= 2;
            else if (count == requested && seconds > 0 && seconds < 0.0015 && rays_ < initial_ * 8)
                rays_ *= 2;
        }

    private:
        std::size_t initial_, rays_;
    };

    // Only sizes future, synchronous direct-gather submits. This never
    // resubmits work, handles a failed fence, or changes shader inputs.
    class DirectGatherSchedule
    {
    public:
        static constexpr std::size_t workgroup_items = 64;

        DirectGatherSchedule (std::size_t max_items, std::size_t light_work, int pcf,
                              const std::string &device, bool paced = false)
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
            if (paced)
            {
                // A rest between long calls is still a long burst of work on
                // the desktop. Budget projected ray counts as well as time.
                // Use an overflow-safe division, including for saturated work.
                const std::size_t light_cost = light_work ? light_work : 1;
                const std::size_t max_items_for_rays = (524288 / taps) / light_cost;
                ceiling_ = lesser (ceiling_, max_items_for_rays ? max_items_for_rays : 1);
                target_ = 0.006;
                slow_group_ = 0.050;
                growth_ = 1.25;
                // A single submitted wave still pays driver latency even
                // when only one lane has work. Do not divide light scenes
                // down to one sample just because the host was descheduled.
                // Heavy scenes retain the stricter ray-count ceiling above.
                if (!moderate && ceiling_ >= workgroup_items)
                    dense_floor_ = workgroup_items;
            }
            first_ = lesser (ceiling_, extreme ? 32 : (dense || unknown_device ? workgroup_items : 128));
            hint_ = first_;
            // A partially occupied group still launches a whole group. Keep
            // dense warmups intact while completed calls are comfortably below
            // the conservative wall budget, even when above the tuning target.
            if (!paced && dense && ceiling_ >= workgroup_items)
                dense_floor_ = first_;
            // The static workload cap is a safety bound. A measured cap is
            // only temporary on non-dense workloads: a successful cold call
            // may include driver deferred compilation, not per-item work.
            hard_ceiling_ = ceiling_;
            allow_reprobe_ = !dense;
        }

        void begin_chunk ()
        {
            // A new face chunk can have a different PVS and a different
            // cost distribution; keep the conservative global ceiling.
            hint_ = lesser (hint_, first_);
            stable_ = 0;
            prior_near_budget_ = 0.0;
        }

        std::size_t next (std::size_t remaining) const { return lesser (remaining, hint_); }
        std::size_t ceiling () const { return ceiling_; }
        double target_seconds () const { return target_; }

        void completed (std::size_t count, double seconds)
        {
            // Tails do not tell us the cost of a normal batch, even if
            // a tail crosses a face that is expensive to trace.
            if (!count || count != hint_ || !(seconds > 1e-6) || !std::isfinite (seconds))
                return;

            if (dense_floor_)
            {
                // Include host work and any deep pass, not just hardware
                // time, when deciding if a busy group really needs to shrink.
                if (count == dense_floor_ && seconds > slow_group_)
                {
                    if (prior_near_budget_ > 0.0)
                    {
                        const double observed = seconds < prior_near_budget_ ? seconds : prior_near_budget_;
                        // Try half a group only after repeated slow calls. Go
                        // smaller only if the last step substantially reduced
                        // the wall cost; never whittle down to one active lane.
                        if (dense_floor_ > 16 &&
                            (before_subgroup_ == 0.0 || observed <= 0.75 * before_subgroup_))
                        {
                            before_subgroup_ = observed;
                            dense_floor_ /= 2;
                            ceiling_ = hint_ = dense_floor_;
                            stable_ = 0;
                            prior_near_budget_ = 0.0;
                            return;
                        }
                    }
                    prior_near_budget_ = seconds;
                }
                else
                    prior_near_budget_ = 0.0;
            }

            // Size different pending work; no retry on failure.
            if (seconds > target_)
            {
                std::size_t smaller = bounded (static_cast<double> (count) * target_ / seconds);
                if (smaller < dense_floor_) smaller = dense_floor_;
                if (seconds > 2 * target_)
                    ceiling_ = lesser (ceiling_, smaller);
                hint_ = lesser (hint_, lesser (ceiling_, smaller));
                stable_ = 0;
                return;
            }

            // Only comfortably fast *consecutive* full batches can reopen
            // a measured cap; keep the hard dense/TDR protections intact.
            if (seconds >= 0.8 * target_)
            {
                stable_ = 0;
                return;
            }
            if (stable_ < 4 && ++stable_ < 4)
                return;

            const double scale = target_ / seconds < growth_ ? target_ / seconds : growth_;
            if (hint_ == ceiling_)
            {
                if (!allow_reprobe_ || ceiling_ == hard_ceiling_)
                    return;
                const std::size_t probe = bounded_by(static_cast<double> (count) * scale, hard_ceiling_);
                ceiling_ = lesser(hard_ceiling_, probe > count ? probe : count + 1);
                hint_ = ceiling_;
                stable_ = 0;
                return;
            }

            const std::size_t estimate = bounded (static_cast<double> (count) * scale);
            hint_ = lesser (ceiling_, estimate > count ? estimate : count + 1);
        }

    private:
        static std::size_t lesser (std::size_t a, std::size_t b) { return a < b ? a : b; }
        static std::size_t bounded_by (double n, std::size_t cap)
        {
            return n < 1 ? 1 : (n >= static_cast<double> (cap) ? cap : static_cast<std::size_t> (n));
        }
        std::size_t bounded (double n) const { return bounded_by(n, ceiling_); }

        std::size_t first_ = 1;
        std::size_t hint_ = 1;
        std::size_t ceiling_ = 1;
        std::size_t hard_ceiling_ = 1;
        bool allow_reprobe_ = false;
        std::size_t dense_floor_ = 0;
        unsigned stable_ = 0;
        double prior_near_budget_ = 0.0;
        double before_subgroup_ = 0.0;
        double slow_group_ = 1.10;
        double target_ = 0.25;
        double growth_ = 1.50;
    };
}
}
