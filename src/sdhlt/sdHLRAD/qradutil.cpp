#include "qrad.h"
#include <atomic>
#include <memory>
#include <mutex>

static dplane_t backplanes[MAX_MAP_PLANES];

dleaf_t*		PointInLeaf_Worst_r(int nodenum, const vec3_t point)
{
	vec_t			dist;
	dnode_t*		node;
	dplane_t*		plane;

	while (nodenum >= 0)
	{
		node = &g_dnodes[nodenum];
		plane = &g_dplanes[node->planenum];
		if (plane->type < plane_anyx)
		{
			const int axis = plane->type;
			dist = point[axis] * plane->normal[axis] - plane->dist;
		}
		else
		{
			dist = DotProduct(point, plane->normal) - plane->dist;
		}
		if (dist > HUNT_WALL_EPSILON)
		{
			nodenum = node->children[0];
		}
		else if (dist < -HUNT_WALL_EPSILON)
		{
			nodenum = node->children[1];
		}
		else
		{
			dleaf_t* result[2];
			result[0] = PointInLeaf_Worst_r(node->children[0], point);
			result[1] = PointInLeaf_Worst_r(node->children[1], point);
			if (result[0] == g_dleafs || result[0]->contents == CONTENTS_SOLID)
				return result[0];
			if (result[1] == g_dleafs || result[1]->contents == CONTENTS_SOLID)
				return result[1];
			if (result[0]->contents == CONTENTS_SKY)
				return result[0];
			if (result[1]->contents == CONTENTS_SKY)
				return result[1];
			if (result[0]->contents == result[1]->contents)
				return result[0];
			return g_dleafs;
		}
	}

	return &g_dleafs[-nodenum - 1];
}
static int		FindDnodeForBounds(const vec3_t mins, const vec3_t maxs, vec_t margin)
{
	int nodenum = 0;
	while (nodenum >= 0)
	{
		const dnode_t* node = &g_dnodes[nodenum];
		const dplane_t* plane = &g_dplanes[node->planenum];
		double lo, hi;
		if (plane->type < plane_anyx)
		{
			const int axis = plane->type;
			const double s = plane->normal[axis];
			lo = (s > 0.0 ? mins[axis] : maxs[axis]) * s - plane->dist;
			hi = (s > 0.0 ? maxs[axis] : mins[axis]) * s - plane->dist;
		}
		else
		{
			const double nx = plane->normal[0], ny = plane->normal[1], nz = plane->normal[2];
			lo = (nx > 0.0 ? mins[0] : maxs[0]) * nx
			   + (ny > 0.0 ? mins[1] : maxs[1]) * ny
			   + (nz > 0.0 ? mins[2] : maxs[2]) * nz - plane->dist;
			hi = (nx > 0.0 ? maxs[0] : mins[0]) * nx
			   + (ny > 0.0 ? maxs[1] : mins[1]) * ny
			   + (nz > 0.0 ? maxs[2] : mins[2]) * nz - plane->dist;
		}
		if (lo > margin)
			nodenum = node->children[0];
		else if (hi < -margin)
			nodenum = node->children[1];
		else
			break;
	}
	return nodenum;
}
dleaf_t*		PointInLeaf_Worst(const vec3_t point)
{
	return PointInLeaf_Worst_r(0, point);
}
dleaf_t*        PointInLeaf(const vec3_t point)
{
    int             nodenum;
    vec_t           dist;
    dnode_t*        node;
    dplane_t*       plane;

    nodenum = 0;
    while (nodenum >= 0)
    {
        node = &g_dnodes[nodenum];
        plane = &g_dplanes[node->planenum];
        if (plane->type < plane_anyx)
        {
            const int axis = plane->type;
            dist = point[axis] * plane->normal[axis] - plane->dist;
        }
        else
        {
            dist = DotProduct(point, plane->normal) - plane->dist;
        }
        if (dist >= 0.0)
        {
            nodenum = node->children[0];
        }
        else
        {
            nodenum = node->children[1];
        }
    }

    return &g_dleafs[-nodenum - 1];
}

/*
 * ==============
 * PatchPlaneDist
 * Fixes up patch planes for brush models with an origin brush
 * ==============
 */
vec_t           PatchPlaneDist(const patch_t* const patch)
{
    const dplane_t* plane = getPlaneFromFaceNumber(patch->faceNumber);

    return plane->dist + DotProduct(g_face_offset[patch->faceNumber], plane->normal);
}

void            MakeBackplanes()
{
    int             i;

    for (i = 0; i < g_numplanes; i++)
    {
        backplanes[i].dist = -g_dplanes[i].dist;
        VectorSubtract(vec3_origin, g_dplanes[i].normal, backplanes[i].normal);
    }
}

const dplane_t* getPlaneFromFace(const dface_t* const face)
{
    if (!face)
    {
        Error("getPlaneFromFace() face was NULL\n");
    }

    if (face->side)
    {
        return &backplanes[face->planenum];
    }
    else
    {
        return &g_dplanes[face->planenum];
    }
}

const dplane_t* getPlaneFromFaceNumber(const unsigned int faceNumber)
{
    dface_t*        face = &g_dfaces[faceNumber];

    if (face->side)
    {
        return &backplanes[face->planenum];
    }
    else
    {
        return &g_dplanes[face->planenum];
    }
}

// Returns plane adjusted for face offset (for origin brushes, primarily used in the opaque code)
void getAdjustedPlaneFromFaceNumber(unsigned int faceNumber, dplane_t* plane)
{
    dface_t*        face = &g_dfaces[faceNumber];
    const vec_t*    face_offset = g_face_offset[faceNumber];

    plane->type = (planetypes)0;
    
    if (face->side)
    {
        vec_t dist;

        VectorCopy(backplanes[face->planenum].normal, plane->normal);
        dist = DotProduct(plane->normal, face_offset);
        plane->dist = backplanes[face->planenum].dist + dist;
    }
    else
    {
        vec_t dist;

        VectorCopy(g_dplanes[face->planenum].normal, plane->normal);
        dist = DotProduct(plane->normal, face_offset);
        plane->dist = g_dplanes[face->planenum].dist + dist;
    }
}

// Will modify the plane with the new dist
void            TranslatePlane(dplane_t* plane, const vec_t* delta)
{
	plane->dist += DotProduct (plane->normal, delta);
}

static dleaf_t* HuntForWorldFromNode(int bsp_root, vec_t* point, const vec_t* plane_offset, const dplane_t* plane, int hunt_size, vec_t hunt_scale, vec_t hunt_offset)
{
    dleaf_t*        leaf;
    int             x, y, z;
    int             a;

    vec3_t          current_point;
    vec3_t          original_point;

    vec3_t          best_point;
    dleaf_t*        best_leaf = NULL;
    vec_t           best_dist = 99999999.0;

    vec3_t          scales;

    dplane_t        new_plane = *plane;


    scales[0] = 0.0;
    scales[1] = -hunt_scale;
    scales[2] = hunt_scale;

    VectorCopy(point, best_point);
    VectorCopy(point, original_point);

    TranslatePlane(&new_plane, plane_offset);


	for (a = 0; a < hunt_size; a++)
    {
        for (x = 0; x < 3; x++)
        {
            current_point[0] = original_point[0] + (scales[x % 3] * a);
            for (y = 0; y < 3; y++)
            {
                current_point[1] = original_point[1] + (scales[y % 3] * a);
                for (z = 0; z < 3; z++)
                {
					if (a == 0)
					{
						if (x || y || z)
							continue;
					}
                    vec3_t          delta;
                    vec_t           dist;

                    current_point[2] = original_point[2] + (scales[z % 3] * a);

                    SnapToPlane(&new_plane, current_point, hunt_offset);
                    VectorSubtract(current_point, original_point, delta);
                    dist = DotProduct(delta, delta);

					{
						int ox;
						for (ox = 0; ox < g_opaque_face_count; ox++)
						{
							if (TestPointOpaque (g_opaque_face_list[ox].modelnum, g_opaque_face_list[ox].origin, g_opaque_face_list[ox].block, current_point))
								break;
						}
						if (ox < g_opaque_face_count)
							continue;
					}
                    if (dist < best_dist)
                    {
                        if ((leaf = PointInLeaf_Worst_r(bsp_root, current_point)) != g_dleafs)
                        {
                            if ((leaf->contents != CONTENTS_SKY) && (leaf->contents != CONTENTS_SOLID))
                            {
                                if (x || y || z)
                                {
                                    //dist = best_dist;
									best_dist = dist;
                                    best_leaf = leaf;
                                    VectorCopy(current_point, best_point);
                                    continue;
                                }
                                else
                                {
                                    VectorCopy(current_point, point);
                                    return leaf;
                                }
                            }
                        }
                    }
                }
            }
        }
        if (best_leaf)
        {
            break;
        }
    }

    VectorCopy(best_point, point);
    return best_leaf;
}

// HuntForWorld will never return CONTENTS_SKY or CONTENTS_SOLID leafs
dleaf_t*        HuntForWorld(vec_t* point, const vec_t* plane_offset, const dplane_t* plane, int hunt_size, vec_t hunt_scale, vec_t hunt_offset)
{
    return HuntForWorldFromNode(0, point, plane_offset, plane, hunt_size, hunt_scale, hunt_offset);
}

// ApplyMatrix: (x y z 1)T -> matrix * (x y z 1)T
void ApplyMatrix (const matrix_t &m, const vec3_t in, vec3_t &out)
{
	int i;

	hlassume (&in[0] != &out[0], assume_first);
	VectorCopy (m.v[3], out);
	for (i = 0; i < 3; i++)
	{
		VectorMA (out, in[i], m.v[i], out);
	}
}

// ApplyMatrixOnPlane: (x y z -dist) -> (x y z -dist) * matrix
void ApplyMatrixOnPlane (const matrix_t &m_inverse, const vec3_t in_normal, vec_t in_dist, vec3_t &out_normal, vec_t &out_dist)
	// out_normal is not normalized
{
	int i;
	
	hlassume (&in_normal[0] != &out_normal[0], assume_first);
	for (i = 0; i < 3; i++)
	{
		out_normal[i] = DotProduct (in_normal, m_inverse.v[i]);
	}
	out_dist = - (DotProduct (in_normal, m_inverse.v[3]) - in_dist);
}

void MultiplyMatrix (const matrix_t &m_left, const matrix_t &m_right, matrix_t &m)
	// The following two processes are equivalent:
	//  1) ApplyMatrix (m1, v_in, v_temp), ApplyMatrix (m2, v_temp, v_out);
	//  2) MultiplyMatrix (m2, m1, m), ApplyMatrix (m, v_in, v_out);
{
	int i, j;
	const vec_t lastrow[4] = {0, 0, 0, 1};
	
	hlassume (&m != &m_left && &m != &m_right, assume_first);
	for (i = 0; i < 3; i++)
	{
		for (j = 0; j < 4; j++)
		{
			m.v[j][i] = m_left.v[0][i] * m_right.v[j][0]
					  + m_left.v[1][i] * m_right.v[j][1]
					  + m_left.v[2][i] * m_right.v[j][2]
					  + m_left.v[3][i] * lastrow[j];
		}
	}
}

matrix_t MultiplyMatrix (const matrix_t &m_left, const matrix_t &m_right)
{
	matrix_t m;

	MultiplyMatrix (m_left, m_right, m);
	return m;
}

void MatrixForScale (const vec3_t center, vec_t scale, matrix_t &m)
{
	int i;

	for (i = 0; i < 3; i++)
	{
		VectorClear (m.v[i]);
		m.v[i][i] = scale;
	}
	VectorScale (center, 1 - scale, m.v[3]);
}

matrix_t MatrixForScale (const vec3_t center, vec_t scale)
{
	matrix_t m;

	MatrixForScale (center, scale, m);
	return m;
}

vec_t CalcMatrixSign (const matrix_t &m)
{
	vec3_t v;

	CrossProduct (m.v[0], m.v[1], v);
	return DotProduct (v, m.v[2]);
}

void TranslateWorldToTex (int facenum, matrix_t &m)
	// without g_face_offset
{
	dface_t *f;
	texinfo_t *ti;
	const dplane_t *fp;
	int i;

	f = &g_dfaces[facenum];
	ti = &g_texinfo[f->texinfo];
	fp = getPlaneFromFace (f);
	for (i = 0; i < 3; i++)
	{
		m.v[i][0] = ti->vecs[0][i];
		m.v[i][1] = ti->vecs[1][i];
		m.v[i][2] = fp->normal[i];
	}
	m.v[3][0] = ti->vecs[0][3];
	m.v[3][1] = ti->vecs[1][i];
	m.v[3][2] = -fp->dist;
}

bool InvertMatrix (const matrix_t &m, matrix_t &m_inverse)
{
	double texplanes[2][4];
	double faceplane[4];
	int i;
	double texaxis[2][3];
	double normalaxis[3];
	double det, sqrlen1, sqrlen2, sqrlen3;
	double texorg[3];

	for (i = 0; i < 4; i++)
	{
		texplanes[0][i] = m.v[i][0];
		texplanes[1][i] = m.v[i][1];
		faceplane[i] = m.v[i][2];
	}

	sqrlen1 = DotProduct (texplanes[0], texplanes[0]);
	sqrlen2 = DotProduct (texplanes[1], texplanes[1]);
	sqrlen3 = DotProduct (faceplane, faceplane);
	if (sqrlen1 <= NORMAL_EPSILON * NORMAL_EPSILON || sqrlen2 <= NORMAL_EPSILON * NORMAL_EPSILON || sqrlen3 <= NORMAL_EPSILON * NORMAL_EPSILON)
		// s gradient, t gradient or face normal is too close to 0
	{
		return false;
	}

	CrossProduct (texplanes[0], texplanes[1], normalaxis);
	det = DotProduct (normalaxis, faceplane);
	if (det * det <= sqrlen1 * sqrlen2 * sqrlen3 * NORMAL_EPSILON * NORMAL_EPSILON)
		// s gradient, t gradient and face normal are coplanar
	{
		return false;
	}
	VectorScale (normalaxis, 1 / det, normalaxis);

	CrossProduct (texplanes[1], faceplane, texaxis[0]);
	VectorScale (texaxis[0], 1 / det, texaxis[0]);

	CrossProduct (faceplane, texplanes[0], texaxis[1]);
	VectorScale (texaxis[1], 1 / det, texaxis[1]);

	VectorScale (normalaxis, -faceplane[3], texorg);
	VectorMA (texorg, -texplanes[0][3], texaxis[0], texorg);
	VectorMA (texorg, -texplanes[1][3], texaxis[1], texorg);
	
	VectorCopy (texaxis[0], m_inverse.v[0]);
	VectorCopy (texaxis[1], m_inverse.v[1]);
	VectorCopy (normalaxis, m_inverse.v[2]);
	VectorCopy (texorg, m_inverse.v[3]);
	return true;
}

typedef struct
{
	bool valid;
	bool nudged;
	vec_t best_s; // FindNearestPosition will return this value
	vec_t best_t;
	vec3_t pos; // with DEFAULT_HUNT_OFFSET
}
position_t;

// Size of potision_t (21) * positions per sample (9) * max number of samples (max AllocBlock (64) * 128 * 128)
//   = 200MB of RAM
// But they are freed before BuildVisLeafs, so it's not a problem.

struct texedge_exact_t
{
	vec_t nx;
	vec_t ny;
	vec_t p0_dot;
	vec_t len_sq;
};

typedef struct
{
	bool valid;
	int facenum;
	vec3_t face_offset;
	vec3_t face_centroid;
	matrix_t worldtotex;
	matrix_t textoworld;
	Winding *facewinding;
	dplane_t faceplane;
	Winding *facewindingwithoffset;
	dplane_t faceplanewithoffset;
	Winding *texwinding;
	dplane_t texplane; // (0, 0, 1, 0) or (0, 0, -1, 0)
	vec3_t texcentroid;
	vec3_t start; // s_start, t_start, 0
	vec3_t step; // s_step, t_step, 0
	int w; // number of s
	int h; // number of t
	position_t *grid; // [h][w]
	int num_texedges_exact;
	texedge_exact_t texedges_exact[16];
}
positionmap_t;

static positionmap_t g_face_positions[MAX_MAP_FACES];

struct faceedge3d_t
{
	vec3_t normal;
	vec_t p0_dot;
	vec_t limit_sq;
};

static inline bool PointInPrecompFaceNoEdge (const faceedge3d_t *edges, int num_edges, const vec3_t point)
{
	for (int x = 0; x < num_edges; x++)
	{
		const vec_t dist = DotProduct (point, edges[x].normal) - edges[x].p0_dot;
		if (dist < 0.0 || dist * dist <= edges[x].limit_sq)
		{
			return false;
		}
	}
	return true;
}

static bool IsPositionValid (positionmap_t *map, const vec3_t &pos_st, vec3_t &pos_out, int bsp_root = 0, const faceedge3d_t *edges3d = NULL, int num_edges3d = 0, bool usephongnormal = true, bool doedgetest = true, int hunt_size = 2, vec_t hunt_scale = 0.2)
{
	vec3_t pos;
	vec3_t pos_normal;
	vec_t hunt_offset;

	ApplyMatrix (map->textoworld, pos_st, pos);
	VectorAdd (pos, map->face_offset, pos);
	if (usephongnormal)
	{
		GetPhongNormal (map->facenum, pos, pos_normal);
	}
	else
	{
		VectorCopy (map->faceplanewithoffset.normal, pos_normal);
	}
	VectorMA (pos, DEFAULT_HUNT_OFFSET, pos_normal, pos);

	hunt_offset = DotProduct (pos, map->faceplanewithoffset.normal) - map->faceplanewithoffset.dist; // might be smaller than DEFAULT_HUNT_OFFSET

	// push the point 0.2 units around to avoid walls
	if (!HuntForWorldFromNode (bsp_root, pos, vec3_origin, &map->faceplanewithoffset, hunt_size, hunt_scale, hunt_offset))
	{
		return false;
	}

	const bool inside_edge = (edges3d && num_edges3d > 0)
		? PointInPrecompFaceNoEdge (edges3d, num_edges3d, pos)
		: point_in_winding_noedge (*map->facewindingwithoffset, map->faceplanewithoffset, pos, DEFAULT_EDGE_WIDTH);

	if (doedgetest && !inside_edge)
	{
		// if the sample has gone beyond face boundaries, be careful that it hasn't passed a wall
		vec3_t test;
		vec3_t transparency;
		int opaquestyle;

		VectorCopy (pos, test);
		snap_to_winding_noedge (*map->facewindingwithoffset, map->faceplanewithoffset, test, DEFAULT_EDGE_WIDTH, 4 * DEFAULT_EDGE_WIDTH);

		if (!HuntForWorldFromNode (bsp_root, test, vec3_origin, &map->faceplanewithoffset, hunt_size, hunt_scale, hunt_offset))
		{
			return false;
		}

		if (TestLine (pos, test) != CONTENTS_EMPTY)
		{
			return false;
		}

		if (TestSegmentAgainstOpaqueList (pos, test
				, transparency
				, opaquestyle
				) == true
			|| opaquestyle != -1
			)
		{
			return false;
		}
	}

	VectorCopy (pos, pos_out);
	return true;
}

struct texedge2d_t
{
	vec_t nx;
	vec_t ny;
	vec_t dist;
};

static void CalcSinglePosition (positionmap_t *map, int is, int it, const texedge2d_t *edges, int num_edges, int bsp_root, const faceedge3d_t *edges3d, int num_edges3d)
{
	position_t *p;
	vec_t smin, smax, tmin, tmax;
	dplane_t clipplanes[4];
	const vec3_t v_s = {1, 0, 0};
	const vec3_t v_t = {0, 1, 0};
	Winding *zone;

	p = &map->grid[is + map->w * it];
	smin = map->start[0] + is * map->step[0];
	smax = map->start[0] + (is + 1) * map->step[0];
	tmin = map->start[1] + it * map->step[1];
	tmax = map->start[1] + (it + 1) * map->step[1];

	p->nudged = true; // it's nudged unless it can get its position directly from its s,t

	// Exact 2D half-space classification against map->texwinding:
	// - Strictly outside any edge: zone is guaranteed empty (no Winding alloc/clip).
	// - Strictly inside all edges: zone is the exact cell rectangle and original_st
	//   is at its center, so snap_to_winding is an identity operation.
	if (num_edges > 0)
	{
		const vec_t margin = 0.05;
		bool strictly_inside = true;
		for (int e = 0; e < num_edges; e++)
		{
			const vec_t nx = edges[e].nx;
			const vec_t ny = edges[e].ny;
			const vec_t d = edges[e].dist;
			const vec_t max_dot = (nx > 0 ? nx * smax : nx * smin) + (ny > 0 ? ny * tmax : ny * tmin) - d;
			if (max_dot < -margin)
			{
				p->valid = false;
				return;
			}
			if (strictly_inside)
			{
				const vec_t min_dot = (nx > 0 ? nx * smin : nx * smax) + (ny > 0 ? ny * tmin : ny * tmax) - d;
				if (min_dot <= margin)
				{
					strictly_inside = false;
				}
			}
		}

		if (strictly_inside)
		{
			vec3_t original_st;
			original_st[0] = map->start[0] + (is + 0.5) * map->step[0];
			original_st[1] = map->start[1] + (it + 0.5) * map->step[1];
			original_st[2] = 0.0;

			if (IsPositionValid (map, original_st, p->pos, bsp_root, edges3d, num_edges3d))
			{
				p->valid = true;
				p->nudged = false;
				p->best_s = original_st[0];
				p->best_t = original_st[1];
				return;
			}
		}
	}

	VectorScale (v_s,  1, clipplanes[0].normal); clipplanes[0].dist =  smin;
	VectorScale (v_s, -1, clipplanes[1].normal); clipplanes[1].dist = -smax;
	VectorScale (v_t,  1, clipplanes[2].normal); clipplanes[2].dist =  tmin;
	VectorScale (v_t, -1, clipplanes[3].normal); clipplanes[3].dist = -tmax;

	Winding zone_obj (*map->texwinding);
	zone = &zone_obj;
	for (int x = 0; x < 4 && zone->m_NumPoints > 0; x++)
	{
		zone->Clip (clipplanes[x], false);
	}
	if (zone->m_NumPoints == 0)
	{
		p->valid = false;
	}
	else
	{
		vec3_t original_st;
		vec3_t test_st;

		original_st[0] = map->start[0] + (is + 0.5) * map->step[0];
		original_st[1] = map->start[1] + (it + 0.5) * map->step[1];
		original_st[2] = 0.0;

		p->valid = false;

		if (!p->valid)
		{
			VectorCopy (original_st, test_st);
			snap_to_winding (*zone, map->texplane, test_st);

			if (IsPositionValid (map, test_st, p->pos, bsp_root, edges3d, num_edges3d))
			{
				p->valid = true;
				p->nudged = false;
				p->best_s = test_st[0];
				p->best_t = test_st[1];
			}
		}
		
		if (!p->valid)
		{
			zone->getCenter (test_st);
			if (IsPositionValid (map, test_st, p->pos, bsp_root, edges3d, num_edges3d))
			{
				p->valid = true;
				p->best_s = test_st[0];
				p->best_t = test_st[1];
			}
		}

		if (!p->valid
			&& !g_fastmode
			)
		{
			const int numnudges = 12;
			vec3_t nudgelist[numnudges] = {{0.1, 0, 0}, {-0.1, 0, 0}, {0, 0.1, 0}, {0, -0.1, 0},
										   {0.3, 0, 0}, {-0.3, 0, 0}, {0, 0.3, 0}, {0, -0.3, 0},
										   {0.3, 0.3, 0}, {-0.3, 0.3, 0}, {-0.3, -0.3, 0}, {0.3, -0.3, 0}};

			for (int i = 0; i < numnudges; i++)
			{
				VectorMultiply (nudgelist[i], map->step, test_st);
				VectorAdd (test_st, original_st, test_st);
				snap_to_winding (*zone, map->texplane, test_st);

				if (IsPositionValid (map, test_st, p->pos, bsp_root, edges3d, num_edges3d))
				{
					p->valid = true;
					p->best_s = test_st[0];
					p->best_t = test_st[1];
					break;
				}
			}
		}
	}
}

static void BuildFacePositions (int facenum)
	// this function must be called after g_face_offset and g_face_centroids and g_edgeshare have been calculated
{
	dface_t *f;
	positionmap_t *map;
	texinfo_t *ti;
	vec3_t v;
	const vec3_t v_up = {0, 0, 1};
	vec_t density;
	vec_t texmins[2], texmaxs[2];
	int imins[2], imaxs[2];
	int is, it;
	int x;
	int k;

	f = &g_dfaces[facenum];
	map = &g_face_positions[facenum];
	map->valid = true;
	map->facenum = facenum;
	map->facewinding = NULL;
	map->facewindingwithoffset = NULL;
	map->texwinding = NULL;
	map->grid = NULL;
	map->num_texedges_exact = 0;
	
	ti = &g_texinfo[f->texinfo];
	if (ti->flags & TEX_SPECIAL)
	{
		map->valid = false;
		return;
	}

	VectorCopy (g_face_offset[facenum], map->face_offset);
	VectorCopy (g_face_centroids[facenum], map->face_centroid);
	TranslateWorldToTex (facenum, map->worldtotex);
	if (!InvertMatrix (map->worldtotex, map->textoworld))
	{
		map->valid = false;
		return;
	}
	
	map->facewinding = new Winding (*f);
	map->faceplane = *getPlaneFromFace (f);
	map->facewindingwithoffset = new Winding (map->facewinding->m_NumPoints);
	for (x = 0; x < map->facewinding->m_NumPoints; x++)
	{
		VectorAdd (map->facewinding->m_Points[x], map->face_offset, map->facewindingwithoffset->m_Points[x]);
	}
	map->faceplanewithoffset = map->faceplane;
	map->faceplanewithoffset.dist = map->faceplane.dist + DotProduct (map->face_offset, map->faceplane.normal);

	map->texwinding = new Winding (map->facewinding->m_NumPoints);
	for (x = 0; x < map->facewinding->m_NumPoints; x++)
	{
		ApplyMatrix (map->worldtotex, map->facewinding->m_Points[x], map->texwinding->m_Points[x]);
		map->texwinding->m_Points[x][2] = 0.0;
	}
	map->texwinding->RemoveColinearPoints ();
	VectorCopy (v_up, map->texplane.normal);
	if (CalcMatrixSign (map->worldtotex) < 0.0)
	{
		map->texplane.normal[2] *= -1;
	}
	map->texplane.dist = 0.0;
	if (map->texwinding->m_NumPoints == 0)
	{
		delete map->facewinding;
		map->facewinding = NULL;
		delete map->facewindingwithoffset;
		map->facewindingwithoffset = NULL;
		delete map->texwinding;
		map->texwinding = NULL;
		map->valid = false;
		return;
	}
	VectorSubtract (map->face_centroid, map->face_offset, v);
	ApplyMatrix (map->worldtotex, v, map->texcentroid);
	map->texcentroid[2] = 0.0;

	for (x = 0; x < map->texwinding->m_NumPoints; x++)
	{
		for (k = 0; k < 2; k++)
		{
			if (x == 0 || map->texwinding->m_Points[x][k] < texmins[k])
				texmins[k] = map->texwinding->m_Points[x][k];
			if (x == 0 || map->texwinding->m_Points[x][k] > texmaxs[k])
				texmaxs[k] = map->texwinding->m_Points[x][k];
		}
	}
	density = 3.0;
	if (g_fastmode)
	{
		density = 1.0;
	}
	map->step[0] = (vec_t)TEXTURE_STEP / density;
	map->step[1] = (vec_t)TEXTURE_STEP / density;
	map->step[2] = 1.0;
	for (k = 0; k < 2; k++)
	{
		imins[k] = (int)floor (texmins[k] / map->step[k] + 0.5 - ON_EPSILON);
		imaxs[k] = (int)ceil (texmaxs[k] / map->step[k] - 0.5 + ON_EPSILON);
	}
	map->start[0] = (imins[0] - 0.5) * map->step[0];
	map->start[1] = (imins[1] - 0.5) * map->step[1];
	map->start[2] = 0.0;
	map->w = imaxs[0] - imins[0] + 1;
	map->h = imaxs[1] - imins[1] + 1;
	if (map->w <= 0 || map->h <= 0 || (double)map->w * (double)map->h > 99999999)
	{
		delete map->facewinding;
		map->facewinding = NULL;
		delete map->facewindingwithoffset;
		map->facewindingwithoffset = NULL;
		delete map->texwinding;
		map->texwinding = NULL;
		map->valid = false;
		return;
	}

	map->grid = (position_t *)malloc (map->w * map->h * sizeof (position_t));
	hlassume (map->grid != NULL, assume_NoMemory);

	texedge2d_t edges_buf[MAX_POINTS_ON_WINDING];
	int num_edges = 0;
	if (map->texwinding->m_NumPoints >= 3 && map->texwinding->m_NumPoints <= MAX_POINTS_ON_WINDING)
	{
		const int npts = map->texwinding->m_NumPoints;
		vec_t cx = 0.0, cy = 0.0;
		for (x = 0; x < npts; x++)
		{
			cx += map->texwinding->m_Points[x][0];
			cy += map->texwinding->m_Points[x][1];
		}
		cx /= (vec_t)npts;
		cy /= (vec_t)npts;

		bool ok = true;
		for (x = 0; x < npts; x++)
		{
			const vec_t *p0 = map->texwinding->m_Points[x];
			const vec_t *p1 = map->texwinding->m_Points[(x + 1) % npts];
			const vec_t dx = p1[0] - p0[0];
			const vec_t dy = p1[1] - p0[1];
			const vec_t len = sqrt (dx * dx + dy * dy);
			if (len <= ON_EPSILON)
			{
				ok = false;
				break;
			}
			vec_t nx = -dy / len;
			vec_t ny = dx / len;
			vec_t d = nx * p0[0] + ny * p0[1];
			const vec_t cdist = nx * cx + ny * cy - d;
			if (fabs (cdist) <= ON_EPSILON)
			{
				ok = false;
				break;
			}
			if (cdist < 0.0)
			{
				nx = -nx;
				ny = -ny;
				d = -d;
			}
			edges_buf[x].nx = nx;
			edges_buf[x].ny = ny;
			edges_buf[x].dist = d;
		}
		if (ok)
		{
			num_edges = npts;
		}
	}

	if (map->texwinding->m_NumPoints >= 3 && map->texwinding->m_NumPoints <= 16)
	{
		const int npts = (int)map->texwinding->m_NumPoints;
		const vec_t pz = map->texplane.normal[2];
		for (x = 0; x < npts; x++)
		{
			const vec_t *p0 = map->texwinding->m_Points[x];
			const vec_t *p1 = map->texwinding->m_Points[(x + 1) % npts];
			const vec_t dx = p1[0] - p0[0];
			const vec_t dy = p1[1] - p0[1];
			// CrossProduct((dx, dy, 0), (0, 0, pz)) = (dy * pz, -dx * pz, 0)
			const vec_t nx = dy * pz;
			const vec_t ny = -dx * pz;
			map->texedges_exact[x].nx = nx;
			map->texedges_exact[x].ny = ny;
			map->texedges_exact[x].p0_dot = p0[0] * nx + p0[1] * ny;
			map->texedges_exact[x].len_sq = nx * nx + ny * ny;
		}
		map->num_texedges_exact = npts;
	}

	faceedge3d_t edges3d_buf[MAX_POINTS_ON_WINDING];
	int num_edges3d = 0;
	vec3_t face_mins = { 1e30f, 1e30f, 1e30f }, face_maxs = { -1e30f, -1e30f, -1e30f };
	if (map->facewindingwithoffset->m_NumPoints >= 3 && map->facewindingwithoffset->m_NumPoints <= MAX_POINTS_ON_WINDING)
	{
		const Winding &fw = *map->facewindingwithoffset;
		const int nf = (int)fw.m_NumPoints;
		for (x = 0; x < nf; x++)
		{
			for (k = 0; k < 3; k++)
			{
				if (fw.m_Points[x][k] < face_mins[k]) face_mins[k] = fw.m_Points[x][k];
				if (fw.m_Points[x][k] > face_maxs[k]) face_maxs[k] = fw.m_Points[x][k];
			}
			vec3_t delta;
			VectorSubtract (fw.m_Points[(x + 1) % nf], fw.m_Points[x], delta);
			CrossProduct (delta, map->faceplanewithoffset.normal, edges3d_buf[x].normal);
			edges3d_buf[x].p0_dot = DotProduct (fw.m_Points[x], edges3d_buf[x].normal);
			edges3d_buf[x].limit_sq = DEFAULT_EDGE_WIDTH * DEFAULT_EDGE_WIDTH * DotProduct (edges3d_buf[x].normal, edges3d_buf[x].normal);
		}
		num_edges3d = nf;
	}
	int bsp_root = 0;
	if (num_edges3d > 0)
	{
		// Cover DEFAULT_HUNT_OFFSET + SnapToPlane + hunt_size*hunt_scale + snap_to_winding_noedge shift
		const vec_t pad = DEFAULT_HUNT_OFFSET + 4.0f * DEFAULT_EDGE_WIDTH + 2.0f;
		for (k = 0; k < 3; k++)
		{
			face_mins[k] -= pad;
			face_maxs[k] += pad;
		}
		bsp_root = FindDnodeForBounds (face_mins, face_maxs, HUNT_WALL_EPSILON + 0.05f);
	}

	for (it = 0; it < map->h; it++)
	{
		for (is = 0; is < map->w; is++)
		{
			CalcSinglePosition (map, is, it, edges_buf, num_edges, bsp_root, edges3d_buf, num_edges3d);
		}
	}

	return;
}

// Only partial face-cache hits opt in. The vector and immutable maps are
// owned by RadWorld's phase; all workers join before the state is removed.
struct LazyFacePosition
{
    std::once_flag once;
    std::atomic<bool> ready{false};
};
static std::unique_ptr<LazyFacePosition[]> g_lazy_positions;
static std::atomic<int> g_lazy_positions_built{0};

void BeginLazyFacePositions ()
{
    g_lazy_positions.reset (new LazyFacePosition[g_numfaces]);
    g_lazy_positions_built.store (0, std::memory_order_relaxed);
}

void EndLazyFacePositions (bool completed_eager)
{
    if (completed_eager)
        Log ("  Position maps: completed remaining faces on CPU fallback\n");
    else
        Log ("  Position maps: materialized %d/%d faces on demand\n",
             g_lazy_positions_built.load (std::memory_order_relaxed), g_numfaces);
    g_lazy_positions.reset ();
}

void FindFacePositions (int facenum)
{
    if (!g_lazy_positions)
    {
        BuildFacePositions (facenum);
        return;
    }
    auto &state = g_lazy_positions[facenum];
    if (!state.ready.load (std::memory_order_acquire))
    {
        std::call_once (state.once, [&] {
            BuildFacePositions (facenum);
            g_lazy_positions_built.fetch_add (1, std::memory_order_relaxed);
            state.ready.store (true, std::memory_order_release);
        });
    }
}

static positionmap_t *PositionMapForFace (int facenum)
{
    if (g_lazy_positions)
        FindFacePositions (facenum);
    return &g_face_positions[facenum];
}

void FreePositionMaps ()
{
	if (g_drawsample)
	{
		char name[_MAX_PATH+20];
		sprintf (name, "%s_positions.pts", g_Mapname);
		Log ("Writing '%s' ...\n", name);
		FILE *f;
		f = fopen(name, "w");
		if (f)
		{
			const int pos_count = 15;
			const vec3_t pos[pos_count] = {{0,0,0},{1,0,0},{0,1,0},{-1,0,0},{0,-1,0},{1,0,0},{0,0,1},{-1,0,0},{0,0,-1},{0,-1,0},{0,0,1},{0,1,0},{0,0,-1},{1,0,0},{0,0,0}};
			int i, j, k;
			vec3_t v, dist;
			for (i = 0; i < g_numfaces; ++i)
			{
				positionmap_t *map = &g_face_positions[i];
				if (!map->valid)
				{
					continue;
				}
				for (j = 0; j < map->h * map->w; ++j)
				{
					if (!map->grid[j].valid)
					{
						continue;
					}
					VectorCopy (map->grid[j].pos, v);
					VectorSubtract (v, g_drawsample_origin, dist);
					if (DotProduct (dist, dist) < g_drawsample_radius * g_drawsample_radius)
					{
						for (k = 0; k < pos_count; ++k)
							fprintf (f, "%g %g %g\n", v[0]+pos[k][0], v[1]+pos[k][1], v[2]+pos[k][2]);
					}
				}
			}
			fclose(f);
			Log ("OK.\n");
		}
		else
			Log ("Error.\n");
	}
	for (int facenum = 0; facenum < g_numfaces; facenum++)
	{
		positionmap_t *map = &g_face_positions[facenum];
		if (map->valid)
		{
			delete map->facewinding;
			map->facewinding = NULL;
			delete map->facewindingwithoffset;
			map->facewindingwithoffset = NULL;
			delete map->texwinding;
			map->texwinding = NULL;
			free (map->grid);
			map->grid = NULL;
			map->valid = false;
		}
	}
}

bool FindPositionOnFaceFast (int facenum, vec_t s, vec_t t, vec3_t &pos, vec3_t &point_out, bool *nudged_out)
{
	const positionmap_t *map = PositionMapForFace (facenum);
	if (!map->valid)
	{
		return false;
	}
	int it0 = (int)floor ((t - map->start[1]) / map->step[1]);
	int is0 = (int)floor ((s - map->start[0]) / map->step[0]);
	int itmin = qmax (0, it0 - 1);
	int itmax = qmin (map->h - 1, it0 + 1);
	int ismin = qmax (0, is0 - 1);
	int ismax = qmin (map->w - 1, is0 + 1);

	bool found = false;
	bool best_nudged = true;
	int best_is = 0, best_it = 0;
	vec_t best_dist2 = 1e30f;
	for (int it = itmin; it <= itmax; it++)
	{
		const position_t *row = &map->grid[map->w * it];
		for (int is = ismin; is <= ismax; is++)
		{
			const position_t *p = &row[is];
			if (!p->valid)
				continue;
			vec_t ds = p->best_s - s;
			vec_t dt = p->best_t - t;
			vec_t d2 = ds * ds + dt * dt;
			if (!found ||
				(!p->nudged && best_nudged) ||
				(p->nudged == best_nudged && d2 < best_dist2))
			{
				found = true;
				best_is = is;
				best_it = it;
				best_dist2 = d2;
				best_nudged = p->nudged;
			}
		}
	}
	if (!found)
	{
		return false;
	}
	const position_t *p = &map->grid[best_is + map->w * best_it];
	VectorCopy (p->pos, pos);
	vec3_t tex = { p->best_s, p->best_t, 0.0 };
	ApplyMatrix (map->textoworld, tex, point_out);
	VectorAdd (point_out, map->face_offset, point_out);
	*nudged_out = p->nudged;
	return true;
}

static inline bool PointInTexNoEdgeFast (const positionmap_t *map, vec_t s, vec_t t, vec_t width)
{
	if (map->num_texedges_exact > 0)
	{
		const vec_t w2 = width * width;
		for (int x = 0; x < map->num_texedges_exact; x++)
		{
			const texedge_exact_t &e = map->texedges_exact[x];
			const vec_t dist = s * e.nx + t * e.ny - e.p0_dot;
			if (dist < 0.0 || dist * dist <= w2 * e.len_sq)
				return false;
		}
		return true;
	}
	vec3_t original_st = { s, t, 0.0 };
	return point_in_winding_noedge (*map->texwinding, map->texplane, original_st, width);
}

static inline bool PointInTexFast (const positionmap_t *map, vec_t s, vec_t t, vec_t eps)
{
	if (map->num_texedges_exact > 0)
	{
		const vec_t e2 = eps * eps;
		for (int x = 0; x < map->num_texedges_exact; x++)
		{
			const texedge_exact_t &e = map->texedges_exact[x];
			const vec_t dist = s * e.nx + t * e.ny - e.p0_dot;
			if (dist < 0.0 && dist * dist > e2 * e.len_sq)
				return false;
		}
		return true;
	}
	vec3_t original_st = { s, t, 0.0 };
	return point_in_winding (*map->texwinding, map->texplane, original_st, eps);
}

bool FindInteriorPositionFast (int facenum, vec_t s, vec_t t, vec3_t &pos, vec3_t &point_out)
{
	const positionmap_t *map = PositionMapForFace (facenum);
	if (!map->valid)
	{
		return false;
	}
	if (!PointInTexNoEdgeFast (map, s, t, 4 * ON_EPSILON))
	{
		return false;
	}
	int itmin = (int)ceil ((t - map->start[1] - 2 * ON_EPSILON) / map->step[1]) - 1;
	int itmax = (int)floor ((t - map->start[1] + 2 * ON_EPSILON) / map->step[1]);
	int ismin = (int)ceil ((s - map->start[0] - 2 * ON_EPSILON) / map->step[0]) - 1;
	int ismax = (int)floor ((s - map->start[0] + 2 * ON_EPSILON) / map->step[0]);
	itmin = qmax (0, itmin);
	itmax = qmin (itmax, map->h - 1);
	ismin = qmax (0, ismin);
	ismax = qmin (ismax, map->w - 1);

	// Common single-cell case: no distance comparison or sqrt needed.
	if (itmin == itmax && ismin == ismax)
	{
		const position_t *p = &map->grid[ismin + map->w * itmin];
		if (!p->valid || p->nudged)
			return false;
		VectorCopy (p->pos, pos);
		vec3_t tex = { p->best_s, p->best_t, 0.0 };
		ApplyMatrix (map->textoworld, tex, point_out);
		VectorAdd (point_out, map->face_offset, point_out);
		return true;
	}

	bool found = false;
	bool best_nudged = true;
	int best_is = 0, best_it = 0;
	vec_t best_dist = 0;
	for (int it = itmin; it <= itmax; it++)
	{
		for (int is = ismin; is <= ismax; is++)
		{
			const position_t *p = &map->grid[is + map->w * it];
			if (!p->valid)
				continue;
			if (found && p->nudged && !best_nudged)
				continue;
			const vec_t ds = p->best_s - s;
			const vec_t dt = p->best_t - t;
			const vec_t d = sqrt (ds * ds + dt * dt);
			if (!found ||
				(!p->nudged && best_nudged) ||
				(p->nudged == best_nudged && d < best_dist - 2 * ON_EPSILON))
			{
				found = true;
				best_is = is;
				best_it = it;
				best_dist = d;
				best_nudged = p->nudged;
			}
		}
	}
	if (!found || best_nudged)
	{
		return false;
	}
	const position_t *p = &map->grid[best_is + map->w * best_it];
	VectorCopy (p->pos, pos);
	vec3_t tex = { p->best_s, p->best_t, 0.0 };
	ApplyMatrix (map->textoworld, tex, point_out);
	VectorAdd (point_out, map->face_offset, point_out);
	return true;
}

bool GetFaceTexToWorld (int facenum, matrix_t &out)
{
	const positionmap_t *map = PositionMapForFace (facenum);
	if (!map->valid)
		return false;
	out = map->textoworld;
	return true;
}

bool FindNearestPosition (int facenum, const Winding *texwinding, const dplane_t &texplane, vec_t s, vec_t t, vec3_t &pos, vec_t *best_s, vec_t *best_t, vec_t *dist
							, bool *nudged
							)
{
	positionmap_t *map;
	vec3_t original_st;
	int x;
	int itmin, itmax, ismin, ismax;
	const vec3_t v_s = {1, 0, 0};
	const vec3_t v_t = {0, 1, 0};
	int is;
	int it;
	vec3_t v;
	bool found;
	int best_is;
	int best_it;
	vec_t best_dist;

	map = PositionMapForFace (facenum);
	if (!map->valid)
	{
		return false;
	}

	original_st[0] = s;
	original_st[1] = t;
	original_st[2] = 0.0;

	if (PointInTexFast (map, s, t, 4 * ON_EPSILON))
	{
		itmin = (int)ceil ((original_st[1] - map->start[1] - 2 * ON_EPSILON) / map->step[1]) - 1;
		itmax = (int)floor ((original_st[1] - map->start[1] + 2 * ON_EPSILON) / map->step[1]);
		ismin = (int)ceil ((original_st[0] - map->start[0] - 2 * ON_EPSILON) / map->step[0]) - 1;
		ismax = (int)floor ((original_st[0] - map->start[0] + 2 * ON_EPSILON) / map->step[0]);
		itmin = qmax (0, itmin);
		itmax = qmin (itmax, map->h - 1);
		ismin = qmax (0, ismin);
		ismax = qmin (ismax, map->w - 1);

		found = false;
		bool best_nudged = true;
		for (it = itmin; it <= itmax; it++)
		{
			const position_t *row = &map->grid[map->w * it];
			for (is = ismin; is <= ismax; is++)
			{
				const position_t *p = &row[is];
				if (!p->valid)
				{
					continue;
				}
				if (found && p->nudged && !best_nudged)
				{
					continue;
				}
				const vec_t ds = p->best_s - s;
				const vec_t dt = p->best_t - t;
				const vec_t d = sqrt (ds * ds + dt * dt);

				if (!found || 
					(!p->nudged && best_nudged) ||
					(p->nudged == best_nudged && d < best_dist - 2 * ON_EPSILON))
				{
					found = true;
					best_is = is;
					best_it = it;
					best_dist = d;
					best_nudged = p->nudged;
				}
			}
		}

		if (found)
		{
			position_t *p;

			p = &map->grid[best_is + map->w * best_it];
			VectorCopy (p->pos, pos);
			*best_s = p->best_s;
			*best_t = p->best_t;
			*dist = 0.0;
			*nudged = p->nudged;
			return true;
		}
	}
	*nudged = true;

	itmin = map->h;
	itmax = -1;
	ismin = map->w;
	ismax = -1;
	for (x = 0; x < texwinding->m_NumPoints; x++)
	{
		it = (int)floor ((texwinding->m_Points[x][1] - map->start[1] + 0.5 * ON_EPSILON) / map->step[1]);
		itmin = qmin (itmin, it);
		it = (int)ceil ((texwinding->m_Points[x][1] - map->start[1] - 0.5 * ON_EPSILON) / map->step[1]) - 1;
		itmax = qmax (it, itmax);
		is = (int)floor ((texwinding->m_Points[x][0] - map->start[0] + 0.5 * ON_EPSILON) / map->step[0]);
		ismin = qmin (ismin, is);
		is = (int)ceil ((texwinding->m_Points[x][0] - map->start[0] - 0.5 * ON_EPSILON) / map->step[0]) - 1;
		ismax = qmax (is, ismax);
	}
	itmin = qmax (0, itmin);
	itmax = qmin (itmax, map->h - 1);
	ismin = qmax (0, ismin);
	ismax = qmin (ismax, map->w - 1);
	
	found = false;
	vec_t best_thresh_sq = 0.0f;
	for (it = itmin; it <= itmax; it++)
	{
		const position_t *row = &map->grid[map->w * it];
		for (is = ismin; is <= ismax; is++)
		{
			const position_t *p = &row[is];
			if (!p->valid)
			{
				continue;
			}
			const vec_t ds = p->best_s - s;
			const vec_t dt = p->best_t - t;
			const vec_t d2 = ds * ds + dt * dt;
			if (found && d2 >= best_thresh_sq)
			{
				continue;
			}
			const vec_t d = sqrt (d2);

			if (!found || d < best_dist - ON_EPSILON)
			{
				found = true;
				best_is = is;
				best_it = it;
				best_dist = d;
				const vec_t lim = best_dist - ON_EPSILON * 0.98f;
				best_thresh_sq = (lim > 0.0f) ? (lim * lim) : 0.0f;
			}
		}
	}

	if (found)
	{
		position_t *p;

		p = &map->grid[best_is + map->w * best_it];
		VectorCopy (p->pos, pos);
		*best_s = p->best_s;
		*best_t = p->best_t;
		*dist = best_dist;
		return true;
	}

	return false;
}


