#include "bsp5.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <unordered_map>
#include <vector>

//  TryMerge
//  MergeFaceToList
//  FreeMergeListScraps
//  MergePlaneFaces
//  MergeAll

#define CONTINUOUS_EPSILON	ON_EPSILON

// =====================================================================================
//  TryMerge
//      If two polygons share a common edge and the edges that meet at the
//      common points are both inside the other polygons, merge them
//      Returns NULL if the faces couldn't be merged, or the new face.
//      The originals will NOT be freed.
// =====================================================================================
static face_t*  TryMerge(face_t* f1, face_t* f2)
{
    vec_t*          p1;
    vec_t*          p2;
    vec_t*          p3;
    vec_t*          p4;
    vec_t*          back;
    face_t*         newf;
    int             i;
    int             j;
    int             k;
    int             l;
    vec3_t          normal;
    vec3_t          delta;
    vec3_t          planenormal;
    vec_t           dot;
    dplane_t*       plane;
    bool            keep1;
    bool            keep2;

    if (f1->numpoints == -1 || f2->numpoints == -1)
    {
        return NULL;
    }    
    if (f1->texturenum != f2->texturenum)
    {
        return NULL;
    }
    if (f1->contents != f2->contents)
    {
        return NULL;
    }
	if (f1->planenum != f2->planenum)
	{
		return NULL;
	}
	if (f1->facestyle != f2->facestyle)
	{
		return NULL;
	}
	if (f1->detaillevel != f2->detaillevel)
	{
		return NULL;
	}

    //
    // find a common edge
    //      
    p1 = p2 = NULL;                                        // shut up the compiler
    j = 0;

    for (i = 0; i < f1->numpoints; i++)
    {
        p1 = f1->pts[i];
        p2 = f1->pts[(i + 1) % f1->numpoints];
        for (j = 0; j < f2->numpoints; j++)
        {
            p3 = f2->pts[j];
            p4 = f2->pts[(j + 1) % f2->numpoints];
            for (k = 0; k < 3; k++)
            {
                if (fabs(p1[k] - p4[k]) > ON_EPSILON)
                {
                    break;
                }
                if (fabs(p2[k] - p3[k]) > ON_EPSILON)
                {
                    break;
                }
            }
            if (k == 3)
            {
                break;
            }
        }
        if (j < f2->numpoints)
        {
            break;
        }
    }

    if (i == f1->numpoints)
    {
        return NULL;                                       // no matching edges
    }

    //
    // check slope of connected lines
    // if the slopes are colinear, the point can be removed
    //
    plane = &g_dplanes[f1->planenum];
    VectorCopy(plane->normal, planenormal);

    back = f1->pts[(i + f1->numpoints - 1) % f1->numpoints];
    VectorSubtract(p1, back, delta);
    CrossProduct(planenormal, delta, normal);
    VectorNormalize(normal);

    back = f2->pts[(j + 2) % f2->numpoints];
    VectorSubtract(back, p1, delta);
    dot = DotProduct(delta, normal);
    if (dot > CONTINUOUS_EPSILON)
    {
        return NULL;                                       // not a convex polygon
    }
    keep1 = dot < -CONTINUOUS_EPSILON;

    back = f1->pts[(i + 2) % f1->numpoints];
    VectorSubtract(back, p2, delta);
    CrossProduct(planenormal, delta, normal);
    VectorNormalize(normal);

    back = f2->pts[(j + f2->numpoints - 1) % f2->numpoints];
    VectorSubtract(back, p2, delta);
    dot = DotProduct(delta, normal);
    if (dot > CONTINUOUS_EPSILON)
    {
        return NULL;                                       // not a convex polygon
    }
    keep2 = dot < -CONTINUOUS_EPSILON;

    //
    // build the new polygon
    //
    if (f1->numpoints + f2->numpoints > MAX_MERGE_EDGES)
    {
        //              Error ("TryMerge: too many edges!");
        return NULL;
    }

    newf = NewFaceFromFace(f1);

    // copy first polygon
    for (k = (i + 1) % f1->numpoints; k != i; k = (k + 1) % f1->numpoints)
    {
        if (k == (i + 1) % f1->numpoints && !keep2)
        {
            continue;
        }

        VectorCopy(f1->pts[k], newf->pts[newf->numpoints]);
        newf->numpoints++;
    }

    // copy second polygon
    for (l = (j + 1) % f2->numpoints; l != j; l = (l + 1) % f2->numpoints)
    {
        if (l == (j + 1) % f2->numpoints && !keep1)
        {
            continue;
        }
        VectorCopy(f2->pts[l], newf->pts[newf->numpoints]);
        newf->numpoints++;
    }

    return newf;
}

// =====================================================================================
//  MergeFaceToList
// =====================================================================================
static face_t*  MergeFaceToList(face_t* face, face_t* list)
{
    face_t*         newf;
    face_t*         f;

    for (f = list; f; f = f->next)
    {
        //CheckColinear (f);            
        newf = TryMerge(face, f);
        if (!newf)
        {
            continue;
        }
        FreeFace(face);
        f->numpoints = -1;                                 // merged out
        return MergeFaceToList(newf, list);
    }

    // didn't merge, so add at start
    face->next = list;
    return face;
}

// TryMerge requires at least one pair of vertices within ON_EPSILON on
// every axis. Locate those candidates without scanning unrelated polygons.
// The face id is insertion order, so descending ids are exactly the old
// head-first order. Keep TryMerge as the sole authority on shared edges and
// convexity, including which edge is chosen on ambiguous input.
class MergeVertexIndex
{
    static constexpr double CellSize = 8.0;
    static int Cell(double value) { return static_cast<int>(std::floor(value / CellSize)); }
    static uint64_t Key(int x, int y, int z)
    {
        constexpr uint64_t mask = (1u << 21) - 1;
        return (static_cast<uint64_t>(x) & mask) << 42 |
               (static_cast<uint64_t>(y) & mask) << 21 |
               (static_cast<uint64_t>(z) & mask);
    }
    std::unordered_map<uint64_t, std::vector<size_t>> cells;
    std::vector<face_t*> entries;
    std::vector<size_t> candidates;

public:
    static bool Useful(const face_t* list)
    {
        static const bool disabled = [] {
            const char* value = std::getenv("SDHLT_BSP_LEGACY_MERGE");
            return value && value[0] == '1' && value[1] == '\0';
        }();
        if (disabled)
            return false;

        const face_t* probe = list;
        for (int n = 0; n < 64; ++n, probe = probe->next)
            if (!probe)
                return false;

        for (const face_t* face = list; face; face = face->next)
        {
            for (int i = 0; i < face->numpoints; ++i)
                for (int k = 0; k < 3; ++k)
                    // If one original coordinate is not indexable, keep
                    // legacy handling. Merged faces only copy these points.
                    if (!(std::abs(face->pts[i][k]) < 1048576.0))
                        return false;
        }
        return true;
    }

    face_t* Insert(face_t* face, face_t* list)
    {
        for (;;)
        {
            candidates.clear();
            for (int i = 0; i < face->numpoints; ++i)
            {
                const vec_t* v = face->pts[i];
                // Double the tolerance to cover coordinate subtraction
                // rounding in the original vertex test.
                constexpr double pad = 2.0 * ON_EPSILON;
                const int xhi = Cell(v[0] + pad), yhi = Cell(v[1] + pad), zhi = Cell(v[2] + pad);
                for (int x = Cell(v[0] - pad); x <= xhi; ++x)
                    for (int y = Cell(v[1] - pad); y <= yhi; ++y)
                        for (int z = Cell(v[2] - pad); z <= zhi; ++z)
                        {
                            const auto it = cells.find(Key(x, y, z));
                            if (it != cells.end())
                                for (size_t id : it->second)
                                    if (entries[id]->numpoints != -1)
                                        candidates.push_back(id);
                        }
            }
            std::sort(candidates.begin(), candidates.end(), std::greater<size_t>());
            candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
            face_t* joined = nullptr;
            for (size_t id : candidates)
            {
                face_t* other = entries[id];
                joined = TryMerge(face, other);
                if (joined)
                {
                    FreeFace(face);
                    other->numpoints = -1;
                    face = joined;
                    break;
                }
            }
            if (!joined)
                break;
        }

        const size_t id = entries.size();
        entries.push_back(face);
        for (int i = 0; i < face->numpoints; ++i)
        {
            const vec_t* v = face->pts[i];
            auto& bucket = cells[Key(Cell(v[0]), Cell(v[1]), Cell(v[2]))];
            if (bucket.empty() || bucket.back() != id)
                bucket.push_back(id);
        }
        face->next = list;
        return face;
    }
};

// =====================================================================================
//  FreeMergeListScraps
// =====================================================================================
static face_t*  FreeMergeListScraps(face_t* merged)
{
    face_t*         head;
    face_t*         next;

    head = NULL;
    for (; merged; merged = next)
    {
        next = merged->next;
        if (merged->numpoints == -1)
        {
            FreeFace(merged);
        }
        else
        {
            merged->next = head;
            head = merged;
        }
    }

    return head;
}

// =====================================================================================
//  MergePlaneFaces
// =====================================================================================
void            MergePlaneFaces(surface_t* plane)
{
    face_t*         f1;
    face_t*         next;
    face_t*         merged;

    merged = NULL;

    if (MergeVertexIndex::Useful(plane->faces))
    {
        MergeVertexIndex index;
        for (f1 = plane->faces; f1; f1 = next)
        {
            next = f1->next;
            merged = index.Insert(f1, merged);
        }
        plane->faces = FreeMergeListScraps(merged);
        return;
    }

    for (f1 = plane->faces; f1; f1 = next)
    {
        next = f1->next;
        merged = MergeFaceToList(f1, merged);
    }

    // chain all of the non-empty faces to the plane
    plane->faces = FreeMergeListScraps(merged);
}

// =====================================================================================
//  MergeAll
// =====================================================================================
void            MergeAll(surface_t* surfhead)
{
    surface_t*      surf;
    int             mergefaces;
    face_t*         f;

    Verbose("---- MergeAll ----\n");

    mergefaces = 0;
    for (surf = surfhead; surf; surf = surf->next)
    {
        MergePlaneFaces(surf);
        for (f = surf->faces; f; f = f->next)
        {
            mergefaces++;
        }
    }

    Verbose("%i mergefaces\n", mergefaces);
}
