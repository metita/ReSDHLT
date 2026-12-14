#include "qrad.h"

funcCheckVisBit g_CheckVisBit = NULL;

extern bool SparseEmitterRow(unsigned receiver, const unsigned*& emitters, unsigned& count);

size_t          g_total_transfer = 0;
size_t          g_transfer_index_bytes = 0;
size_t          g_transfer_data_bytes = 0;

#define COMPRESSED_TRANSFERS
//#undef  COMPRESSED_TRANSFERS

int             FindTransferOffsetPatchnum(transfer_index_t* tIndex, const patch_t* const patch, const unsigned patchnum)
{
    //
    // binary search for match
    //
    int             low = 0;
    int             high = patch->iIndex - 1;
    int             offset;

    while (1)
    {
        offset = (low + high) / 2;

        if ((tIndex[offset].index + tIndex[offset].size) < patchnum)
        {
            low = offset + 1;
        }
        else if (tIndex[offset].index > patchnum)
        {
            high = offset - 1;
        }
        else
        {
            unsigned        x;
            unsigned int    rval = 0;
            transfer_index_t* pIndex = tIndex;

            for (x = 0; x < offset; x++, pIndex++)
            {
                rval += pIndex->size + 1;
            }
            rval += patchnum - tIndex[offset].index;
            return rval;
        }
        if (low > high)
        {
            return -1;
        }
    }
}

#ifdef COMPRESSED_TRANSFERS

static unsigned GetLengthOfRun(const transfer_raw_index_t* raw, const transfer_raw_index_t* const end)
{
    unsigned        run_size = 0;

    while (raw < end)
    {
        if (((*raw) + 1) == (*(raw + 1)))
        {
            raw++;
            run_size++;

            if (run_size >= MAX_COMPRESSED_TRANSFER_INDEX_SIZE)
            {
                return run_size;
            }
        }
        else
        {
            return run_size;
        }
    }
    return run_size;
}

static transfer_index_t* CompressTransferIndicies(const transfer_raw_index_t* tRaw, const unsigned rawSize, unsigned* iSize)
{
    unsigned        x;
    unsigned        size = rawSize;
    unsigned        compressed_count = 0;

    const transfer_raw_index_t* raw = tRaw;
    const transfer_raw_index_t* end = tRaw + rawSize - 1;  // -1 since we compare current with next

    unsigned        compressed_count_1 = 0;

	for (x = 0; x < rawSize; x++)
	{
		x += GetLengthOfRun (tRaw + x, tRaw + rawSize - 1);
		compressed_count_1++;
	}

	if (!compressed_count_1)
	{
		return NULL;
	}

	transfer_index_t* CompressedArray = (transfer_index_t*)AllocBlock(sizeof(transfer_index_t) * compressed_count_1);
    transfer_index_t* compressed = CompressedArray;

    for (x = 0; x < size; x++, raw++, compressed++)
    {
        compressed->index = (*raw);
        compressed->size = GetLengthOfRun(raw, end);       // Zero based (count 0 still implies 1 item in the list, so 256 max entries result)
        raw += compressed->size;
        x += compressed->size;
        compressed_count++;                                // number of entries in compressed table
    }

    *iSize = compressed_count;

	if (compressed_count != compressed_count_1)
	{
		Error ("CompressTransferIndicies: internal error");
	}

	ThreadLock();
	g_transfer_index_bytes += sizeof(transfer_index_t) * compressed_count;
	ThreadUnlock();

	return CompressedArray;
}

#else /*COMPRESSED_TRANSFERS*/

static transfer_index_t* CompressTransferIndicies(const transfer_raw_index_t* tRaw, const unsigned rawSize, unsigned* iSize)
{
    unsigned        x;
    unsigned        size = rawSize;
    unsigned        compressed_count = 0;

    transfer_raw_index_t* raw = tRaw;
    transfer_raw_index_t* end = tRaw + rawSize;

	if (!size)
	{
		return NULL;
	}

	transfer_index_t CompressedArray = (transfer_index_t*)AllocBlock(sizeof(transfer_index_t) * size);
    transfer_index_t* compressed = CompressedArray;

    for (x = 0; x < size; x++, raw++, compressed++)
    {
        compressed->index = (*raw);
        compressed->size = 0;
        compressed_count++;                                // number of entries in compressed table
    }

    *iSize = compressed_count;

	ThreadLock();
	g_transfer_index_bytes += sizeof(transfer_index_t) * size;
	ThreadUnlock();

	return CompressedArray;
}
#endif /*COMPRESSED_TRANSFERS*/

// =====================================================================================
//  StoreTransferScales
//      Shared final packing for the CPU and GPU MakeScales paths. The input is
//      receiver-major and sorted by emitter, which is also what the compressed
//      transfer index format expects.
// =====================================================================================
void StoreTransferScales(patch_t* patch, const transfer_raw_index_t* indices,
                         const float* values, unsigned count)
{
    patch->iIndex = 0;
    patch->iData = count;
    patch->tIndex = NULL;
    patch->tData = NULL;

    if (!count)
    {
        return;
    }

    const unsigned data_size = count * float_size[g_transfer_compress_type] + unused_size;
    patch->tData = (transfer_data_t*)AllocBlock(data_size);
    patch->tIndex = CompressTransferIndicies(indices, count, &patch->iIndex);

    hlassume(patch->tData != NULL, assume_NoMemory);
    hlassume(patch->tIndex != NULL, assume_NoMemory);

    ThreadLock();
    g_transfer_data_bytes += data_size;
    ThreadUnlock();

    const float total = 1.0f / Q_PI;
    transfer_data_t* out = patch->tData;
    for (unsigned x = 0; x < count;
         x++, out += float_size[g_transfer_compress_type])
    {
        float value = values[x] * total;
        float_compress(g_transfer_compress_type, out, &value);
    }
}

/*
 * =============
 * MakeScales
 * 
 * This is the primary time sink.
 * It can be run multi threaded.
 * =============
 */
#ifdef SYSTEM_WIN32
#pragma warning(push)
#pragma warning(disable: 4100)                             // unreferenced formal parameter
#endif
void            MakeScales(const int threadnum)
{
    int             i;
    unsigned        j;
    vec3_t          delta;
    vec_t           dist;
    int             count;
    float           trans;
    patch_t*        patch;
    patch_t*        patch2;
    float           send;
    vec3_t          origin;
    vec_t           area;
    const vec_t*    normal1;
    const vec_t*    normal2;

    unsigned int    fastfind_index = 0;

    transfer_raw_index_t* tIndex;
    float* tData;

    transfer_raw_index_t* tIndex_All = (transfer_raw_index_t*)AllocBlock(sizeof(transfer_index_t) * (g_num_patches + 1));
    float* tData_All = (float*)AllocBlock(sizeof(float) * (g_num_patches + 1));

    count = 0;

    while (1)
    {
        i = GetThreadWork();
        if (i == -1)
            break;

        patch = g_patches + i;
        patch->iIndex = 0;
        patch->iData = 0;


        tIndex = tIndex_All;
        tData = tData_All;

        VectorCopy(patch->origin, origin);
        normal1 = getPlaneFromFaceNumber(patch->faceNumber)->normal;

        area = patch->area;
		vec3_t backorigin;
		vec3_t backnormal;
		if (patch->translucent_b)
		{
			VectorMA (patch->origin, -(g_translucentdepth + 2*PATCH_HUNT_OFFSET), normal1, backorigin);
			VectorSubtract (vec3_origin, normal1, backnormal);
		}
		bool lighting_diversify;
		vec_t lighting_power;
		vec_t lighting_scale;
		int miptex = g_texinfo[g_dfaces[patch->faceNumber].texinfo].miptex;
		lighting_power = g_lightingconeinfo[miptex][0];
		lighting_scale = g_lightingconeinfo[miptex][1];
		lighting_diversify = (lighting_power != 1.0 || lighting_scale != 1.0);

        // find out which patch2's will collect light
        // from patch
		// HLRAD_NOSWAP: patch collect light from patch2

        const unsigned* emitters = nullptr;
        unsigned candidates = g_num_patches;
        const bool sparse = SparseEmitterRow(i, emitters, candidates);
        const bool lookup = !sparse || g_customshadow_with_bouncelight;
        for (unsigned k = 0; k < candidates; ++k)
        {
            j = sparse ? emitters[k] : k;
            patch2 = g_patches + j;
            vec_t           dot1;
            vec_t           dot2;

            vec3_t          transparency = {1.0,1.0,1.0};
			bool useback;
			useback = false;

            if ((lookup && !g_CheckVisBit(i, j
				, transparency
				, fastfind_index
				)) || (i == j))
            {
				if (patch->translucent_b)
				{
					if ((i == j) ||
						!CheckVisBitBackwards(i, j, backorigin, backnormal
						, transparency
						))
					{
						continue;
					}
					useback = true;
				}
				else
				{
					continue;
				}
            }

            normal2 = getPlaneFromFaceNumber(patch2->faceNumber)->normal;

            // calculate transferemnce
            VectorSubtract(patch2->origin, origin, delta);
			if (useback)
			{
				VectorSubtract (patch2->origin, backorigin, delta);
			}
			// move emitter back to its plane
			VectorMA (delta, -PATCH_HUNT_OFFSET, normal2, delta);

            dist = VectorNormalize(delta);
            dot1 = DotProduct(delta, normal1);
			if (useback)
			{
				dot1 = DotProduct (delta, backnormal);
			}
            dot2 = -DotProduct(delta, normal2);
			bool light_behind_surface = false;
			if (dot1 <= NORMAL_EPSILON)
			{
				light_behind_surface = true;
			}
			if (dot2 * dist <= MINIMUM_PATCH_DISTANCE)
			{
				continue;
			}

			if (lighting_diversify
				&& !light_behind_surface
				)
			{
				dot1 = lighting_scale * pow (dot1, lighting_power);
			}
            trans = (dot1 * dot2) / (dist * dist);         // Inverse square falloff factoring angle between patch normals
            if (trans * patch2->area > 0.8f)
				trans = 0.8f / patch2->area;
			if (dist < patch2->emitter_range - ON_EPSILON)
			{
				if (light_behind_surface)
				{
					trans = 0.0;
				}
				vec_t sightarea;
				const vec_t *receiver_origin;
				const vec_t *receiver_normal;
				const Winding *emitter_winding;
				receiver_origin = origin;
				receiver_normal = normal1;
				if (useback)
				{
					receiver_origin = backorigin;
					receiver_normal = backnormal;
				}
				emitter_winding = patch2->winding;
				sightarea = CalcSightArea (receiver_origin, receiver_normal, emitter_winding, patch2->emitter_skylevel
					, lighting_power, lighting_scale
					);
				
				vec_t frac;
				frac = dist / patch2->emitter_range;
				frac = (frac - 0.5f) * 2.0f; // make a smooth transition between the two methods
				frac = qmax (0, qmin (frac, 1));
				trans = frac * trans + (1 - frac) * (sightarea / patch2->area); // because later we will multiply this back
			}
			else
			{
				if (light_behind_surface)
				{
					continue;
				}
			}

			trans *= patch2->exposure;
            trans = trans * VectorAvg(transparency); //hullu: add transparency effect
			if (patch->translucent_b)
			{
				if (useback)
				{
					trans *= VectorAvg (patch->translucent_v);
				}
				else
				{
					trans *= 1 - VectorAvg (patch->translucent_v);
				}
			}

            {


				trans = trans * patch2->area;
            }
			if (trans <= 0.0)
			{
				continue;
			}

            *tData = trans;
            *tIndex = j;
            tData++;
            tIndex++;
            patch->iData++;
            count++;
        }

        StoreTransferScales(patch, tIndex_All, tData_All, patch->iData);
    }

    FreeBlock(tIndex_All);
    FreeBlock(tData_All);

    ThreadLock();
    g_total_transfer += count;
    ThreadUnlock();
}

#ifdef SYSTEM_WIN32
#pragma warning(pop)
#endif

/*
 * =============
 * SwapTransfersTask
 * 
 * Change transfers from light sent out to light collected in.
 * In an ideal world, they would be exactly symetrical, but
 * because the form factors are only aproximated, then normalized,
 * they will actually be rather different.
 * =============
 */

/*
 * =============
 * MakeScales
 * 
 * This is the primary time sink.
 * It can be run multi threaded.
 * =============
 */
#ifdef SYSTEM_WIN32
#pragma warning(push)
#pragma warning(disable: 4100)                             // unreferenced formal parameter
#endif
void            MakeRGBScales(const int threadnum)
{
    int             i;
    unsigned        j;
    vec3_t          delta;
    vec_t           dist;
    int             count;
    float           trans[3];
    float           trans_one;
    patch_t*        patch;
    patch_t*        patch2;
    float           send;
    vec3_t          origin;
    vec_t           area;
    const vec_t*    normal1;
    const vec_t*    normal2;

    unsigned int    fastfind_index = 0;
    vec_t           total;

    transfer_raw_index_t* tIndex;
    float* tRGBData;

    transfer_raw_index_t* tIndex_All = (transfer_raw_index_t*)AllocBlock(sizeof(transfer_index_t) * (g_num_patches + 1));
    float* tRGBData_All = (float*)AllocBlock(sizeof(float[3]) * (g_num_patches + 1));

    count = 0;

    while (1)
    {
        i = GetThreadWork();
        if (i == -1)
            break;

        patch = g_patches + i;
        patch->iIndex = 0;
        patch->iData = 0;


        tIndex = tIndex_All;
        tRGBData = tRGBData_All;

        VectorCopy(patch->origin, origin);
        normal1 = getPlaneFromFaceNumber(patch->faceNumber)->normal;

        area = patch->area;
		vec3_t backorigin;
		vec3_t backnormal;
		if (patch->translucent_b)
		{
			VectorMA (patch->origin, -(g_translucentdepth + 2*PATCH_HUNT_OFFSET), normal1, backorigin);
			VectorSubtract (vec3_origin, normal1, backnormal);
		}
		bool lighting_diversify;
		vec_t lighting_power;
		vec_t lighting_scale;
		int miptex = g_texinfo[g_dfaces[patch->faceNumber].texinfo].miptex;
		lighting_power = g_lightingconeinfo[miptex][0];
		lighting_scale = g_lightingconeinfo[miptex][1];
		lighting_diversify = (lighting_power != 1.0 || lighting_scale != 1.0);

        // find out which patch2's will collect light
        // from patch
		// HLRAD_NOSWAP: patch collect light from patch2

        const unsigned* emitters = nullptr;
        unsigned candidates = g_num_patches;
        const bool sparse = SparseEmitterRow(i, emitters, candidates);
        const bool lookup = !sparse || g_customshadow_with_bouncelight;
        for (unsigned k = 0; k < candidates; ++k)
        {
            j = sparse ? emitters[k] : k;
            patch2 = g_patches + j;
            vec_t           dot1;
            vec_t           dot2;
            vec3_t          transparency = {1.0,1.0,1.0};
			bool useback;
			useback = false;

            if ((lookup && !g_CheckVisBit(i, j
				, transparency
				, fastfind_index
				)) || (i == j))
            {
				if (patch->translucent_b)
				{
					if (!CheckVisBitBackwards(i, j, backorigin, backnormal
						, transparency
						) || (i==j))
					{
						continue;
					}
					useback = true;
				}
				else
				{
					continue;
				}
            }

            normal2 = getPlaneFromFaceNumber(patch2->faceNumber)->normal;

            // calculate transferemnce
            VectorSubtract(patch2->origin, origin, delta);
			if (useback)
			{
				VectorSubtract (patch2->origin, backorigin, delta);
			}
			// move emitter back to its plane
			VectorMA (delta, -PATCH_HUNT_OFFSET, normal2, delta);

            dist = VectorNormalize(delta);
            dot1 = DotProduct(delta, normal1);
			if (useback)
			{
				dot1 = DotProduct (delta, backnormal);
			}
            dot2 = -DotProduct(delta, normal2);
			bool light_behind_surface = false;
			if (dot1 <= NORMAL_EPSILON)
			{
				light_behind_surface = true;
			}
			if (dot2 * dist <= MINIMUM_PATCH_DISTANCE)
			{
				continue;
			}
			
			if (lighting_diversify
				&& !light_behind_surface
				)
			{
				dot1 = lighting_scale * pow (dot1, lighting_power);
			}
            trans_one = (dot1 * dot2) / (dist * dist);         // Inverse square falloff factoring angle between patch normals
            
			if (trans_one * patch2->area > 0.8f)
			{
				trans_one = 0.8f / patch2->area;
			}
			if (dist < patch2->emitter_range - ON_EPSILON)
			{
				if (light_behind_surface)
				{
					trans_one = 0.0;
				}
				vec_t sightarea;
				const vec_t *receiver_origin;
				const vec_t *receiver_normal;
				const Winding *emitter_winding;
				receiver_origin = origin;
				receiver_normal = normal1;
				if (useback)
				{
					receiver_origin = backorigin;
					receiver_normal = backnormal;
				}
				emitter_winding = patch2->winding;
				sightarea = CalcSightArea (receiver_origin, receiver_normal, emitter_winding, patch2->emitter_skylevel
					, lighting_power, lighting_scale
					);
				
				vec_t frac;
				frac = dist / patch2->emitter_range;
				frac = (frac - 0.5f) * 2.0f; // make a smooth transition between the two methods
				frac = qmax (0, qmin (frac, 1));
				trans_one = frac * trans_one + (1 - frac) * (sightarea / patch2->area); // because later we will multiply this back
			}
			else
			{
				if (light_behind_surface)
				{
					continue;
				}
			}
			trans_one *= patch2->exposure;
            VectorFill(trans, trans_one);
            VectorMultiply(trans, transparency, trans); //hullu: add transparency effect
			if (patch->translucent_b)
			{
				if (useback)
				{
					for (int x = 0; x < 3; x++)
					{
						trans[x] = patch->translucent_v[x] * trans[x];
					}
				}
				else
				{
					for (int x = 0; x < 3; x++)
					{
						trans[x] = (1 - patch->translucent_v[x]) * trans[x];
					}
				}
			}

			if (trans_one <= 0.0)
			{
				continue;
			}
			{

                VectorScale(trans, patch2 -> area, trans);
            }

			VectorCopy(trans, tRGBData);
            *tIndex = j;
            tRGBData+=3;
            tIndex++;
            patch->iData++;
            count++;
        }

        // copy the transfers out
        if (patch->iData)
        {
			unsigned	data_size = patch->iData * vector_size[g_rgbtransfer_compress_type] + unused_size;

            patch->tRGBData = (rgb_transfer_data_t*)AllocBlock(data_size);
            patch->tIndex = CompressTransferIndicies(tIndex_All, patch->iData, &patch->iIndex);

            hlassume(patch->tRGBData != NULL, assume_NoMemory);
            hlassume(patch->tIndex != NULL, assume_NoMemory);

            ThreadLock();
            g_transfer_data_bytes += data_size;
            ThreadUnlock();

			total = 1 / Q_PI;
            {
                unsigned        x;
                rgb_transfer_data_t* t1 = patch->tRGBData;
				float* t2 = tRGBData_All;

				float f[3];
                for (x = 0; x < patch->iData; x++, t1+=vector_size[g_rgbtransfer_compress_type], t2+=3)
                {
                     VectorScale( t2, total, f );
					 vector_compress (g_rgbtransfer_compress_type, t1, &f[0], &f[1], &f[2]);
                }
            }
        }
    }

    FreeBlock(tIndex_All);
    FreeBlock(tRGBData_All);

    ThreadLock();
    g_total_transfer += count;
    ThreadUnlock();
}

#ifdef SYSTEM_WIN32
#pragma warning(pop)
#endif

/*
 * =============
 * SwapTransfersTask
 * 
 * Change transfers from light sent out to light collected in.
 * In an ideal world, they would be exactly symetrical, but
 * because the form factors are only aproximated, then normalized,
 * they will actually be rather different.
 * =============
 */




//More human readable numbers
void            DumpTransfersMemoryUsage()
{
	if(g_total_transfer > 1000*1000)
		Log("Transfer Lists : %11.0f : %8.2fM transfers\n", (double)g_total_transfer, (double)g_total_transfer/(1000.0f*1000.0f));
	else if(g_total_transfer > 1000)
		Log("Transfer Lists : %11.0f : %8.2fk transfers\n", (double)g_total_transfer, (double)g_total_transfer/1000.0f);
	else
		Log("Transfer Lists : %11.0f transfers\n", (double)g_total_transfer);
	
	if(g_transfer_index_bytes > 1024*1024)
		Log("       Indices : %11.0f : %8.2fM bytes\n", (double)g_transfer_index_bytes, (double)g_transfer_index_bytes/(1024.0f * 1024.0f));
	else if(g_transfer_index_bytes > 1024)
		Log("       Indices : %11.0f : %8.2fk bytes\n", (double)g_transfer_index_bytes, (double)g_transfer_index_bytes/1024.0f);
	else
		Log("       Indices : %11.0f bytes\n", (double)g_transfer_index_bytes);
	
	if(g_transfer_data_bytes > 1024*1024)
		Log("          Data : %11.0f : %8.2fM bytes\n", (double)g_transfer_data_bytes, (double)g_transfer_data_bytes/(1024.0f * 1024.0f));
	else if(g_transfer_data_bytes > 1024)
		Log("          Data : %11.0f : %8.2fk bytes\n", (double)g_transfer_data_bytes, (double)g_transfer_data_bytes/1024.0f);
	else
		Log("          Data : %11.0f bytes\n", (double)g_transfer_data_bytes);
}



// =====================================================================================
//  Patch pairs proven visible in bulk
//      BuildVisLeafs traces one ray per pair of patches. The patches of one face
//      in one leaf all test the same target faces, so the rays from such a group
//      to one target face run between two small boxes: around the group's
//      origins and around the target face's. When TestBeamClear proves every
//      segment between the boxes unoccluded, or every one of them blocked, no
//      pair of them needs its ray (BeamRayBlocked). The per-pair tests around
//      the ray (planes, PVS, opaque entities) still run.
// =====================================================================================
static std::vector<double> s_facepatchbox;              // 8 corners per face: its patch origins
static std::vector<int> s_facepatchcount;

static void     PatchOriginBox(const patch_t* const* patches, int n, double* box)
{
    double lo[3] = {1e30, 1e30, 1e30}, hi[3] = {-1e30, -1e30, -1e30};
    for (int i = 0; i < n; i++)
    {
        for (int k = 0; k < 3; k++)
        {
            lo[k] = qmin (lo[k], (double)patches[i]->origin[k]);
            hi[k] = qmax (hi[k], (double)patches[i]->origin[k]);
        }
    }
    for (int k = 0; k < 3; k++)
    {
        const double pad = 0.01 + 1e-6 * qmax (fabs (lo[k]), fabs (hi[k]));
        lo[k] -= pad;
        hi[k] += pad;
    }
    for (int c = 0; c < 8; c++)
    {
        box[c * 3 + 0] = (c & 1)? hi[0]: lo[0];
        box[c * 3 + 1] = (c & 2)? hi[1]: lo[1];
        box[c * 3 + 2] = (c & 4)? hi[2]: lo[2];
    }
}

void            BuildFacePatchBoxes()
{
    s_facepatchbox.assign ((size_t)g_numfaces * 24, 0.0);
    s_facepatchcount.assign (g_numfaces, 0);
    std::vector<const patch_t*> list;
    for (int facenum = 0; facenum < g_numfaces; facenum++)
    {
        list.clear ();
        for (const patch_t* p = g_face_patches[facenum]; p; p = p->next)
        {
            list.push_back (p);
        }
        s_facepatchcount[facenum] = (int)list.size ();
        if (!list.empty ())
        {
            PatchOriginBox (list.data (), (int)list.size (), &s_facepatchbox[(size_t)facenum * 24]);
        }
    }
}

void            FreeFacePatchBoxes()
{
    std::vector<double> ().swap (s_facepatchbox);
    std::vector<int> ().swap (s_facepatchcount);
}

void            PatchGroupBox(const patch_t* const* patches, int n, double box[8][3])
{
    PatchOriginBox (patches, n, &box[0][0]);
}

// A proof costs about as much as a handful of rays; below this many pairs
// between a group and a face it cannot pay for itself.
#define PAIRBEAM_MINPAIRS 8

signed char     PatchGroupFaceState(int groupsize, int facenum)
{
    return groupsize * s_facepatchcount[facenum] >= PAIRBEAM_MINPAIRS? BEAM_UNTRIED: BEAM_MIXED;
}

const double (*FacePatchBox(int facenum))[3]
{
    return (const double (*)[3])&s_facepatchbox[(size_t)facenum * 24];
}
