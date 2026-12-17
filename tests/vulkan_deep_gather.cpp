// Native Vulkan fixture. Each coplanar node pushes one deferred sibling,
// so these rays cannot accidentally pass using the shallow kernel alone.
#include "gpu.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <vector>

using namespace rad::gpu;

static void require(bool ok, const char* what)
{
    if (ok)
        return;
    std::cerr << what << ": " << last_error() << '\n';
    std::exit(1);
}

static gather_scene scene(int pcf)
{
    gather_scene x;
    x.pcf = pcf;
    constexpr int depth = 49; // primary 32, fallback 64
    for (int i = 0; i < depth; ++i)
        x.tnodes.push_back({{0.f, 1.f, 0.f}, 0.f, 1, {i + 1 < depth ? i + 1 : -1, -1}, 0});
    for (int s = 0; s < 2; ++s)
    {
        light_gpu l{};
        l.type = 1;
        l.topatch = s;
        l.origin[0] = 16.f;
        l.origin[1] = s == 0 ? 16.f : 0.f;
        l.intensity[0] = 512.f;
        l.intensity[1] = 256.f;
        l.intensity[2] = 128.f;
        l.fade = 1.f;
        x.lights.push_back(l);
        l.type = 0;
        l.origin[0] = 4.f;
        l.normal[0] = -1.f;
        l.patch_emitter_range = 40.f;
        l.patch_area = 1.f;
        x.lights.push_back(l);
    }
    x.lightleafs.push_back({1, 0, 4, 0});
    x.face_gap = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f};
    if (pcf > 1)
    {
        const float projection[] = {1, 0, 0, 0, 0, 1, 0, 0, -128, 128, -128, 128};
        x.face_gap.insert(x.face_gap.end(), std::begin(projection), std::end(projection));
    }
    x.face_gap.push_back(0.f);
    return x;
}

static void check_outputs(const std::vector<gather_result_gpu>& result,
                          std::vector<near_pair>& near, size_t count)
{
    require(result.size() == count && near.size() == count, "expected one near pair per item");
    std::sort(near.begin(), near.end(), [](const near_pair& a, const near_pair& b) {
        return a.item < b.item;
    });
    for (size_t i = 0; i < count; ++i)
    {
        const auto &r = result[i];
        require(r.touched == 1 && r.pad0 == 0 && r.pad2 == 0, "finished result");
        require(r.pad1 == (i % 2 ? 4u : 1u), "dependency mask");
        require(r.adds[0] == 2.f && r.adds[1] == 1.f && r.adds[2] == 0.5f, "radiance");
        require(near[i].item == i && near[i].light == (i % 2 ? 3u : 1u), "near pair remapping");
    }
}

int main()
{
    require(available(), "Vulkan device unavailable");
    std::vector<work_item_gpu> items(37); // non-multiple at all test widths
    for (size_t i = 0; i < items.size(); ++i)
    {
        auto& item = items[i];
        item.pos[1] = i % 2 ? 0.f : 16.f;
        item.normal[0] = 1.f;
        item.cone_power = item.cone_scale = 1.f;
        item.step = static_cast<int>(i % 2);
        item.sky_reach = 0;
    }
    std::vector<gather_result_gpu> result;
    std::vector<near_pair> near;
    for (int pcf : {1, 3})
    {
        const auto x = scene(pcf);
        gather_batch_metrics m;
        require(gather_begin(x, {1}, 1, 64), "gather_begin");
        require(gather_batch(items.data(), 1, result, near, &m), "straight first gather");
        check_outputs(result, near, 1);
        require(m.deep_retry_items == 0 && !m.deep_pipeline_created, "unused deep pipeline was built");
        for (bool first : {true, false})
        {
            require(gather_batch(items.data(), items.size(), result, near, &m), "mixed gather");
            check_outputs(result, near, items.size());
            require(m.deep_retry_items == items.size() / 2 && m.deep_variant_depth == 64,
                    "actual deep dispatch");
            require(m.deep_pipeline_created == first, "deep pipeline cache");
        }
        gather_end();
        std::cout << "PASS deep retry PCF " << pcf << ": 18 retried, 37 exact outputs\n";
    }
}
