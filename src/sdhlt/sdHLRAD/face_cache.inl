#ifdef SDHLT_GPU
#include <cmath>
#include <cstdint>

// Native format, keyed by the tool version and scene. Never serialize pointers.
bool RadPackFaces (std::vector<byte> &data)
{
    auto append = [&](const auto &value) {
        const byte *p = reinterpret_cast<const byte *> (&value);
        data.insert (data.end (), p, p + sizeof value);
    };
    for (int f = 0; f < g_numfaces; ++f)
    {
        const auto &fl = facelight[f];
        const auto &face = g_dfaces[f];
        if (face.styles[1] != 255 || face.styles[0] != (fl.numsamples ? 0 : 255)) return false;
        append (fl.numsamples);
        append (byte (fl.ao != nullptr));
        for (int j = 0; j < fl.numsamples; ++j)
        {
            const auto &s = fl.samples[0][j];
            append (s.pos);
            append (s.light);
            append (s.surface);
            if (fl.ao) append (fl.ao[j]);
        }
        for (auto p = g_face_patches[f]; p; p = p->next)
        {
            if (p->totalstyle[1] != 255 || p->directstyle[1] != 255 ||
                p->totalstyle[0] || p->directstyle[0]) return false;
            append (p->samples);
            append (p->totallight[0]);
            append (p->directlight[0]);
        }
        if (data.size () > (512u << 20)) return false;
    }
    return true;
}

bool RadUnpackFaces (const byte *start, const byte *end, const std::vector<byte> &reuse)
{
    // Validate the entire payload before committing a single face.
    for (int pass = 0; pass < 2; ++pass)
    {
        const byte *pos = start;
        auto read = [&](auto &value) {
            if (size_t (end - pos) < sizeof value) return false;
            memcpy (&value, pos, sizeof value);
            pos += sizeof value;
            return true;
        };
        auto rgb = [&](vec3_t &v) {
            return read (v) && std::isfinite (v[0]) && std::isfinite (v[1]) && std::isfinite (v[2]);
        };
        for (int f = 0; f < g_numfaces; ++f)
        {
            const bool apply = pass && reuse[f];
            auto &face = g_dfaces[f];
            auto &fl = facelight[f];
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
            // Filtered global AO uses geometry weights, independent of lamp energy.
            // Retain it even when the RGB samples of this face need retracing.
            if (pass && ao)
            {
                fl.ao = (vec_t *)malloc (sizeof (vec_t) * n);
                hlassume (fl.ao, assume_NoMemory);
            }
            if (apply)
            {
                face.lightofs = -1;
                memset (face.styles, 255, sizeof face.styles);
                fl.numsamples = n;
                if (n)
                {
                    face.styles[0] = 0;
                    fl.samples[0] = (sample_t *)malloc (sizeof (sample_t) * n);
                    hlassume (fl.samples[0], assume_NoMemory);
                }
            }
            for (int j = 0; j < n; ++j)
            {
                sample_t s;
                vec_t a = 0;
                if (!rgb (s.pos) || !rgb (s.light) || !read (s.surface) ||
                    s.surface < 0 || s.surface >= g_numfaces ||
                    (ao && (!read (a) || !std::isfinite (a)))) return false;
                if (apply) fl.samples[0][j] = s;
                if (pass && ao) fl.ao[j] = a;
            }
            for (auto p = g_face_patches[f]; p; p = p->next)
            {
                vec_t count;
                vec3_t total, direct;
                if (!read (count) || !std::isfinite (count) || !rgb (total) || !rgb (direct)) return false;
                if (apply)
                {
                    p->samples = count;
                    memset (p->totalstyle, 255, sizeof p->totalstyle);
                    memset (p->directstyle, 255, sizeof p->directstyle);
                    p->totalstyle[0] = p->directstyle[0] = 0;
                    VectorCopy (total, p->totallight[0]);
                    VectorCopy (direct, p->directlight[0]);
                }
            }
        }
        if (pos != end) return false;
    }
    return true;
}
#endif
