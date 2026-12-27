// Single-style direct light after near-emitter and unsupported-ray resolution.
// The dispatch thread owns the reader. The finish thread owns the writer.
// No file-supplied sizes, offsets or indices are used to address memory.
class DirectCache
{
    struct Sample
    {
        float rgb[3];
        uint32_t touched, low, high;
    };
    static_assert (sizeof (Sample) == 24, "direct cache sample layout");
    FILE *input = nullptr, *output = nullptr;
    std::string path, tmp;
    uint64_t scene = UINT64_C(0x5241444c43000001);
    uint64_t changed = 0;
    size_t reused = 0, total = 0;
    bool writable = false;

    static uint64_t hash (uint64_t h, const void *data, size_t n)
    {
        const byte *b = static_cast<const byte *> (data);
        while (n--) h = (h ^ *b++) * UINT64_C(1099511628211);
        return h;
    }
    template<class T> static void add (uint64_t &h, const T &v)
    {
        h = hash (h, &v, sizeof v);
    }
    template<class T> void table (const std::vector<T> &v)
    {
        add (scene, v.size ());
        scene = hash (scene, v.data (), v.size () * sizeof (T));
    }
    void invalidate ()
    {
        if (input) fclose (input);
        input = nullptr;
    }
    #include "face_store.inl"
    void begin (const rad::gpu::gather_scene &s, bool gpu)
    {
        if (!g_lightcache && !g_facecache) return;
        if (!g_incremental || g_data->compact_to_style.size () != 1 || g_extraadapt > 0 || g_drawnudge)
        {
            Log ("Direct cache bypassed: requires -incremental, one style and fixed sampling\n");
            return;
        }
        add (scene, RadSceneFingerprint ());
        // A GPU gather can run with CPU-only transfers.
        const auto device = rad::gpu::device_name ();
        scene = hash (scene, device.c_str (), device.size () + 1);
        add (scene, g_data->compact_to_style[0]);
        add (scene, s.pcf);
        add (scene, s.parallel_lights);
        add (scene, s.sky_step_match);
        add (scene, s.sky_lighting_fix);
        add (scene, s.light_skip);
        add (scene, s.indirect_sun);
        add (scene, s.num_sky_normals);
        add (scene, s.studio_box_ofs);
        add (scene, g_adaptive_shadows);
        const char *fp = std::getenv ("SDHLT_GPU_FP64_NORMALIZE");
        add (scene, bool (fp && *fp && *fp != '0'));
        table (s.tnodes);
        table (s.lightleafs);
        table (s.sun_normals);
        table (s.sky_normals);
        table (s.face_gap);
        // Any edit except point/spot energy invalidates the whole scene.
        // The adaptive shadow budget can couple lights, so include energy
        // in the scene key for that opt-in path as well.
        energy.assign (s.lights.size (), 0);
        for (size_t i = 0; i < s.lights.size (); ++i)
        {
            auto light = s.lights[i];
            const directlight_t &cpu = *g_flatlights[i];
            if (!g_adaptive_shadows && !cpu.topatch && (light.type == emit_point || light.type == emit_spotlight))
            {
                add (energy[i], cpu.intensity);
                memset (light.intensity, 0, sizeof light.intensity);
            }
            else add (scene, cpu.intensity);
            add (scene, light);
        }
        if (load_faces (gpu) || !g_lightcache) return;
        const size_t bytes = energy.size () * sizeof (uint64_t);
        const uint64_t header[] = {scene, hash (scene, energy.data (), bytes)};
        path = std::string (g_source) + ".lightcache";
        input = fopen (path.c_str (), "rb");
        if (input)
        {
            uint64_t prev[2];
            std::vector<uint64_t> old (energy.size ());
            if (fread (prev, sizeof prev, 1, input) != 1 || prev[0] != scene ||
                fread (old.data (), 1, bytes, input) != bytes || hash (scene, old.data (), bytes) != prev[1])
                invalidate ();
            else
                for (size_t i = 0; i < old.size (); ++i)
                    if (old[i] != energy[i]) changed |= UINT64_C(1) << (i & 63);
        }
#ifdef _WIN32
        const auto pid = GetCurrentProcessId ();
#else
        const auto pid = getpid ();
#endif
        tmp = path + "." + std::to_string (pid) + ".tmp";
        output = fopen (tmp.c_str (), "wbx");
        writable = output && fwrite (header, sizeof header, 1, output) == 1 &&
            fwrite (energy.data (), 1, bytes, output) == bytes;
    }

    bool restore (gpu_chunk &c)
    {
        if (path.empty ()) return false;
        const size_t n = c.items.size ();
        total += n;
        // Thread scheduling changes PVS row numbers. Hash their contents.
        std::vector<uint64_t> rows;
        for (const auto &row : c.pvs_rows)
            rows.push_back (hash (scene, row.data (), row.size ()));
        uint64_t key = scene;
        add (key, c.base);
        add (key, c.count);
        add (key, n);
        for (size_t i = 0; i < n; ++i)
        {
            auto item = c.items[i];
            add (key, rows[item.pvs_row]);
            item.pvs_row = 0;
            add (key, item);
            add (key, c.item_miptex[i]);
        }
        c.direct_key = key;
        if (!input) return false;
        uint64_t rec[2];
        std::vector<Sample> samples (n);
        if (fread (rec, sizeof rec, 1, input) != 1 || rec[0] != key ||
            fread (samples.data (), sizeof (Sample), n, input) != n ||
            hash (key, samples.data (), n * sizeof (Sample)) != rec[1])
        {
            invalidate ();
            return false;
        }
        for (size_t i = 0; i < n; ++i)
        {
            const auto &s = samples[i];
            // Modulo-64 collisions only cause extra work. Never subtract old
            // contributions: replay every affected sample in original order.
            const uint64_t mask = s.low | (uint64_t (s.high) << 32);
            if ((changed & mask) || s.touched > 1 ||
                !std::isfinite (s.rgb[0]) || !std::isfinite (s.rgb[1]) || !std::isfinite (s.rgb[2]))
            {
                c.dirty.push_back ((uint32_t)i);
                continue;
            }
            auto &r = c.results[i];
            memcpy (r.adds, s.rgb, sizeof s.rgb);
            r.touched = s.touched;
            r.pad0 = 0;
            r.pad1 = s.low;
            r.pad2 = s.high;
        }
        reused += n - c.dirty.size ();
        return c.dirty.empty ();
    }

    void save (const gpu_chunk &c)
    {
        if (!writable || c.items.empty ()) return;
        std::vector<Sample> samples (c.items.size ());
        for (size_t i = 0; i < samples.size (); ++i)
        {
            auto &s = samples[i];
            const auto &r = c.results[i];
            memcpy (s.rgb, r.adds, sizeof s.rgb);
            s.touched = r.touched;
            s.low = r.pad1;
            s.high = r.pad2;
        }
        const size_t bytes = samples.size () * sizeof (Sample);
        const uint64_t rec[] = {c.direct_key, hash (c.direct_key, samples.data (), bytes)};
        writable = fwrite (rec, sizeof rec, 1, output) == 1 &&
            fwrite (samples.data (), 1, bytes, output) == bytes;
    }

    void finish (bool ok)
    {
        if (path.empty ()) return;
        invalidate ();
        Log ("Direct cache: %zu/%zu samples reused, %zu retraced\n", reused, total, total - reused);
        if (!output) { Warning ("Cannot write direct lighting cache"); return; }
        const bool publish = fclose (output) == 0 && writable && ok && (changed || reused != total);
        output = nullptr;
        if (publish)
        {
#ifdef _WIN32
            if (MoveFileExA (tmp.c_str (), path.c_str (), MOVEFILE_REPLACE_EXISTING)) return;
#else
            if (std::rename (tmp.c_str (), path.c_str ()) == 0) return;
#endif
            Warning ("Cannot replace direct lighting cache");
        }
        std::remove (tmp.c_str ());
    }
    ~DirectCache () { if (input || output) finish (false); }
};
