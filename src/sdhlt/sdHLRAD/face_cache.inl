#ifdef SDHLT_GPU
#include <cmath>
#include <cstdint>
#include <memory>

// Native format, keyed by the tool version and scene. Never serialize pointers.
// Refuse an unsupported or oversized cache before touching the disk.
bool RadFaceCacheFits (size_t &total, size_t limit)
{
    auto add = [&](size_t count, size_t unit) {
        if (count > (limit - total) / unit) return false;
        total += count * unit;
        return true;
    };
    for (int f = 0; f < g_numfaces; ++f)
    {
        const auto &fl = facelight[f];
        const auto &face = g_dfaces[f];
        if (fl.numsamples < 0 || face.styles[1] != 255 ||
            face.styles[0] != (fl.numsamples ? 0 : 255)) return false;
        const size_t perSample = 2 * sizeof (vec3_t) + sizeof (fl.samples[0]->surface) +
                                 (fl.ao ? sizeof (vec_t) : 0);
        if (!add (1, sizeof fl.numsamples + sizeof (byte)) ||
            !add (size_t (fl.numsamples), perSample)) return false;
        for (auto p = g_face_patches[f]; p; p = p->next)
        {
            if (p->totalstyle[1] != 255 || p->directstyle[1] != 255 ||
                p->totalstyle[0] || p->directstyle[0] ||
                !add (1, sizeof p->samples + 2 * sizeof (vec3_t))) return false;
        }
    }
    return true;
}

bool RadPackFaces (void *sink, bool (*write)(void *, const void *, size_t))
{
    auto append = [&](const auto &value) { return write (sink, &value, sizeof value); };
    for (int f = 0; f < g_numfaces; ++f)
    {
        const auto &fl = facelight[f];
        const auto &face = g_dfaces[f];
        if (face.styles[1] != 255 || face.styles[0] != (fl.numsamples ? 0 : 255)) return false;
        if (!append (fl.numsamples) || !append (byte (fl.ao != nullptr))) return false;
        for (int j = 0; j < fl.numsamples; ++j)
        {
            const auto &s = fl.samples[0][j];
            if (!append (s.pos) || !append (s.light) || !append (s.surface) ||
                (fl.ao && !append (fl.ao[j]))) return false;
        }
        for (auto p = g_face_patches[f]; p; p = p->next)
        {
            if (p->totalstyle[1] != 255 || p->directstyle[1] != 255 ||
                p->totalstyle[0] || p->directstyle[0]) return false;
            if (!append (p->samples) || !append (p->totallight[0]) ||
                !append (p->directlight[0])) return false;
        }
    }
    return true;
}

// Stage only the live results, not an additional serialized cache image.
struct FaceCacheFree
{
    void operator() (void *buffer) const { free (buffer); }
};

bool RadUnpackFaces (void *source, bool (*readBytes)(void *, void *, size_t),
                     bool (*verified)(void *), const std::vector<byte> &reuse)
{
    struct Face
    {
        std::unique_ptr<sample_t, FaceCacheFree> samples;
        std::unique_ptr<vec_t, FaceCacheFree> ao;
        int count = 0;
    };
    struct Patch
    {
        patch_t *target;
        vec_t count;
        vec3_t total, direct;
    };
    std::vector<Face> staged (g_numfaces);
    std::vector<Patch> patches;
    auto read = [&](auto &value) { return readBytes (source, &value, sizeof value); };
    auto rgb = [&](vec3_t &v) {
        return read (v) && std::isfinite (v[0]) && std::isfinite (v[1]) && std::isfinite (v[2]);
    };
    for (int f = 0; f < g_numfaces; ++f)
    {
        const bool apply = reuse[f] != 0;
        const auto &face = g_dfaces[f];
        auto &pending = staged[f];
        int n;
        byte ao;
        const bool special = (g_texinfo[face.texinfo].flags & TEX_SPECIAL) != 0;
        if (!read (n) || n < 0 || n > MAX_SINGLEMAP || (n == 0) != special ||
            !read (ao) || ao > 1 || (ao && !n)) return false;
        if (!special)
        {
            int mins[2], maxs[2];
            GetFaceExtents (f, mins, maxs);
            if (n != (maxs[0] - mins[0] + 1) * (maxs[1] - mins[1] + 1) ||
                bool (ao) != (g_ao_enable && g_ao_all)) return false;
        }
        // Geometry-only AO remains reusable even when we must retrace RGB.
        if (ao)
        {
            pending.ao.reset ((vec_t *)malloc (sizeof (vec_t) * n));
            hlassume (pending.ao != nullptr, assume_NoMemory);
        }
        pending.count = n;
        if (apply && n)
        {
            pending.samples.reset ((sample_t *)malloc (sizeof (sample_t) * n));
            hlassume (pending.samples != nullptr, assume_NoMemory);
        }
        for (int j = 0; j < n; ++j)
        {
            sample_t result;
            vec_t occlusion = 0;
            if (!rgb (result.pos) || !rgb (result.light) || !read (result.surface) ||
                result.surface < 0 || result.surface >= g_numfaces ||
                (ao && (!read (occlusion) || !std::isfinite (occlusion)))) return false;
            if (apply) pending.samples.get ()[j] = result;
            if (ao) pending.ao.get ()[j] = occlusion;
        }
        for (auto p = g_face_patches[f]; p; p = p->next)
        {
            Patch record{p};
            if (!read (record.count) || !std::isfinite (record.count) ||
                !rgb (record.total) || !rgb (record.direct)) return false;
            if (apply) patches.push_back (record);
        }
    }
    // No state changes until the structure, file length and complete
    // checksum are verified. A damaged or interrupted file is just a miss.
    if (!verified (source)) return false;
    for (int f = 0; f < g_numfaces; ++f)
    {
        auto &face = g_dfaces[f];
        auto &fl = facelight[f];
        auto &pending = staged[f];
        if (pending.ao) fl.ao = pending.ao.release ();
        if (!reuse[f]) continue;
        face.lightofs = -1;
        memset (face.styles, 255, sizeof face.styles);
        fl.numsamples = pending.count;
        if (pending.count)
        {
            face.styles[0] = 0;
            fl.samples[0] = pending.samples.release ();
        }
    }
    for (const auto &record : patches)
    {
        auto *p = record.target;
        p->samples = record.count;
        memset (p->totalstyle, 255, sizeof p->totalstyle);
        memset (p->directstyle, 255, sizeof p->directstyle);
        p->totalstyle[0] = p->directstyle[0] = 0;
        VectorCopy (record.total, p->totallight[0]);
        VectorCopy (record.direct, p->directlight[0]);
    }
    return true;
}
#endif
