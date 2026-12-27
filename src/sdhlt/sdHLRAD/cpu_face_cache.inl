// CPU direct-light state, independent of the GPU cache and transfer cache.
// Record potential PVS dependencies, not merely the lights that contributed:
// an intensity edit can turn a previously culled light into a contributor.
namespace
{
    constexpr uint64_t face_hash_seed = UINT64_C(14695981039346656037);
    constexpr size_t cache_limit = 512u << 20;
    uint64_t cpu_cache_args = face_hash_seed;
    struct CpuFaceMask
    {
        uint64_t words[4] = {};
        void add(unsigned slot)
        {
            if (slot)
            {
                const unsigned i = (slot - 1) & 255u;
                words[i >> 6] |= UINT64_C(1) << (i & 63u);
            }
        }
        void merge(const CpuFaceMask &other)
        {
            for (unsigned i = 0; i < 4; ++i)
                words[i] |= other.words[i];
        }
        bool intersects(const CpuFaceMask &other) const
        {
            for (unsigned i = 0; i < 4; ++i)
                if (words[i] & other.words[i])
                    return true;
            return false;
        }
    };
    static_assert(sizeof(CpuFaceMask) == 32, "CPU face dependency layout");
    std::vector<CpuFaceMask> cpu_face_masks;
    std::vector<uint64_t> cpu_light_energy;
    uint64_t cpu_cache_epoch = 0;
    std::vector<byte> cpu_face_reuse;
    uint64_t cpu_cache_scene;
    int cpu_cache_hits;
    std::string cpu_cache_path;
    thread_local CpuFaceMask *cpu_face_dependency = nullptr;

    void FaceHashBytes(uint64_t &h, const void *data, size_t n)
    {
        const byte *b = static_cast<const byte *>(data);
        while (n--)
            h = (h ^ *b++) * UINT64_C(1099511628211);
    }

    template<typename T> void FaceHash(uint64_t &h, const T &item)
    {
        FaceHashBytes(h, &item, sizeof item);
    }

    struct CpuFaceDependency
    {
        explicit CpuFaceDependency(int f)
        {
            if (!cpu_face_masks.empty())
                cpu_face_dependency = &cpu_face_masks[f];
        }
        ~CpuFaceDependency() { cpu_face_dependency = nullptr; }
    };

    struct CpuFaceReader
    {
        FILE *file;
        uint64_t hash = face_hash_seed, expected;
        size_t remain, cursor = 0, count = 0;
        byte block[64u << 10];

        bool read(void *out, size_t n)
        {
            auto *dest = static_cast<byte *>(out);
            while (n)
            {
                if (cursor == count)
                {
                    count = (std::min)(remain, sizeof block);
                    if (!count || fread(block, 1, count, file) != count)
                        return false;
                    FaceHashBytes(hash, block, count);
                    remain -= count;
                    cursor = 0;
                }
                const size_t take = (std::min)(n, count - cursor);
                memcpy(dest, block + cursor, take);
                cursor += take;
                dest += take;
                n -= take;
            }
            return true;
        }
        static bool bytes(void *reader, void *out, size_t n)
        {
            return static_cast<CpuFaceReader *>(reader)->read(out, n);
        }
        static bool verified(void *reader)
        {
            const auto &r = *static_cast<CpuFaceReader *>(reader);
            return !r.remain && r.cursor == r.count && r.hash == r.expected
                && fgetc(r.file) == EOF && !ferror(r.file);
        }
    };

    struct CpuFaceWriter
    {
        FILE *file;
        uint64_t hash = face_hash_seed;
        size_t count = 0, size = 0;
        byte block[64u << 10];

        bool flush()
        {
            if (count && fwrite(block, 1, count, file) != count)
                return false;
            FaceHashBytes(hash, block, count);
            count = 0;
            return true;
        }
        static bool bytes(void *writer, const void *in, size_t n)
        {
            auto &w = *static_cast<CpuFaceWriter *>(writer);
            if (n > cache_limit - w.size)
                return false;
            w.size += n;
            const byte *src = static_cast<const byte *>(in);
            while (n)
            {
                const size_t into = (std::min)(n, sizeof w.block - w.count);
                memcpy(w.block + w.count, src, into);
                w.count += into;
                src += into;
                n -= into;
                if (w.count == sizeof w.block && !w.flush())
                    return false;
            }
            return true;
        }
    };

    bool CanUseCpuFaceCache()
    {
        if (!g_incremental || !g_facecache || g_extraadapt > 0 || g_adaptive_shadows ||
            g_circus || g_drawsample || g_drawpatch || g_drawedge || g_drawnudge ||
            (g_ao_enable && !g_ao_all))
            return false;
        for (unsigned i = 0; i < g_opaque_face_count; ++i)
            if (g_opaque_face_list[i].style != -1)
                return false;
        for (int leaf = 0; leaf <= g_dmodels[0].visleafs; ++leaf)
            for (auto *l = directlights[leaf]; l; l = l->next)
                if (l->style != 0)
                    return false;
        return g_numfaces > 0;
    }
}

static bool CpuFaceHasSavedAo(int face)
{
    // The verified cache also carries geometry-only AO for dirty RGB faces.
    return !cpu_face_reuse.empty() && !cpu_face_reuse[face] && facelight[face].ao;
}

void RadCpuFaceCacheArguments(int argc, char **argv)
{
    if (!g_incremental || !g_facecache)
        return;
    for (int i = 1; i < argc; ++i)
    {
        // These settings run after the saved face/patch state. A changed
        // bounce count still reruns all transfers and bounces as usual.
        if ((!strcasecmp(argv[i], "-gamma") || !strcasecmp(argv[i], "-scale") ||
             !strcasecmp(argv[i], "-bounce") || !strcasecmp(argv[i], "-gpuduty") ||
             ColorGrade::isOption(argv[i])) && i + 1 < argc)
        {
            ++i;
            continue;
        }
        FaceHashBytes(cpu_cache_args, argv[i], strlen(argv[i]) + 1);
    }
}

int RadCpuFaceCacheBegin()
{
    if (!CanUseCpuFaceCache())
        return 0;

    extern uint64_t RadSceneFingerprint();
    cpu_cache_scene = RadSceneFingerprint();
    auto &scene = cpu_cache_scene;
    // This is a native, tool-build-specific cache, not an interchange file.
    FaceHash(scene, "RSCPUFACE2");
    FaceHash(scene, __DATE__ " " __TIME__);
    FaceHash(scene, sizeof(vec_t));
#ifdef __AVX2__
    FaceHash(scene, true);
#else
    FaceHash(scene, false);
#endif
    FaceHash(scene, cpu_cache_args);
#ifdef SDHLT_GPU
    if (GpuHybridAOMode ())
    {
        FaceHash(scene, "Vulkan AO");
        FaceHash(scene, GpuHybridAOMode ());
        const char *device = GpuDeviceDescription ();
        FaceHashBytes(scene, device, strlen(device) + 1);
    }
#endif
    FaceHash(scene, g_extra);
    FaceHash(scene, g_fastmode);
    FaceHash(scene, g_ao_enable);
    FaceHash(scene, g_ao_all);
    FaceHash(scene, g_ao_level);
    FaceHash(scene, g_ao_scale);
    FaceHash(scene, g_ao_gain);
    FaceHash(scene, g_ao_opacity);
    FaceHash(scene, g_ao_minweight);
    FaceHash(scene, g_pcf);
    FaceHash(scene, g_softsky);
    FaceHash(scene, g_skylevel);
    FaceHash(scene, g_sky_lighting_fix);
    FaceHash(scene, g_lightskip);
    FaceHash(scene, g_indirect_sun);
    FaceHash(scene, g_ambient);
    FaceHash(scene, g_blur);
    FaceHash(scene, g_blurclamp_strength);
    FaceHash(scene, g_bleedfix);
    FaceHash(scene, g_corings);
    FaceHash(scene, g_smoothing_threshold);
    FaceHash(scene, g_smoothing_threshold_2);
    for (int t = 0; t < g_numtextures; ++t)
    {
        if (g_smoothvalues) FaceHash(scene, g_smoothvalues[t]);
        if (g_translucenttextures) FaceHash(scene, g_translucenttextures[t]);
    }
    for (unsigned i = 0; i < g_num_patches; ++i)
    {
        const auto &p = g_patches[i];
        FaceHash(scene, p.baselight);
        FaceHash(scene, p.emitstyle);
        FaceHash(scene, p.emitmode);
    }
    for (int leaf = 0; leaf <= g_dmodels[0].visleafs; ++leaf)
    {
        FaceHash(scene, leaf);
        for (auto *l = directlights[leaf]; l; l = l->next)
        {
            FaceHash(scene, l->type);
            FaceHash(scene, l->origin);
            FaceHash(scene, l->normal);
            FaceHash(scene, l->stopdot);
            FaceHash(scene, l->stopdot2);
            FaceHash(scene, l->fade);
            FaceHash(scene, l->topatch);
            FaceHash(scene, l->patch_area);
            FaceHash(scene, l->patch_emitter_range);
            FaceHash(scene, l->texlightgap);
            if (l->type == emit_surface && l->patch)
                FaceHash(scene, l->patch - g_patches);
            FaceHash(scene, l->diffuse_intensity);
            FaceHash(scene, l->diffuse_intensity2);
            FaceHash(scene, l->sunspreadangle);
            FaceHash(scene, l->numsunnormals);
            if (l->numsunnormals)
            {
                FaceHashBytes(scene, l->sunnormals, l->numsunnormals * sizeof(l->sunnormals[0]));
                FaceHashBytes(scene, l->sunnormalweights, l->numsunnormals * sizeof(l->sunnormalweights[0]));
            }
            if ((l->type == emit_point || l->type == emit_spotlight) && !l->topatch)
            {
                l->cpu_cache_slot = static_cast<unsigned>(cpu_light_energy.size() + 1);
                uint64_t energy = face_hash_seed;
                FaceHash(energy, l->intensity);
                cpu_light_energy.push_back(energy);
            }
            else
            {
                l->cpu_cache_slot = 0;
                FaceHash(scene, l->intensity);
            }
        }
    }
    FaceHash(scene, cpu_light_energy.size());
    cpu_face_masks.assign(g_numfaces, CpuFaceMask{});
    ++cpu_cache_epoch;
    cpu_cache_path = std::string(g_source) + ".cpufacecache";
    std::unique_ptr<FILE, decltype(&fclose)> file(fopen(cpu_cache_path.c_str(), "rb"), fclose);
    if (!file || fseek(file.get(), 0, SEEK_END))
        return 0;
    const long size = ftell(file.get());
    uint64_t header[2];
    const size_t prefix = cpu_face_masks.size() * sizeof(CpuFaceMask)
        + cpu_light_energy.size() * sizeof(uint64_t);
    if (size < 0 || static_cast<size_t>(size) > cache_limit ||
        static_cast<size_t>(size) < sizeof header + prefix)
        return 0;

    rewind(file.get());
    if (fread(header, sizeof header, 1, file.get()) != 1 || header[0] != scene)
        return 0;
    CpuFaceReader reader{file.get(), face_hash_seed, header[1], static_cast<size_t>(size) - sizeof header};
    CpuFaceMask changed;
    for (size_t i = 0; i < cpu_light_energy.size(); ++i)
    {
        uint64_t previous;
        if (!reader.read(&previous, sizeof previous))
            return 0;
        if (previous != cpu_light_energy[i])
            changed.add(static_cast<unsigned>(i + 1));
    }
    std::vector<CpuFaceMask> masks(g_numfaces);
    if (!reader.read(masks.data(), masks.size() * sizeof(CpuFaceMask)))
        return 0;
    std::vector<byte> reuse(g_numfaces);
    int hits = 0;
    for (int f = 0; f < g_numfaces; ++f)
    {
        reuse[f] = !changed.intersects(masks[f]);
        hits += reuse[f];
    }
    if (!hits || !RadUnpackFaces(&reader, CpuFaceReader::bytes, CpuFaceReader::verified, reuse))
        return 0;
    Log("CPU face cache: %d/%d faces reused\n", hits, g_numfaces);
    for (int f = 0; f < g_numfaces; ++f)
        if (!reuse[f])
            masks[f] = CpuFaceMask{};
    cpu_face_masks.swap(masks);
    cpu_face_reuse.swap(reuse);
    cpu_cache_hits = hits;
    return hits;
}

void RadCpuFaceCacheEnd(bool cacheable)
{
    if (cpu_cache_path.empty())
        return;
    if (cacheable && cpu_cache_hits < g_numfaces)
    {
        size_t expected = sizeof(uint64_t) * (2 + cpu_light_energy.size())
            + sizeof(CpuFaceMask) * cpu_face_masks.size();
        const bool cache_fits = expected <= cache_limit && RadFaceCacheFits(expected, cache_limit);
        if (cache_fits && !RadSpaceForFaceCache(expected))
            Log("CPU face cache: skipped write to reserve space for the BSP\n");
        else if (cache_fits)
        {
            const std::string tmp = cpu_cache_path + "." +
                std::to_string(RadCpuCacheProcessId()) + ".tmp";
            FILE *file = fopen(tmp.c_str(), "wbx");
            if (file)
            {
                uint64_t header[2] = {cpu_cache_scene, 0};
                CpuFaceWriter writer{file};
                bool ok = fwrite(header, sizeof header, 1, file) == 1 &&
                    CpuFaceWriter::bytes(&writer, cpu_light_energy.data(), cpu_light_energy.size() * sizeof(uint64_t)) &&
                    CpuFaceWriter::bytes(&writer, cpu_face_masks.data(), cpu_face_masks.size() * sizeof(CpuFaceMask)) &&
                    RadPackFaces(&writer, CpuFaceWriter::bytes) && writer.flush();
                if (ok)
                {
                    header[1] = writer.hash;
                    ok = fseek(file, 0, SEEK_SET) == 0 && fwrite(header, sizeof header, 1, file) == 1
                        && fflush(file) == 0;
                }
                ok = (fclose(file) == 0) && ok;
                if (ok)
                    ok = RadPublishCpuCacheFile(tmp.c_str(), cpu_cache_path.c_str());
                if (!ok)
                    std::remove(tmp.c_str());
                else
                    Log("CPU face cache: wrote %zu bytes\n", writer.size + sizeof header);
            }
        }
    }
    cpu_cache_path.clear();
    cpu_face_masks.clear();
    cpu_face_reuse.clear();
    cpu_light_energy.clear();
    cpu_cache_hits = 0;
}
