// Exact cache of the BSP stage, keyed on all hull files, CSG's BSP, effective
// arguments and optional void-entity rules. A hit still runs CSG, VIS and RAD.
namespace
{
constexpr uint64_t bsp_stage_seed = UINT64_C(14695981039346656037);
constexpr size_t bsp_stage_limit = 32u << 20;
constexpr const char* bsp_stage_inputs[] = {
    ".bsp", ".p0", ".p1", ".p2", ".p3", ".b0", ".b1", ".b2", ".b3", ".hsz", ".pln"
};
constexpr const char* bsp_stage_outputs[] = {".prt", ".ext", ".bsp"};

void BspStageHash(uint64_t &key, const void* bytes, size_t count)
{
    const auto* p = static_cast<const byte*>(bytes);
    while (count--)
        key = (key ^ *p++) * UINT64_C(1099511628211);
}

bool BspStageHashFile(uint64_t& key, const std::string& path, bool optional)
{
    FILE* file = fopen(path.c_str(), "rb");
    if (!file)
    {
        const byte missing = 0;
        BspStageHash(key, &missing, 1);
        return optional && errno == ENOENT;
    }
    const byte present = 1;
    BspStageHash(key, &present, 1);
    size_t length = 0, n;
    byte buffer[32768];
    while ((n = fread(buffer, 1, sizeof buffer, file)) > 0)
    {
        BspStageHash(key, buffer, n);
        length += n;
    }
    const bool ok = !ferror(file);
    fclose(file);
    BspStageHash(key, &length, sizeof length);
    return ok;
}

bool BspStageInputKey(const std::string& base, const char* system_void,
    const char* map_void, int argc, char** argv, uint64_t& key)
{
    static constexpr char schema[] = "resdhlt-bsp-stage1:" SDHLT_VERSIONSTRING ":" __DATE__;
    BspStageHash(key, schema, sizeof schema);
    for (int i = 1; i < argc; ++i)
        BspStageHash(key, argv[i], strlen(argv[i]) + 1);
    const char* legacy = getenv("SDHLT_BSP_LEGACY_MERGE");
    if (legacy)
        BspStageHash(key, legacy, strlen(legacy) + 1);
    for (const auto* suffix: bsp_stage_inputs)
        if (!BspStageHashFile(key, base + suffix, false))
            return false;
    return BspStageHashFile(key, system_void, true) && BspStageHashFile(key, map_void, true);
}

std::string BspStageTemp(const std::string& path)
{
#ifdef SYSTEM_WIN32
    return path + "." + std::to_string(GetCurrentProcessId()) + ".bstmp";
#else
    return path + "." + std::to_string(getpid()) + ".bstmp";
#endif
}

bool BspStageReplace(const std::string& temp, const std::string& path)
{
#ifdef SYSTEM_WIN32
    return MoveFileExA(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
    return rename(temp.c_str(), path.c_str()) == 0;
#endif
}

bool BspStageWrite(const std::string& path, const void* header, size_t header_size,
    const byte* data, size_t data_size)
{
    const auto temp = BspStageTemp(path);
    FILE* file = fopen(temp.c_str(), "wbx");
    if (!file)
        return false;
    bool ok = (!header_size || fwrite(header, 1, header_size, file) == header_size) &&
        fwrite(data, 1, data_size, file) == data_size;
    ok = fclose(file) == 0 && ok;
    if (ok)
        ok = BspStageReplace(temp, path);
    if (!ok)
        std::remove(temp.c_str());
    return ok;
}

bool RestoreBspStage(const std::string& base, uint64_t key)
{
    FILE* file = fopen((base + ".bspstagecache").c_str(), "rb");
    if (!file)
        return false;
    // Key, checksum, and lengths in output order. Limit allocations before
    // applying anything; restore the original CSG BSP last and atomically.
    uint64_t header[5];
    bool ok = fread(header, sizeof header, 1, file) == 1 && header[0] == key;
    size_t total = 0;
    if (ok)
        for (int i = 2; i < 5; ++i)
        {
            if (!header[i] || header[i] > bsp_stage_limit - total)
            {
                ok = false;
                break;
            }
            total += static_cast<size_t>(header[i]);
        }
    std::vector<byte> data;
    if (ok)
    {
        data.resize(total);
        ok = fread(data.data(), 1, total, file) == total && fgetc(file) == EOF && !ferror(file);
    }
    fclose(file);
    if (!ok)
        return false;
    uint64_t checksum = bsp_stage_seed;
    BspStageHash(checksum, header + 2, sizeof(header) - 2 * sizeof(header[0]));
    BspStageHash(checksum, data.data(), total);
    if (checksum != header[1])
        return false;

    size_t offset = 0;
    for (int i = 0; i < 3; ++i)
    {
        const auto end = offset + static_cast<size_t>(header[i + 2]);
        if (!BspStageWrite(base + bsp_stage_outputs[i], nullptr, 0, data.data() + offset, end - offset))
            return false;
        offset = end;
    }
    // Match ProcessFile's cleanup after a successful build.
    for (size_t i = 1; i < sizeof bsp_stage_inputs / sizeof bsp_stage_inputs[0]; ++i)
        std::remove((base + bsp_stage_inputs[i]).c_str());
    std::remove((base + ".pts").c_str());
    std::remove((base + ".lin").c_str());
    Log("BSP cache: reused geometry, portals and extents (%zu bytes)\n", total);
    return true;
}

void SaveBspStage(const std::string& base, uint64_t key)
{
    if (q_exists((base + ".pts").c_str()) || q_exists((base + ".lin").c_str()))
        return;
    std::vector<byte> data;
    uint64_t header[5] = {key, 0};
    for (int i = 0; i < 3; ++i)
    {
        FILE* file = fopen((base + bsp_stage_outputs[i]).c_str(), "rb");
        if (!file)
            return;
        const int length = q_filelength(file);
        const size_t offset = data.size();
        bool ok = length > 0 && static_cast<size_t>(length) <= bsp_stage_limit - offset;
        if (ok)
        {
            data.resize(offset + length);
            ok = fread(data.data() + offset, 1, length, file) == static_cast<size_t>(length);
        }
        fclose(file);
        if (!ok)
            return;
        header[i + 2] = length;
    }
    // The optional snapshot must not crowd out the remaining VIS/RAD writes.
    const std::filesystem::path path(base);
    const auto dir = path.has_parent_path() ? path.parent_path() : std::filesystem::path(".");
    std::error_code ec;
    const auto disk = std::filesystem::space(dir, ec);
    if (ec || disk.available < (UINT64_C(160) << 20) + data.size() * 2)
        return;
    header[1] = bsp_stage_seed;
    BspStageHash(header[1], header + 2, sizeof(header) - 2 * sizeof(header[0]));
    BspStageHash(header[1], data.data(), data.size());
    BspStageWrite(base + ".bspstagecache", header, sizeof header, data.data(), data.size());
}
}
