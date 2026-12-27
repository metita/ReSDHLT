#include "../src/sdhlt/sdHLRAD/gpu/gather_schedule.h"
#include "../src/sdhlt/sdHLRAD/gpu/duty.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

using rad::gpu::DirectGatherSchedule;

static void check (bool ok, const char *why)
{
    if (!ok) throw std::runtime_error (why);
}

// The previous policy, with the original 256-item floor and PCF cap.
struct OldSchedule
{
    std::size_t hint = 256, cap = 65536 / 9;
    void begin_chunk () {}
    std::size_t next (std::size_t remaining) const { return std::min (remaining, hint); }
    void completed (std::size_t count, double seconds)
    {
        if (seconds > 0.70)
            cap = std::min (cap, std::max (std::size_t{256}, std::size_t (count * 0.70 / seconds)));
        if (seconds > 1e-6)
            hint = std::clamp (std::size_t (count * std::clamp (0.35 / seconds, 0.25, 1.5)),
                               std::size_t{256}, cap);
    }
};

struct Output
{
    std::vector<std::size_t> order;
    std::vector<std::array<std::uint8_t, 3>> pixels;
    std::vector<std::pair<std::size_t, int>> near;
    std::size_t calls = 0;
    std::size_t smallest = std::numeric_limits<std::size_t>::max ();
    bool ok = true;
};

template<class Schedule>
Output exercise (Schedule schedule, bool partial, std::size_t fail_on = 0)
{
    Output out;
    out.pixels.resize (13331);
    for (std::size_t chunk = 0; chunk != 3; ++chunk)
    {
        schedule.begin_chunk ();
        std::vector<std::size_t> queue;
        for (std::size_t i = chunk * 4444; i < std::min ((chunk + 1) * 4444, out.pixels.size ()); ++i)
            if (!partial || (i % 7 != 1 && i % 11 != 6)) queue.push_back (i);
        for (std::size_t base = 0; base < queue.size ();)
        {
            const std::size_t count = schedule.next (queue.size () - base);
            check (count && count <= queue.size () - base, "invalid bounds or stuck");
            ++out.calls;
            // A synchronous backend failure means no result committed from
            // this call and no resubmission at a different batch size.
            if (out.calls == fail_on)
            {
                out.ok = false;
                return out;
            }
            out.smallest = std::min (count, out.smallest);
            for (std::size_t i = 0; i < count; ++i)
            {
                const auto id = queue[base + i];
                out.order.push_back (id);
                const auto value = static_cast<std::uint32_t> (id) * 2654435761u;
                out.pixels[id] = {std::uint8_t (value), std::uint8_t (value >> 13), std::uint8_t (value >> 24)};
            }
            // Model noncanonical near-pair append order in a GPU dispatch.
            // The caller sorts by global (item, light) before resolving.
            for (std::size_t i = count; i > 0; --i)
            {
                const auto item = queue[base + i - 1];
                out.near.emplace_back (item, 17);
                out.near.emplace_back (item, 3);
            }
            // Timings deliberately change with face region and preserve
            // narrow tails. This is a deterministic dispatcher test, not FPS.
            const double seconds = count * (base >= 1600 && base < 2320 ? 0.012 : 0.0008);
            base += count;
            schedule.completed (count, seconds);
        }
    }
    std::sort (out.near.begin (), out.near.end ());
    return out;
}

static void check_duty_cycle ()
{
    using rad::gpu::DutyCycle;
    using namespace std::chrono;
    const DutyCycle::Time start{};
    using rad::gpu::elapsed_gpu_ns;
    check(elapsed_gpu_ns(42, 46, 64, 2.5) == 10, "wrong timestamp period");
    check(elapsed_gpu_ns((UINT64_C(1) << 36) - 2, 3, 36, 2) == 10, "timestamp wrap");
    check(elapsed_gpu_ns(UINT64_MAX, 1, 64, 1) == 2, "full-width timestamp wrap");
    check(elapsed_gpu_ns(0, 1, 0, 1) == 0 && elapsed_gpu_ns(0, 1, 65, 1) == 0,
          "invalid timestamp bits");
    DutyCycle queued(50);
    queued.submitted(start);
    queued.completed(start + milliseconds(20), 1000000);
    check(queued.measured_count() == 1 && std::abs(queued.measured_seconds() - 0.001) < 1e-8,
          "lost device measurement");
    check(queued.delay(start + milliseconds(20)) == microseconds(1150), "unexpected padded charge");
    queued.submitted(start + milliseconds(25));
    queued.completed(start + milliseconds(26), 2000000);
    check(queued.delay(start + milliseconds(26)) == milliseconds(1), "unreliable timestamp accepted");
    check(queued.measured_count() == 1 && std::abs(queued.charged_seconds() - 0.00215) < 1e-8,
          "wall time fallback not charged");
    check(std::abs(queued.active_seconds() - 0.021) < 1e-8, "lost host time");
    for (int percent : {1, 25, 50, 100})
    {
        DutyCycle duty (percent);
        check (duty.limited () == (percent < 100), "duty enabled at the wrong percentage");
        check (duty.delay (start) == milliseconds (0), "first submit delayed");
        duty.submitted (start);
        auto done = start + milliseconds (100);
        duty.completed (done);
        const auto rest = milliseconds (100 * (100 - percent) / percent);
        check (duty.delay (done) == rest, "wrong rest after a submit");
        duty.completed (done + milliseconds (1));
        check (duty.delay (done) == rest, "double wait charged twice");
        check (duty.delay (done + rest / 2) == rest - rest / 2, "CPU work did not earn rest");
        done += seconds (30);
        check (duty.delay (done) == milliseconds (0), "negative rest after idle time");
        duty.submitted (done);
        duty.completed (done + milliseconds (100));
        check (duty.delay (done + milliseconds (100)) == rest, "idle time banked for a burst");
        check (std::abs (duty.active_seconds () - 0.2) < 1e-8, "wrong active time");
        check (duty.submissions () == 2, "wrong number of paced submissions");
        check (std::abs (duty.longest_seconds () - 0.1) < 1e-8, "wrong longest submission");
    }
}

int main ()
{
    try
    {
        check_duty_cycle ();
        rad::gpu::AOBatchSchedule models(true), bsp(false);
        check(models.limit(1026, 16384, true) == 31, "initial AO model budget");
        check(bsp.limit(1026, 16384, true) == 255, "initial AO BSP budget");
        models.completed(1, 31, 0.0001);
        check(models.limit(1026, 16384, true) == 31, "partial AO batch grew");
        for (int i = 0; i < 10; ++i)
        {
            auto n = models.limit(1026, 16384, true);
            models.completed(n, n, 0.001);
        }
        check(models.limit(1026, 16384, true) == 255, "paced AO exceeded ray budget");
        for (int i = 0; i < 20; ++i) models.completed(1, 1, 0.01);
        check(models.limit(1026, 16384, true) == 7, "AO batch floor");
        check(models.limit(1026, 16384, false) == 511, "unpaced AO changed");
        check(bsp.limit(6, 4096, true) == 4096, "AO exceeded buffer capacity");
        check(bsp.limit(1000000, 4096, true) == 1, "empty AO batch");
        DirectGatherSchedule paced (65536, 57000, 2, "GPU", true);
        check (paced.next (500) == 2 && paced.target_seconds () < 0.01, "large first paced batch");
        paced.completed (2, 0.030);
        check (paced.next (500) == 1, "paced floor blocked downsizing");
        DirectGatherSchedule saturated (65536, std::numeric_limits<std::size_t>::max (), 8, "", true);
        check (saturated.next (500) == 1, "paced ray limit overflow");
        DirectGatherSchedule shared (65536, 300, 2, "GPU", true);
        shared.completed (128, 0.030);
        for (int i = 0; i < 16; ++i)
            shared.completed (shared.next (500), 0.012);
        check (shared.next (500) == 64, "host latency starved a light paced dispatch");
        for (int i = 0; i < 4; ++i)
            shared.completed (shared.next (500), 0.001);
        check (shared.next (500) > 64, "paced dispatch did not recover");
        for (int i = 0; i < 3; ++i)
            shared.completed (shared.next (500), 0.065);
        check (shared.next (500) == 32, "repeated slow waves ignored");
        DirectGatherSchedule medium (65536, 4096, 2, "GPU", true);
        medium.completed (medium.next (500), 0.060);
        check (medium.next (500) < 16, "ray budget overruled by paced wave floor");
        DirectGatherSchedule nvidia (65536, 13931, 3, "NVIDIA GeForce GTX 1060 3GB");
        DirectGatherSchedule amd (65536, 13931, 3, "AMD Radeon RX 580 Series");
        DirectGatherSchedule tiny (8, 1, 64, "");
        DirectGatherSchedule unknown (65536, 200, 1, "");
        DirectGatherSchedule light (65536, 200, 1, "any adapter");
        DirectGatherSchedule extreme (65536, std::numeric_limits<std::size_t>::max (), 8, "Radeon");
        check (nvidia.next (1000) == 64 && nvidia.ceiling () == 128, "dense NVIDIA warmup");
        check (amd.next (1000) == nvidia.next (1000) && amd.ceiling () == nvidia.ceiling (),
               "vendor name must not affect the same workload");
        check (unknown.next (1000) == 64 && unknown.ceiling () == 256, "unknown device warmup");
        check (light.next (1000) == 128 && light.ceiling () == 65536, "light scene has no heavy cap");
        check (tiny.next (0) == 0 && tiny.next (12) == 1, "minimal/empty capacity");
        check (extreme.next (1000) == 32 && extreme.ceiling () == 64, "extreme warmup");
        for (int i = 0; i != 3; ++i) nvidia.completed (64, 0.005);
        check (nvidia.next (1000) == 64, "warmup grew too early");
        nvidia.completed (64, 0.005);
        check (nvidia.next (1000) > 64 && nvidia.next (1000) <= 80, "growth bound");
        nvidia.begin_chunk ();
        check (nvidia.next (1000) == 64, "reseeding a new face chunk");
        for (int i = 0; i != 12; ++i) nvidia.completed (5, 0.00001);
        check (nvidia.next (1000) == 64, "tiny tails must not tune growth");
        nvidia.completed (64, std::numeric_limits<double>::quiet_NaN ());
        nvidia.completed (64, std::numeric_limits<double>::infinity ());
        nvidia.completed (64, 0);
        check (nvidia.next (1000) == 64, "invalid timing changed the schedule");
        // Measured local Tides sequence: one group at 0.866 s vs
        // one active lane at 0.452/0.402 s. Do not starve the next batch.
        nvidia.completed (64, 0.866);
        nvidia.completed (1, 0.452);
        nvidia.completed (1, 0.402);
        check (nvidia.next (1000) == 64 && nvidia.ceiling () == 64, "Tides lost a completed group");
        nvidia.completed (64, 1.16);
        check (nvidia.next (1000) == 64, "single slow group shrank");
        nvidia.completed (64, 0.95);
        nvidia.completed (64, 1.19);
        check (nvidia.next (1000) == 64, "nonconsecutive slow groups shrank");
        nvidia.begin_chunk ();
        nvidia.completed (64, 1.22);
        check (nvidia.next (1000) == 64, "previous chunk counted towards slow runs");
        nvidia.completed (64, 1.20);
        check (nvidia.next (1000) == 32 && nvidia.ceiling () == 32, "repeated near-budget group did not shrink");
        for (int i = 0; i != 10; ++i) nvidia.completed (32, 1.17);
        nvidia.begin_chunk ();
        check (nvidia.next (1000) == 32 && nvidia.ceiling () == 32, "fixed-cost subgroup shrank again");
        DirectGatherSchedule scales (65536, 13931, 3, "any adapter");
        scales.completed (64, 1.90);
        scales.completed (64, 1.80);
        scales.completed (32, 1.32);
        scales.completed (32, 1.30);
        check (scales.next (1000) == 16, "meaningful subgroup reduction not retained");
        scales.completed (16, 1.30);
        scales.completed (16, 1.30);
        check (scales.next (1000) == 16, "dense policy starved the workgroup");
        light.completed (128, 0.5);
        check (light.next (1000) == 64 && light.ceiling () == 65536, "non-dense policy changed");
        DirectGatherSchedule startup (65536, 443, 2, "software Vulkan");
        startup.completed (128, 9.093);
        check (startup.next (10000) == 3 && startup.ceiling () == 3,
               "exceptionally slow successful submit should shrink immediately");
        for (int i = 0; i != 3; ++i) startup.completed (3, 0.001);
        check (startup.next (10000) == 3, "reprobed before four fast full batches");
        startup.completed (2, 4.0); // the small tail is ignored, even if slow
        startup.completed (3, 0.001);
        check (startup.next (10000) == 4, "small cap could not recover after cold compile");
        for (int i = 0; i != 80; ++i)
            startup.completed (startup.next (10000), 0.001);
        check (startup.next (10000) >= 128 && startup.ceiling () <= 16384,
               "fast full batches could not recover within the hard PCF limit");
        DirectGatherSchedule persist (65536, 443, 2, "software Vulkan");
        persist.completed (128, 9.093);
        for (int i = 0; i != 20; ++i)
        {
            persist.completed (persist.next (10000), 0.001);
            persist.completed (persist.next (10000), 0.21);
        }
        check (persist.next (10000) == 3, "unsteady timings lifted a protective limit");
        tiny.completed (1, 4.0);
        check (tiny.next (99) == 1 && tiny.ceiling () == 1, "cannot shrink below one work item");

        for (const bool partial : {false, true})
        {
            const auto old = exercise (OldSchedule{}, partial);
            const auto newer = exercise (DirectGatherSchedule{65536, 13931, 3, "Radeon RX 580"}, partial);
            check (old.ok && newer.ok && old.order == newer.order, "changed ordered submitted item IDs");
            check (std::adjacent_find (newer.order.begin (), newer.order.end ()) == newer.order.end (), "duplicated work");
            if (!partial) check (newer.order.size () == 13331, "work missing");
            check (old.pixels == newer.pixels, "changed scattered result bytes");
            check (old.near == newer.near, "changed canonical near pair ordering");
            const auto fail = exercise (DirectGatherSchedule{65536, 13931, 3, "Radeon RX 580"}, partial, 3);
            check (!fail.ok && fail.calls == 3 && fail.order.size () < newer.order.size (), "failure retried");
            check (std::equal (fail.order.begin (), fail.order.end (), newer.order.begin ()), "wrong prefix before failure");
            std::cout << (partial ? "partial" : "full") << ": " << newer.order.size ()
                      << " ordered items, " << newer.near.size () << " sorted pairs, "
                      << old.calls << " old vs " << newer.calls << " new model batches\n";
        }
        std::cout << "adaptive direct gather scheduling checks passed\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what () << '\n';
        return 1;
    }
}
