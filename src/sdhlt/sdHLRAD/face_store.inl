    std::vector<uint64_t> energy, masks;
    uint64_t face_key = 0;
    std::string face_path;
    bool face_gpu = false;

    int load_faces (bool gpu)
    {
        if (!g_facecache || g_circus || g_drawsample || g_drawpatch || g_drawedge || g_data->compact_to_style[0] != 0 ||
            (g_ao_enable && !g_ao_all)) return 0;
        face_gpu = gpu;
        face_key = scene;
        add (face_key, UINT64_C(0x4641434500000001));
        add (face_key, gpu);
        add (face_key, g_data->ao_models);
        const auto device = rad::gpu::device_name ();
        face_key = hash (face_key, device.data (), device.size ());
        add (face_key, g_blur);
        add (face_key, g_blurclamp_strength);
        add (face_key, g_bleedfix);
        add (face_key, g_extra);
        add (face_key, g_fastmode);
        add (face_key, g_ambient);
        add (face_key, g_corings);
        add (face_key, g_smoothing_threshold);
        add (face_key, g_smoothing_threshold_2);
        add (face_key, g_ao_enable);
        add (face_key, g_ao_all);
        add (face_key, g_ao_scale);
        add (face_key, g_ao_level);
        add (face_key, g_ao_gain);
        add (face_key, g_ao_opacity);
        add (face_key, g_ao_minweight);
        for (int i = 0; i < g_numtextures; ++i)
        {
            if (g_smoothvalues) add (face_key, g_smoothvalues[i]);
            if (g_translucenttextures) add (face_key, g_translucenttextures[i]);
        }
        for (unsigned i = 0; i < g_num_patches; ++i)
        {
            add (face_key, g_patches[i].baselight);
            add (face_key, g_patches[i].emitmode);
            add (face_key, g_patches[i].emitstyle);
        }
        masks.assign (g_numfaces, 0);
        face_path = std::string (g_source) + ".facecache";
        std::unique_ptr<FILE, decltype (&fclose)> file (fopen (face_path.c_str (), "rb"), fclose);
        if (!file || fseek (file.get (), 0, SEEK_END)) return 0;
        const long len = ftell (file.get ());
        const size_t prefix = (energy.size () + masks.size ()) * sizeof (uint64_t);
        uint64_t header[2];
        if (len < 0 || len > (512 << 20) || size_t (len) < prefix + sizeof header) return 0;
        rewind (file.get ());
        if (fread (header, sizeof header, 1, file.get ()) != 1 || header[0] != face_key) return 0;
        std::vector<byte> data (len - sizeof header);
        if (fread (data.data (), 1, data.size (), file.get ()) != data.size () ||
            hash (face_key, data.data (), data.size ()) != header[1]) return 0;
        uint64_t dirty = 0;
        for (size_t i = 0; i < energy.size (); ++i)
        {
            uint64_t old;
            memcpy (&old, data.data () + i * sizeof old, sizeof old);
            if (old != energy[i]) dirty |= UINT64_C(1) << (i & 63);
        }
        memcpy (masks.data (), data.data () + energy.size () * 8, masks.size () * 8);
        std::vector<byte> reuse (g_numfaces);
        int hits = 0;
        for (int f = 0; f < g_numfaces; ++f)
        {
            reuse[f] = !(dirty & masks[f]);
            hits += reuse[f];
        }
        if (!hits || !RadUnpackFaces (data.data () + prefix, data.data () + data.size (), reuse))
            return 0;
        g_data->cached.swap (reuse);
        // A validated, unchanged full hit already stores this exact payload.
        // Keep publishing if any lamp changed, even if it reached no faces.
        if (hits == g_numfaces && !dirty) face_path.clear ();
        Log ("Face cache: %d/%d faces reused\n", hits, g_numfaces);
        return hits;
    }

public:
    void record_faces (const gpu_chunk &c)
    {
        if (face_path.empty ()) return;
        for (int f = c.base; f < c.base + c.count; ++f)
        {
            if (!g_data->cached.empty () && g_data->cached[f]) continue;
            masks[f] = 0;
            for (size_t j = 0; j < g_data->face_items[f].size (); ++j)
            {
                const auto &r = c.results[g_data->face_first[f] + j];
                masks[f] |= r.pad1 | (uint64_t (r.pad2) << 32);
            }
        }
    }

    void save_faces (bool gpu)
    {
        if (face_path.empty () || gpu != face_gpu) return;
        std::vector<byte> data ((energy.size () + masks.size ()) * 8);
        if (!energy.empty ()) memcpy (data.data (), energy.data (), energy.size () * 8);
        memcpy (data.data () + energy.size () * 8, masks.data (), masks.size () * 8);
        if (!RadPackFaces (data)) { Log ("Face cache bypassed: unsupported face styles\n"); return; }
        const uint64_t header[] = {face_key, hash (face_key, data.data (), data.size ())};
#ifdef _WIN32
        const auto pid = GetCurrentProcessId ();
#else
        const auto pid = getpid ();
#endif
        const auto name = face_path + "." + std::to_string (pid) + ".tmp";
        FILE *file = fopen (name.c_str (), "wbx");
        if (!file) { Warning ("Cannot create face cache"); return; }
        const bool written = fwrite (header, sizeof header, 1, file) == 1 &&
            fwrite (data.data (), 1, data.size (), file) == data.size ();
        if (fclose (file) == 0 && written)
        {
#ifdef _WIN32
            if (MoveFileExA (name.c_str (), face_path.c_str (), MOVEFILE_REPLACE_EXISTING)) return;
#else
            if (!std::rename (name.c_str (), face_path.c_str ())) return;
#endif
        }
        std::remove (name.c_str ());
        Warning ("Cannot publish face cache");
    }
