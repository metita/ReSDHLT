#include "qrad.h"
#include "gpu_gather.h"
#include "profiling.h"
#ifdef SDHLT_GPU
#include "gpu/gpu.h"
#endif

#define PROOF_UNSET -1                  // a group's state for a face, not looked at yet
#include <algorithm>
#include <vector>
#ifdef _MSC_VER
#include <intrin.h>
#endif

////////////////////////////
// begin old vismat.c
//
#define	HALFBIT

// =====================================================================================
//
//      VISIBILITY MATRIX
//      Determine which patches can see each other
//      Use the PVS to accelerate if available
//
// =====================================================================================

static byte*    s_vismatrix;

typedef struct
{
    unsigned        patchnum;
    int             facenum;
}
leafpatch_t;
static std::vector<std::vector<leafpatch_t> > s_leafpatches;  // BuildVisMatrix only
static std::vector<std::vector<int> > s_leaffaces;           // faces with a patch in each leaf, sorted

#ifdef SDHLT_GPU
static bool s_vis_gpu = false;

struct visray_t
{
    unsigned patchnum;
    unsigned m;
    unsigned bitset;
    vec3_t origin1;
    vec3_t origin2;
};

static void RecordVisiblePair(unsigned patchnum, unsigned m, unsigned bitset,
                              const vec3_t origin1, const vec3_t origin2)
{
    vec3_t transparency = {1.0, 1.0, 1.0};
    int opaquestyle = -1;
    if (TestSegmentAgainstOpaqueList(origin1, origin2, transparency, opaquestyle))
    {
        return;
    }
    if (opaquestyle != -1)
    {
        AddStyleToStyleArray(m, patchnum, opaquestyle);
        AddStyleToStyleArray(patchnum, m, opaquestyle);
    }
    if (g_customshadow_with_bouncelight && !VectorCompare(transparency, vec3_one))
    {
        AddTransparencyToRawArray(patchnum, m, transparency);
    }
#ifdef _MSC_VER
    _InterlockedOr8((volatile char*)&s_vismatrix[bitset >> 3], (char)(1 << (bitset & 7)));
#else
    __atomic_fetch_or(&s_vismatrix[bitset >> 3], (byte)(1 << (bitset & 7)), __ATOMIC_RELAXED);
#endif
}

static void FlushVisRays(std::vector<visray_t>& pending,
                         std::vector<rad::gpu::trace_segment>& segs,
                         std::vector<rad::gpu::trace_result>& results)
{
    if (pending.empty())
    {
        return;
    }
    segs.resize(pending.size());
    for (size_t k = 0; k < pending.size(); k++)
    {
        segs[k].start[0] = (float)pending[k].origin1[0];
        segs[k].start[1] = (float)pending[k].origin1[1];
        segs[k].start[2] = (float)pending[k].origin1[2];
        segs[k].stop[0] = (float)pending[k].origin2[0];
        segs[k].stop[1] = (float)pending[k].origin2[1];
        segs[k].stop[2] = (float)pending[k].origin2[2];
    }
    const bool ok = rad::gpu::trace_run(segs.data(), segs.size(), results);
    for (size_t k = 0; k < pending.size(); k++)
    {
        const visray_t& r = pending[k];
        bool clear;
        if (!ok || (results[k].flags & 2))
        {
            clear = (TestLine(r.origin1, r.origin2) == CONTENTS_EMPTY);
        }
        else
        {
            clear = (results[k].contents == CONTENTS_EMPTY);
        }
        if (clear)
        {
            RecordVisiblePair(r.patchnum, r.m, r.bitset, r.origin1, r.origin2);
        }
    }
    pending.clear();
}
#endif

// =====================================================================================
//  TestPatchToFace
//      Sets vis bits for all patches in the face
// =====================================================================================
static void     TestPatchToFace(const unsigned patchnum, const int facenum, const int head, const unsigned int bitpos
								, byte *pvs
								, const double (*groupbox)[3]             // the box around the patch's group, with proof
								, signed char *proof                      // what is known of the group to this face
#ifdef SDHLT_GPU
								, std::vector<visray_t>* pending
								, std::vector<rad::gpu::trace_segment>* segs
								, std::vector<rad::gpu::trace_result>* results
#endif
								)
{
    patch_t*        patch = &g_patches[patchnum];
    patch_t*        patch2 = g_face_patches[facenum];

    // if emitter is behind that face plane, skip all patches

    if (patch2)
    {
        const dplane_t* plane2 = getPlaneFromFaceNumber(facenum);

		if (DotProduct (patch->origin, plane2->normal) > PatchPlaneDist (patch2) + ON_EPSILON - patch->emitter_range)
        {
            // we need to do a real test
            const dplane_t* plane = getPlaneFromFaceNumber(patch->faceNumber);

            for (; patch2; patch2 = patch2->next)
            {
                unsigned        m = patch2 - g_patches;

				vec3_t 		transparency = {1.0, 1.0, 1.0};
				int opaquestyle = -1;
		
                // check vis between patch and patch2
                // if bit has not already been set
                //  && v2 is not behind light plane
                //  && v2 is visible from v1
                if (m > patchnum)
				{
					if (patch2->leafnum == 0 || !(pvs[(patch2->leafnum - 1) >> 3] & (1 << ((patch2->leafnum - 1) & 7))))
					{
						continue;
					}
					vec3_t origin1, origin2;
					vec3_t delta;
					vec_t dist;
					VectorSubtract (patch->origin, patch2->origin, delta);
					dist = VectorLength (delta);
					if (dist < patch2->emitter_range - ON_EPSILON)
					{
						GetAlternateOrigin (patch->origin, plane->normal, patch2, origin2);
					}
					else
					{
						VectorCopy (patch2->origin, origin2);
					}
					if (DotProduct (origin2, plane->normal) <= PatchPlaneDist (patch) + MINIMUM_PATCH_DISTANCE)
					{
						continue;
					}
					if (dist < patch->emitter_range - ON_EPSILON)
					{
						GetAlternateOrigin (patch2->origin, plane2->normal, patch, origin1);
					}
					else
					{
						VectorCopy (patch->origin, origin1);
					}
					if (DotProduct (origin1, plane2->normal) <= PatchPlaneDist (patch2) + MINIMUM_PATCH_DISTANCE)
					{
						continue;
					}
					// a proof for the whole group and face holds for rays
					// between the patch origins, not the alternate ones
					const bool exact = proof && origin1[0] == patch->origin[0] && origin1[1] == patch->origin[1] && origin1[2] == patch->origin[2]
						&& origin2[0] == patch2->origin[0] && origin2[1] == patch2->origin[1] && origin2[2] == patch2->origin[2];
#ifdef SDHLT_GPU
					if (s_vis_gpu && pending && (!exact || *proof == BEAM_MIXED))
					{
						visray_t vr;
						vr.patchnum = patchnum;
						vr.m = m;
						vr.bitset = bitpos + m;
						VectorCopy (origin1, vr.origin1);
						VectorCopy (origin2, vr.origin2);
						pending->push_back (vr);
						if (pending->size () >= GpuVisibilityBatch ())
						{
							FlushVisRays (*pending, *segs, *results);
						}
						continue;
					}
#endif
					if (exact? BeamRayBlocked (origin1, origin2, proof, groupbox, 8, FacePatchBox (facenum), 8):
						TestLine(
						origin1, origin2
						) != CONTENTS_EMPTY)
					{
						continue;
					}
                    if (TestSegmentAgainstOpaqueList(
						origin1, origin2
						, transparency
						, opaquestyle
					))
					{
						continue;
					}

					if (opaquestyle != -1)
					{
						AddStyleToStyleArray (m, patchnum, opaquestyle);
						AddStyleToStyleArray (patchnum, m, opaquestyle);
					}
                    //Log("SDF::3\n");

                    // patchnum can see patch m
                    unsigned        bitset = bitpos + m;

                    if(g_customshadow_with_bouncelight && !VectorCompare(transparency, vec3_one))
					// zhlt3.4: if(g_customshadow_with_bouncelight && VectorCompare(transparency, vec3_one)) . --vluzacn
                    {
						AddTransparencyToRawArray(patchnum, m, transparency);
                    }

					// Several threads can set bits of one byte; an atomic OR
					// replaces the global lock the whole map used to queue on.
#ifdef _MSC_VER
					_InterlockedOr8 ((volatile char*)&s_vismatrix[bitset >> 3], (char)(1 << (bitset & 7)));
#else
					__atomic_fetch_or (&s_vismatrix[bitset >> 3], (byte)(1 << (bitset & 7)), __ATOMIC_RELAXED);
#endif
                }
            }
        }
    }
}


// =====================================================================================
// BuildVisLeafs
//      This is run by multiple threads
// =====================================================================================
#ifdef SYSTEM_WIN32
#pragma warning(push)
#pragma warning(disable: 4100)                             // unreferenced formal parameter
#endif
static void     BuildVisLeafs(int threadnum)
{
    int             i;
    int             lface, facenum, facenum2;
    byte            pvs[(MAX_MAP_LEAFS + 7) / 8];
    dleaf_t*        srcleaf;
    dleaf_t*        leaf;
    patch_t*        patch;
    int             head;
    unsigned        bitpos;
    unsigned        patchnum;
    std::vector<int> candidates;
    std::vector<signed char> proofs;
    std::vector<const patch_t*> group;
    double          groupbox[8][3];
#ifdef SDHLT_GPU
    std::vector<visray_t> pending;
    std::vector<rad::gpu::trace_segment> segs;
    std::vector<rad::gpu::trace_result> results;
    if (s_vis_gpu)
    {
        pending.reserve(GpuVisibilityBatch());
    }
#endif

    while (1)
    {
        //
        // build a minimal BSP tree that only
        // covers areas relevent to the PVS
        //
        i = GetThreadWork();
        if (i == -1)
            break;
        i++;                                               // skip leaf 0
        srcleaf = &g_dleafs[i];
        if (!g_visdatasize)
		{
			memset (pvs, 255, (g_dmodels[0].visleafs + 7) / 8);
		}
		else
		{
		if (srcleaf->visofs == -1)
		{
			Developer (DEVELOPER_LEVEL_ERROR, "Error: No visdata for leaf %d\n", i);
			continue;
		}
        DecompressVis(&g_dvisdata[srcleaf->visofs], pvs, sizeof(pvs));
		}
        head = 0;

		// The faces this leaf's patches can reach at all: those with a patch
		// in a leaf the PVS lists. TestPatchToFace skips every patch of any
		// other face, so leaving those faces out changes nothing but the time
		// spent finding that out - a few hundred visible leaves against all
		// the faces of the map, per source patch.
		candidates.clear ();
		for (int leaf = 1; leaf <= g_dmodels[0].visleafs; leaf++)
		{
			if (pvs[(leaf - 1) >> 3] & (1 << ((leaf - 1) & 7)))
			{
				candidates.insert (candidates.end (), s_leaffaces[leaf].begin (), s_leaffaces[leaf].end ());
			}
		}
		std::sort (candidates.begin (), candidates.end ());
		candidates.erase (std::unique (candidates.begin (), candidates.end ()), candidates.end ());

        //
        // go through all the faces inside the
        // leaf, and process the patches that
        // actually have origins inside
        //
		// (the patches of each leaf, listed once, in face then patch order)
		const std::vector<leafpatch_t>& leafpatches = s_leafpatches[i];
		for (size_t lpi = 0; lpi < leafpatches.size(); lpi++)
		{
			const leafpatch_t& lp = leafpatches[lpi];
			facenum = lp.facenum;
			if (lpi == 0 || leafpatches[lpi - 1].facenum != facenum)
			{
				// a new group: this face's patches in this leaf
				group.clear ();
				for (size_t g = lpi; g < leafpatches.size() && leafpatches[g].facenum == facenum; g++)
				{
					group.push_back (&g_patches[leafpatches[g].patchnum]);
				}
				PatchGroupBox (group.data (), (int)group.size (), groupbox);
				proofs.assign (candidates.size (), PROOF_UNSET);
			}
			patch = &g_patches[lp.patchnum];
			(void)patch;
			patchnum = lp.patchnum;
#ifdef HALFBIT
			bitpos = patchnum * g_num_patches - (patchnum * (patchnum + 1)) / 2;
#else
			bitpos = patchnum * g_num_patches;
#endif
			std::vector<int>::const_iterator target = std::upper_bound (candidates.begin (), candidates.end (), facenum);
			for (; target != candidates.end (); ++target)
			{
				facenum2 = *target;
				signed char& proof = proofs[target - candidates.begin ()];
				if (proof == PROOF_UNSET)
				{
					proof = PatchGroupFaceState ((int)group.size (), facenum2);
				}
				TestPatchToFace (patchnum, facenum2, head, bitpos, pvs, groupbox, &proof
#ifdef SDHLT_GPU
								, s_vis_gpu? &pending: NULL, &segs, &results
#endif
								);
			}
		}

    }
#ifdef SDHLT_GPU
    if (s_vis_gpu)
    {
        FlushVisRays(pending, segs, results);
    }
#endif
}

#ifdef SYSTEM_WIN32
#pragma warning(pop)
#endif

// =====================================================================================
// BuildVisMatrix
// =====================================================================================
static void     BuildVisMatrix()
{
    int             c;

#ifdef HALFBIT
    c = ((g_num_patches + 1) * (g_num_patches + 1)) / 16;
	c += 1; //--vluzacn
#else
    c = g_num_patches * ((g_num_patches + 7) / 8);
#endif

    Log("%-20s: %5.1f megs\n", "visibility matrix", c / (1024 * 1024.0));

    s_vismatrix = (byte*)AllocBlock(c);

    if (!s_vismatrix)
    {
        Log("Failed to allocate s_vismatrix");
        hlassume(s_vismatrix != NULL, assume_NoMemory);
    }

    // Each leaf used to scan every patch of the map for its own; list them once.
    s_leafpatches.assign(g_dmodels[0].visleafs + 1, std::vector<leafpatch_t>());
    s_leaffaces.assign(g_dmodels[0].visleafs + 1, std::vector<int>());
    for (int facenum = 0; facenum < g_numfaces; facenum++)
    {
        for (patch_t* patch = g_face_patches[facenum]; patch; patch = patch->next)
        {
            if (patch->leafnum > 0 && patch->leafnum <= g_dmodels[0].visleafs)
            {
                s_leafpatches[patch->leafnum].push_back({(unsigned)(patch - g_patches), facenum});
                std::vector<int>& lf = s_leaffaces[patch->leafnum];
                if (lf.empty() || lf.back() != facenum)
                {
                    lf.push_back(facenum);                 // faces come in ascending order
                }
            }
        }
    }

    BuildFacePatchBoxes();
#ifdef SDHLT_GPU
    s_vis_gpu = false;
    if (GpuTracePatchVisibility(g_num_patches) && rad::gpu::available())
    {
        const int tnodecount = ExportTnodes(NULL, 0);
        if (tnodecount > 0)
        {
            std::vector<rad::gpu::tnode_gpu> tnodes((size_t)tnodecount);
            if (ExportTnodes((gputnode_t*)tnodes.data(), tnodecount) == tnodecount
                && rad::gpu::trace_begin(tnodes, (uint32_t)GpuVisibilityBatch()))
            {
                s_vis_gpu = true;
                if (g_profile) Log("[PROF] Vulkan patch visibility, normal matrix\n");
            }
        }
    }
#endif
    NamedRunThreadsOn(g_dmodels[0].visleafs, g_estimate, BuildVisLeafs);
#ifdef SDHLT_GPU
    if (s_vis_gpu)
    {
        rad::gpu::trace_end();
        s_vis_gpu = false;
    }
#endif
    FreeFacePatchBoxes();
    std::vector<std::vector<leafpatch_t> >().swap(s_leafpatches);
    std::vector<std::vector<int> >().swap(s_leaffaces);
}

static void     FreeVisMatrix()
{
    if (s_vismatrix)
    {
        if (FreeBlock(s_vismatrix))
        {
            s_vismatrix = NULL;
        }
        else
        {
            Warning("Unable to free s_vismatrix");
        }
    }


}

// =====================================================================================
// CheckVisBit
// =====================================================================================
static bool     CheckVisBitVismatrix(unsigned p1, unsigned p2
									 , vec3_t &transparency_out
									 , unsigned int &next_index
									 )
{
    unsigned        bitpos;

    const unsigned a = p1;
    const unsigned b = p2;

    VectorFill(transparency_out, 1.0);

    if (p1 > p2)
    {
        p1 = b;
        p2 = a;
    }

    if (p1 > g_num_patches)
    {
        Warning("in CheckVisBit(), p1 > num_patches");
    }
    if (p2 > g_num_patches)
    {
        Warning("in CheckVisBit(), p2 > num_patches");
    }

#ifdef HALFBIT
    bitpos = p1 * g_num_patches - (p1 * (p1 + 1)) / 2 + p2;
#else
    bitpos = p1 * g_num_patches + p2;
#endif

    if (s_vismatrix[bitpos >> 3] & (1 << (bitpos & 7)))
    {
    	if(g_customshadow_with_bouncelight)
    	{
    	    GetTransparency( a, b, transparency_out, next_index );
    	}
        return true;
    }

    return false;
}

//
// end old vismat.c
////////////////////////////

// =====================================================================================
// MakeScalesVismatrix
// =====================================================================================
void            MakeScalesVismatrix()
{
    char            transferfile[_MAX_PATH];

    hlassume(g_num_patches < MAX_VISMATRIX_PATCHES, assume_MAX_PATCHES);

	safe_snprintf(transferfile, _MAX_PATH, "%s.inc", g_Mapname);

    if (!g_incremental || !readtransfers(transferfile, g_num_patches))
    {
        // determine visibility between g_patches
        BuildVisMatrix();
        g_CheckVisBit = CheckVisBitVismatrix;

        CreateFinalTransparencyArrays("custom shadow array");

	if(g_rgb_transfers)
		{NamedRunThreadsOn(g_num_patches, g_estimate, MakeRGBScales);}
	else
		{NamedRunThreadsOn(g_num_patches, g_estimate, MakeScales);}
        FreeVisMatrix();
        FreeTransparencyArrays();

        if (g_incremental)
            writetransfers(transferfile, g_num_patches);
        else
            _unlink(transferfile);
        DumpTransfersMemoryUsage();
		CreateFinalStyleArrays ("dynamic shadow array");
    }
}
