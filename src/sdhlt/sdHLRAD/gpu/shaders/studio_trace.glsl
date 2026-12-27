// Shared studio/opaque geometry trace. The caller provides faceGap[] and studioBoxOfs.
bool segHitsAABB(float sx, float sy, float sz, float ex, float ey, float ez, uint base)
{
    float minX = faceGap[base + 0u];
    float minY = faceGap[base + 1u];
    float minZ = faceGap[base + 2u];
    float maxX = faceGap[base + 3u];
    float maxY = faceGap[base + 4u];
    float maxZ = faceGap[base + 5u];

    float tmin = 0.0;
    float tmax = 1.0;

    float dx = ex - sx;
    if (abs(dx) < 1e-8)
    {
        if (sx < minX || sx > maxX) return false;
    }
    else
    {
        float inv = 1.0 / dx;
        float t0 = (minX - sx) * inv;
        float t1 = (maxX - sx) * inv;
        tmin = max(tmin, min(t0, t1));
        tmax = min(tmax, max(t0, t1));
        if (tmin > tmax) return false;
    }

    float dy = ey - sy;
    if (abs(dy) < 1e-8)
    {
        if (sy < minY || sy > maxY) return false;
    }
    else
    {
        float inv = 1.0 / dy;
        float t0 = (minY - sy) * inv;
        float t1 = (maxY - sy) * inv;
        tmin = max(tmin, min(t0, t1));
        tmax = min(tmax, max(t0, t1));
        if (tmin > tmax) return false;
    }

    float dz = ez - sz;
    if (abs(dz) < 1e-8)
    {
        if (sz < minZ || sz > maxZ) return false;
    }
    else
    {
        float inv = 1.0 / dz;
        float t0 = (minZ - sz) * inv;
        float t1 = (maxZ - sz) * inv;
        tmin = max(tmin, min(t0, t1));
        tmax = min(tmax, max(t0, t1));
        if (tmin > tmax) return false;
    }
    return true;
}

const float STUDIO_BARY_EPSILON = 0.01;
const float STUDIO_COPLANAR_EPSILON = 0.25;
const float STUDIO_NEAR_SHADOW_EPSILON = 1.5;

// Returns: 0 = clear, 1 = hit opaque studio triangle, -1 = unsupported geometry or traversal overflow (CPU fallback)
int traceStudio(float sx, float sy, float sz, float ex, float ey, float ez)
{
    if (studioBoxOfs == 0u)
        return 0;
    // Global union AABB early-out (at studioBoxOfs + 3)
    if (!segHitsAABB(sx, sy, sz, ex, ey, ez, studioBoxOfs + 3u))
        return 0;

    float dx = ex - sx;
    float dy = ey - sy;
    float dz = ez - sz;
    float traceDist = sqrt(dx * dx + dy * dy + dz * dz);
    if (traceDist <= STUDIO_NEAR_SHADOW_EPSILON)
        return 0;
    float invDist = 1.0 / traceDist;
    float rdx = dx * invDist;
    float rdy = dy * invDist;
    float rdz = dz * invDist;

    uint nmodels = floatBitsToUint(faceGap[studioBoxOfs + 0u]);
    uint nodesOfs = floatBitsToUint(faceGap[studioBoxOfs + 1u]);
    uint trisOfs = floatBitsToUint(faceGap[studioBoxOfs + 2u]);

#ifndef AO_THREADED_BVH
    uint stack[24];
    for (uint m = 0u; m < nmodels; m++)
    {
#else
    // Iterate set bits, preserving model order and CPU fallback precedence.
    uint nextModel = 0u;
#ifdef AO_PARALLEL
    uint words = groupWords;
    uint bits = 0u;
    uint base = 0u;
#endif
    while (nextModel < nmodels)
    {
        uint m = nextModel++;
#ifdef AO_PARALLEL
        if (nmodels <= 1024u)
        {
            if (bits == 0u)
            {
                if (words == 0u) break;
                uint word = uint(findLSB(words));
                words &= words - 1u;
                bits = groupMask[word];
                base = word * 32u;
            }
            m = base + uint(findLSB(bits));
            bits &= bits - 1u;
        }
#else
        if (nmodels <= 128u)
        {
            uint word = m >> 5u;
            uint bits = aoModelMask[word] & (0xffffffffu << (m & 31u));
            if (bits == 0u)
            {
                nextModel = (word + 1u) * 32u;
                continue;
            }
            m = word * 32u + uint(findLSB(bits));
            nextModel = m + 1u;
        }
#endif
#endif
        uint mbase = studioBoxOfs + 9u + m * 12u;
        if (!segHitsAABB(sx, sy, sz, ex, ey, ez, mbase))
            continue;

        float lsr2 = faceGap[mbase + 9u];
        if (lsr2 > 0.0)
        {
            float lsx = faceGap[mbase + 6u];
            float lsy = faceGap[mbase + 7u];
            float lsz = faceGap[mbase + 8u];
            float dsx = sx - lsx, dsy = sy - lsy, dsz = sz - lsz;
            float dex = ex - lsx, dey = ey - lsy, dez = ez - lsz;
            if (dsx * dsx + dsy * dsy + dsz * dsz < lsr2 || dex * dex + dey * dey + dez * dez < lsr2)
                continue;
        }

        // Fast box/slow hull shadow modes need the reference CPU test.
        if (floatBitsToUint(faceGap[mbase + 11u]) != 0u)
            return -1;
        uint rootNode = floatBitsToUint(faceGap[mbase + 10u]);
        if (rootNode == 0xFFFFFFFEu)
            continue;
        if (rootNode == 0xFFFFFFFFu)
            return -1;

#ifdef AO_THREADED_BVH
        uint rootLink = floatBitsToUint(faceGap[nodesOfs + rootNode * 8u + 6u]);
        uint endNode = (rootLink & 0x80000000u) != 0u ? rootNode + 1u : rootLink;
        uint cursor = rootNode;
        while (cursor < endNode)
        {
            uint nbase = nodesOfs + cursor * 8u;
            uint raw6 = floatBitsToUint(faceGap[nbase + 6u]);
            bool leaf = (raw6 & 0x80000000u) != 0u;
            ++cursor;
            if (!segHitsAABB(sx, sy, sz, ex, ey, ez, nbase))
            {
                if (!leaf) cursor = raw6;
                continue;
            }
#else
        int sp = 0;
        stack[sp++] = rootNode;
        while (sp > 0)
        {
            uint nidx = stack[--sp];
            uint nbase = nodesOfs + nidx * 8u;
            if (!segHitsAABB(sx, sy, sz, ex, ey, ez, nbase))
                continue;

            uint raw6 = floatBitsToUint(faceGap[nbase + 6u]);
#endif
            uint raw7 = floatBitsToUint(faceGap[nbase + 7u]);
            if ((raw6 & 0x80000000u) != 0u)
            {
                uint firstTri = raw6 & 0x7FFFFFFFu;
                for (uint t = firstTri; t < firstTri + raw7; t++)
                {
                    uint tbase = trisOfs + t * 10u;
                    float v0x = faceGap[tbase + 0u], v0y = faceGap[tbase + 1u], v0z = faceGap[tbase + 2u];
                    float e1x = faceGap[tbase + 3u], e1y = faceGap[tbase + 4u], e1z = faceGap[tbase + 5u];
                    float e2x = faceGap[tbase + 6u], e2y = faceGap[tbase + 7u], e2z = faceGap[tbase + 8u];

                    // pvec = cross(dir, e2)
                    float px = rdy * e2z - rdz * e2y;
                    float py = rdz * e2x - rdx * e2z;
                    float pz = rdx * e2y - rdy * e2x;
                    float det = e1x * px + e1y * py + e1z * pz;
                    if (abs(det) < STUDIO_COPLANAR_EPSILON)
                        continue;

                    float invDet = 1.0 / det;
                    float tx = sx - v0x;
                    float ty = sy - v0y;
                    float tz = sz - v0z;
                    float u = (tx * px + ty * py + tz * pz) * invDet;
                    if (u < -STUDIO_BARY_EPSILON || u > (1.0 + STUDIO_BARY_EPSILON))
                        continue;

                    // qvec = cross(tvec, e1)
                    float qx = ty * e1z - tz * e1y;
                    float qy = tz * e1x - tx * e1z;
                    float qz = tx * e1y - ty * e1x;
                    float v = (rdx * qx + rdy * qy + rdz * qz) * invDet;
                    if (v < -STUDIO_BARY_EPSILON || (u + v) > (1.0 + STUDIO_BARY_EPSILON))
                        continue;

                    float depth = (e2x * qx + e2y * qy + e2z * qz) * invDet;
                    if (depth > STUDIO_NEAR_SHADOW_EPSILON && depth < traceDist)
                    {
                        uint alphaMeta = floatBitsToUint(faceGap[tbase + 9u]);
                        if (alphaMeta == 0u)
                            return 1;
                        if (u < -0.0001 || u > 1.0001 || v < -0.0001 || (u + v) > 1.0001)
                            continue;
                        float w = 1.0 - (u + v);
                        float s = w * faceGap[alphaMeta + 0u] + u * faceGap[alphaMeta + 2u] + v * faceGap[alphaMeta + 4u];
                        float tt = w * faceGap[alphaMeta + 1u] + u * faceGap[alphaMeta + 3u] + v * faceGap[alphaMeta + 5u];
                        s = s - floor(s);
                        tt = tt - floor(tt);
                        int texW = int(floatBitsToUint(faceGap[alphaMeta + 6u]));
                        int texH = int(floatBitsToUint(faceGap[alphaMeta + 7u]));
                        uint bitsOfs = floatBitsToUint(faceGap[alphaMeta + 8u]);
                        int is = clamp(int(s * float(texW)), 0, texW - 1);
                        int it = clamp(int(tt * float(texH)), 0, texH - 1);
                        uint pIdx = uint(it * texW + is);
                        uint word = floatBitsToUint(faceGap[bitsOfs + (pIdx >> 5u)]);
                        if ((word & (1u << (pIdx & 31u))) != 0u)
                            return 1;
                    }
                }
            }
#ifndef AO_THREADED_BVH
            else
            {
                if (sp + 2 > 24)
                    return -1;
                stack[sp++] = raw6;
                stack[sp++] = raw7;
            }
#endif
        }
    }
    return 0;
}
