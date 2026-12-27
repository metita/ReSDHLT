    std::vector<uint64_t> energy, masks;
    uint64_t face_key = 0;
    std::string face_path;
    bool face_gpu = false;

    struct FaceCacheReader
    {
        FILE *file;
        uint64_t checksum, expected;
        size_t remaining;
        byte block[64u << 10];
        size_t next = 0, end = 0;

        bool take (void *out, size_t n)
        {
            auto *dest = static_cast<byte *> (out);
            while (n)
            {
                if (next == end)
                {
                    end = (std::min) (remaining, sizeof block);
                    if (!end || fread (block, 1, end, file) != end)
                        return false;
                    checksum = DirectCache::hash (checksum, block, end);
                    remaining -= end;
                    next = 0;
                }
                const size_t count = (std::min) (n, end - next);
                memcpy (dest, block + next, count);
                next += count;
                dest += count;
                n -= count;
            }
            return true;
        }

        static bool read (void *reader, void *out, size_t n)
        {
            return static_cast<FaceCacheReader *> (reader)->take (out, n);
        }

        static bool verify (void *reader)
        {
            const auto &self = *static_cast<const FaceCacheReader *> (reader);
            return self.next == self.end && !self.remaining && self.checksum == self.expected &&
                fgetc (self.file) == EOF && !ferror (self.file);
        }
    };

    int load_faces (bool gpu)
    {
        if (!g_facecache || g_circus || g_drawsample || g_drawpatch || g_drawedge || g_data->compact_to_style[0] != 0 ||
            (g_ao_enable && !g_ao_all)) return 0;
        face_gpu = gpu;
        face_key = scene;
        add (face_key, UINT64_C(0x4641434500000001));
        add (face_key, gpu);
        add (face_key, g_data->ao_models);
        if (g_ao_enable && g_ao_all)
            add (face_key, rad::gpu::ao_parallel_rays (g_numskynormals[g_ao_level]));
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
        FaceCacheReader reader{file.get (), face_key, header[1], size_t (len) - sizeof header};
        uint64_t dirty = 0;
        for (size_t i = 0; i < energy.size (); ++i)
        {
            uint64_t old;
            if (!reader.take (&old, sizeof old)) return 0;
            if (old != energy[i]) dirty |= UINT64_C(1) << (i & 63);
        }
        if (!reader.take (masks.data (), masks.size () * sizeof (uint64_t))) return 0;
        std::vector<byte> reuse (g_numfaces);
        int hits = 0;
        for (int f = 0; f < g_numfaces; ++f)
        {
            reuse[f] = !(dirty & masks[f]);
            hits += reuse[f];
        }
        if (!hits || !RadUnpackFaces (&reader, FaceCacheReader::read, FaceCacheReader::verify, reuse))
            return 0;
        g_data->cached.swap (reuse);
        Log ("Face cache: %d/%d faces reused\n", hits, g_numfaces);
        if (g_profile)
            Log ("  Face cache: read %zu payload bytes using %zu input scratch bytes\n",
                 size_t (len) - sizeof header, sizeof reader.block);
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

    static constexpr size_t FaceCachePayloadLimit = (512u << 20) - 2 * sizeof (uint64_t);

    // Stage one bounded block instead of duplicating the complete lighting
    // cache in RAM. Keep the exact record order and incremental FNV checksum,
    // so 1.0.1 readers can read this format and the old cache stays usable.
    struct FaceCacheWriter
    {
        FILE *file;
        uint64_t checksum;
        byte block[64u << 10];
        size_t used = 0;
        size_t size = 0;
        bool oversized = false;
        bool failed = false;

        bool flush ()
        {
            if (!used) return true;
            if (fwrite (block, 1, used, file) != used)
            {
                failed = true;
                return false;
            }
            checksum = DirectCache::hash (checksum, block, used);
            used = 0;
            return true;
        }

        bool append (const void *src, size_t n)
        {
            if (n > FaceCachePayloadLimit - size)
            {
                oversized = true;
                return false;
            }
            size += n;
            auto *data = static_cast<const byte *> (src);
            while (n)
            {
                if (used == sizeof block && !flush ()) return false;
                const size_t count = (std::min) (n, sizeof block - used);
                memcpy (block + used, data, count);
                used += count;
                data += count;
                n -= count;
            }
            return true;
        }

        static bool write (void *writer, const void *src, size_t n)
        {
            return static_cast<FaceCacheWriter *> (writer)->append (src, n);
        }
    };

    void save_faces (bool gpu)
    {
        if (face_path.empty () || gpu != face_gpu) return;
        size_t expected = (energy.size () + masks.size ()) * sizeof (uint64_t);
        if (expected > FaceCachePayloadLimit || !RadFaceCacheFits (expected, FaceCachePayloadLimit))
        {
            Log ("Face cache bypassed: unsupported styles or payload size\n");
            return;
        }
        if (!RadSpaceForFaceCache(expected + sizeof(uint64_t) * 2))
        {
            Log("Face cache: skipped write to reserve space for the BSP\n");
            return;
        }
#ifdef _WIN32
        const auto pid = GetCurrentProcessId ();
#else
        const auto pid = getpid ();
#endif
        const auto name = face_path + "." + std::to_string (pid) + ".tmp";
        FILE *file = fopen (name.c_str (), "wbx");
        if (!file) { Warning ("Cannot create face cache"); return; }
        uint64_t header[] = {face_key, 0};
        FaceCacheWriter writer{file, face_key};
        const bool started = fwrite (header, sizeof header, 1, file) == 1;
        const bool packed = started &&
            writer.append (energy.data (), energy.size () * sizeof (uint64_t)) &&
            writer.append (masks.data (), masks.size () * sizeof (uint64_t)) &&
            RadPackFaces (&writer, FaceCacheWriter::write);
        bool written = false;
        if (packed && writer.size == expected && writer.flush ())
        {
            header[1] = writer.checksum;
            written = fseek (file, 0, SEEK_SET) == 0 &&
                fwrite (header, sizeof header, 1, file) == 1;
        }
        if (fclose (file) == 0 && written)
        {
#ifdef _WIN32
            const bool published = MoveFileExA (name.c_str (), face_path.c_str (), MOVEFILE_REPLACE_EXISTING);
#else
            const bool published = std::rename (name.c_str (), face_path.c_str ()) == 0;
#endif
            if (published)
            {
                if (g_profile)
                    Log ("  Face cache: streamed %zu payload bytes using %zu scratch bytes\n",
                         writer.size, sizeof writer.block);
                return;
            }
        }
        std::remove (name.c_str ());
        if (writer.oversized)
            Log ("Face cache bypassed: payload exceeds size limit\n");
        else if (started && !packed && !writer.failed)
            Log ("Face cache bypassed: unsupported face styles\n");
        else
            Warning ("Cannot publish face cache");
    }
