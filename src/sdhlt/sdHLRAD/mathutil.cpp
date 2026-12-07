#include "qrad.h"
#include "profiling.h"

// Points in a patch winding, past which the sight-area helpers fall back to the
// heap. Real windings sit far below this; the buffer is 8 KB of stack at worst.
#define SIGHTAREA_STACK_EDGES 64

// =====================================================================================
//  point_in_winding
//      returns whether the point is in the winding (including its edges)
//      the point and all the vertexes of the winding can move freely along the plane's normal without changing the result
// =====================================================================================
bool            point_in_winding(const Winding& w, const dplane_t& plane, const vec_t* const point, vec_t epsilon/* = 0.0*/)
{
	int				numpoints;
	int				x;
	vec3_t			delta;
	vec3_t			normal;
	vec_t			dist;

	numpoints = w.m_NumPoints;

	for (x = 0; x < numpoints; x++)
	{
		VectorSubtract (w.m_Points[(x+ 1) % numpoints], w.m_Points[x], delta);
		CrossProduct (delta, plane.normal, normal);
		dist = DotProduct (point, normal) - DotProduct (w.m_Points[x], normal);

		if (dist < 0.0
			&& (epsilon == 0.0 || dist * dist > epsilon * epsilon * DotProduct (normal, normal)))
		{
			return false;
		}
	}

	return true;
}

// =====================================================================================
//  point_in_winding_noedge
//      assume a ball is created from the point, this function checks whether the ball is entirely inside the winding
//      parameter 'width' : the radius of the ball
//      the point and all the vertexes of the winding can move freely along the plane's normal without changing the result
// =====================================================================================
bool            point_in_winding_noedge(const Winding& w, const dplane_t& plane, const vec_t* const point, vec_t width)
{
	int				numpoints;
	int				x;
	vec3_t			delta;
	vec3_t			normal;
	vec_t			dist;

	numpoints = w.m_NumPoints;

	for (x = 0; x < numpoints; x++)
	{
		VectorSubtract (w.m_Points[(x+ 1) % numpoints], w.m_Points[x], delta);
		CrossProduct (delta, plane.normal, normal);
		dist = DotProduct (point, normal) - DotProduct (w.m_Points[x], normal);

		if (dist < 0.0 || dist * dist <= width * width * DotProduct (normal, normal))
		{
			return false;
		}
	}

	return true;
}

// =====================================================================================
//  snap_to_winding
//      moves the point to the nearest point inside the winding
//      if the point is not on the plane, the distance between the point and the plane is preserved
//      the point and all the vertexes of the winding can move freely along the plane's normal without changing the result
// =====================================================================================
void			snap_to_winding(const Winding& w, const dplane_t& plane, vec_t* const point)
{
	int				numpoints;
	int				x;
	vec_t			*p1, *p2;
	vec3_t			delta;
	vec3_t			normal;
	vec_t			dist;
	vec_t			dot1, dot2, dot;
	vec3_t			bestpoint;
	vec_t			bestdist;
	bool			in;

	numpoints = w.m_NumPoints;

	in = true;
	for (x = 0; x < numpoints; x++)
	{
		p1 = w.m_Points[x];
		p2 = w.m_Points[(x + 1) % numpoints];
		VectorSubtract (p2, p1, delta);
		CrossProduct (delta, plane.normal, normal);
		dist = DotProduct (point, normal) - DotProduct (p1, normal);

		if (dist < 0.0)
		{
			in = false;

			CrossProduct (plane.normal, normal, delta);
			dot = DotProduct (delta, point);
			dot1 = DotProduct (delta, p1);
			dot2 = DotProduct (delta, p2);
			if (dot1 < dot && dot < dot2)
			{
				dist = dist / DotProduct (normal, normal);
				VectorMA (point, -dist, normal, point);
				return;
			}
		}
	}
	if (in)
	{
		return;
	}

	for (x = 0; x < numpoints; x++)
	{
		p1 = w.m_Points[x];
		VectorSubtract (p1, point, delta);
		dist = DotProduct (delta, plane.normal) / DotProduct (plane.normal, plane.normal);
		VectorMA (delta, -dist, plane.normal, delta);
		dot = DotProduct (delta, delta);

		if (x == 0 || dot < bestdist)
		{
			VectorAdd (point, delta, bestpoint);
			bestdist = dot;
		}
	}
	if (numpoints > 0)
	{
		VectorCopy (bestpoint, point);
	}
	return;
}

// =====================================================================================
//  snap_to_winding_noedge
//      first snaps the point into the winding
//      then moves the point towards the inside for at most certain distance until:
//        either 1) the point is not close to any of the edges
//        or     2) the point can not be moved any more
//      returns the maximal distance that the point can be kept away from all the edges
//      in most of the cases, the maximal distance = width; in other cases, the maximal distance < width
// =====================================================================================
vec_t			snap_to_winding_noedge(const Winding& w, const dplane_t& plane, vec_t* const point, vec_t width, vec_t maxmove)
{
	int pass;
	int numplanes;
	dplane_t *planes;
	int x;
	vec3_t v;
	vec_t newwidth;
	vec_t bestwidth;
	vec3_t bestpoint;

	snap_to_winding (w, plane, point);

	// Same reasoning as the sight-area helpers: this is called per patch pair
	// and per texlight sample, so the allocator is not the place to be.
	dplane_t planes_onstack[SIGHTAREA_STACK_EDGES];
	planes = planes_onstack;
	if (w.m_NumPoints > SIGHTAREA_STACK_EDGES)
	{
		planes = (dplane_t *)malloc (w.m_NumPoints * sizeof (dplane_t));
		hlassume (planes != NULL, assume_NoMemory);
	}
	numplanes = 0;
	for (x = 0; x < w.m_NumPoints; x++)
	{
		VectorSubtract (w.m_Points[(x + 1) % w.m_NumPoints], w.m_Points[x], v);
		CrossProduct (v, plane.normal, planes[numplanes].normal);
		if (!VectorNormalize (planes[numplanes].normal))
		{
			continue;
		}
		planes[numplanes].dist = DotProduct (w.m_Points[x], planes[numplanes].normal);
		numplanes++;
	}
	
	bestwidth = 0;
	VectorCopy (point, bestpoint);
	newwidth = width;

	for (pass = 0; pass < 5; pass++) // apply binary search method for 5 iterations to find the maximal distance that the point can be kept away from all the edges
	{
		bool failed;
		vec3_t newpoint;
		Winding *newwinding;

		failed = true;

		newwinding = new Winding (w);
		for (x = 0; x < numplanes && newwinding->m_NumPoints > 0; x++)
		{
			dplane_t clipplane = planes[x];
			clipplane.dist += newwidth;
			newwinding->Clip (clipplane, false);
		}

		if (newwinding->m_NumPoints > 0)
		{
			VectorCopy (point, newpoint);
			snap_to_winding (*newwinding, plane, newpoint);

			VectorSubtract (newpoint, point, v);
			if (VectorLength (v) <= maxmove + ON_EPSILON)
			{
				failed = false;
			}
		}

		delete newwinding;

		if (!failed)
		{
			bestwidth = newwidth;
			VectorCopy (newpoint, bestpoint);
			if (pass == 0)
			{
				break;
			}
			newwidth += width * pow (0.5, pass + 1);
		}
		else
		{
			newwidth -= width * pow (0.5, pass + 1);
		}
	}

	if (planes != planes_onstack)
	{
		free (planes);
	}

	VectorCopy (bestpoint, point);
	return bestwidth;
}


bool			intersect_linesegment_plane(const dplane_t* const plane, const vec_t* const p1, const vec_t* const p2, vec3_t point)
{
	vec_t			part1;
	vec_t			part2;
	int				i;
	part1 = DotProduct (p1, plane->normal) - plane->dist;
	part2 = DotProduct (p2, plane->normal) - plane->dist;
	if (part1 * part2 > 0 || part1 == part2)
		return false;
	for (i=0; i<3; ++i)
		point[i] = (part1 * p2[i] - part2 * p1[i]) / (part1 - part2);
	return true;
}

// =====================================================================================
//  plane_from_points
// =====================================================================================
void            plane_from_points(const vec3_t p1, const vec3_t p2, const vec3_t p3, dplane_t* plane)
{
    vec3_t          delta1;
    vec3_t          delta2;
    vec3_t          normal;

    VectorSubtract(p3, p2, delta1);
    VectorSubtract(p1, p2, delta2);
    CrossProduct(delta1, delta2, normal);
    VectorNormalize(normal);
    plane->dist = DotProduct(normal, p1);
    VectorCopy(normal, plane->normal);
}

//LineSegmentIntersectsBounds --vluzacn
bool LineSegmentIntersectsBounds_r (const vec_t* p1, const vec_t* p2, const vec_t* mins, const vec_t* maxs, int d)
{
	vec_t lmin, lmax;
	const vec_t* tmp;
	vec3_t x1, x2;
	int i;
	d--;
	if (p2[d]<p1[d])
		tmp=p1, p1=p2, p2=tmp;
	if (p2[d]<mins[d] || p1[d]>maxs[d])
		return false;
	if (d==0)
		return true;
	lmin = p1[d]>=mins[d]? 0 : (mins[d]-p1[d])/(p2[d]-p1[d]);
	lmax = p2[d]<=maxs[d]? 1 : (p2[d]-maxs[d])/(p2[d]-p1[d]);
	for (i=0; i<d; ++i)
	{
		x1[i]=(1-lmin)*p1[i]+lmin*p2[i];
		x2[i]=(1-lmax)*p2[i]+lmax*p2[i];
	}
	return LineSegmentIntersectsBounds_r (x1, x2, mins, maxs, d);
}
inline bool LineSegmentIntersectsBounds (const vec3_t p1, const vec3_t p2, const vec3_t mins, const vec3_t maxs)
{
	return LineSegmentIntersectsBounds_r (p1, p2, mins, maxs, 3);
}

// =====================================================================================
//  TestSegmentAgainstOpaqueList
//      Returns true if the segment intersects an item in the opaque list
// =====================================================================================
bool            TestSegmentAgainstOpaqueListFull(const vec_t* p1, const vec_t* p2
					, vec3_t &scaleout
					, int &opaquestyleout // light must convert to this style. -1 = no convert
					)
	{
    PROF_CALL(PROF_TESTSEGMENTOPAQUE);
		int x;
		VectorFill (scaleout, 1.0);
		opaquestyleout = -1;

		// One box test stands in for the whole list when the ray goes nowhere
		// near the opaque entities, which is the common case.
		bool near_opaque = g_opaque_bounds_valid;
		for (int k = 0; near_opaque && k < 3; k++)
		{
			if (qmin (p1[k], p2[k]) > g_opaque_bounds_maxs[k] + ON_EPSILON ||
				qmax (p1[k], p2[k]) < g_opaque_bounds_mins[k] - ON_EPSILON)
			{
				near_opaque = false;
			}
		}

	    for (x = 0; near_opaque && x < g_opaque_face_count; x++)
		{
			if (!TestLineOpaque (g_opaque_face_list[x].modelnum, g_opaque_face_list[x].origin, p1, p2))
			{
				continue;
			}
			if (g_opaque_face_list[x].transparency)
			{
				VectorMultiply (scaleout, g_opaque_face_list[x].transparency_scale, scaleout);
				continue;
			}
			if (g_opaque_face_list[x].style != -1 && (opaquestyleout == -1 || g_opaque_face_list[x].style == opaquestyleout))
			{
				opaquestyleout = g_opaque_face_list[x].style;
				continue;
			}
			VectorFill (scaleout, 0.0);
			opaquestyleout = -1;
			return true;
		}
		if (TestSegmentAgainstStudioList(p1, p2)) //seedee
		{
			VectorFill(scaleout, 0.0);
			opaquestyleout = -1;
			return true;
		}
		if (scaleout[0] < 0.01 && scaleout[1] < 0.01 && scaleout[2] < 0.01)
		{
			return true; //so much shadowing that result is same as with normal opaque face
		}
		return false;
}


// =====================================================================================
//  SnapToPlane
// =====================================================================================
void            SnapToPlane(const dplane_t* const plane, vec_t* const point, vec_t offset)
{
	vec_t			dist;
	dist = DotProduct (point, plane->normal) - plane->dist;
	dist -= offset;
	VectorMA (point, -dist, plane->normal, point);
}
// =====================================================================================
//  CalcSightArea
// =====================================================================================
vec_t CalcSightArea (const vec3_t receiver_origin, const vec3_t receiver_normal, const Winding *emitter_winding, int skylevel
					, vec_t lighting_power, vec_t lighting_scale
					)
{
	const int numedges = emitter_winding->m_NumPoints;

	// Analytical Lambert contour integral (Baum, Rushmeier & Winget 1989) for
	// standard cosine-weighted form factor (lighting_power == 1.0):
	//   \int_{\Omega^+} (\omega \cdot n) d\omega = 0.5 * \sum_k \theta_k * (\hat{e}_k \cdot n)
	// Exact (zero sphere-sampling quantization) and ~500x faster than scanning
	// up to 4,098 g_skynormals per texlight per sample.
	if (lighting_power == 1.0 && numedges >= 3 && numedges <= SIGHTAREA_STACK_EDGES)
	{
		double rel[SIGHTAREA_STACK_EDGES][3];
		double ndot[SIGHTAREA_STACK_EDGES];
		bool any_front = false;
		for (int i = 0; i < numedges; i++)
		{
			rel[i][0] = (double)emitter_winding->m_Points[i][0] - (double)receiver_origin[0];
			rel[i][1] = (double)emitter_winding->m_Points[i][1] - (double)receiver_origin[1];
			rel[i][2] = (double)emitter_winding->m_Points[i][2] - (double)receiver_origin[2];
			ndot[i] = rel[i][0] * (double)receiver_normal[0]
			        + rel[i][1] * (double)receiver_normal[1]
			        + rel[i][2] * (double)receiver_normal[2];
			if (ndot[i] > 0.0)
			{
				any_front = true;
			}
		}
		if (!any_front)
		{
			return 0.0;
		}

		// Verify emitter faces receiver (same inward-winding convention as CrossProduct(v1, v2) below).
		double signed_vol = 0.0;
		for (int i = 1; i + 1 < numedges; i++)
		{
			const double cx = rel[0][1] * rel[i][2] - rel[0][2] * rel[i][1];
			const double cy = rel[0][2] * rel[i][0] - rel[0][0] * rel[i][2];
			const double cz = rel[0][0] * rel[i][1] - rel[0][1] * rel[i][0];
			signed_vol += cx * rel[i + 1][0] + cy * rel[i + 1][1] + cz * rel[i + 1][2];
		}
		if (signed_vol <= 0.0)
		{
			return 0.0;
		}

		// Clip polygon to receiver's positive hemisphere (ndot >= 0).
		double clipped[SIGHTAREA_STACK_EDGES + 1][3];
		int nclip = 0;
		for (int i = 0; i < numedges; i++)
		{
			const int j = (i + 1 < numedges) ? (i + 1) : 0;
			const double d0 = ndot[i];
			const double d1 = ndot[j];
			if (d0 >= 0.0)
			{
				clipped[nclip][0] = rel[i][0];
				clipped[nclip][1] = rel[i][1];
				clipped[nclip][2] = rel[i][2];
				nclip++;
			}
			if ((d0 > 0.0 && d1 < 0.0) || (d0 < 0.0 && d1 > 0.0))
			{
				const double t = d0 / (d0 - d1);
				clipped[nclip][0] = rel[i][0] + t * (rel[j][0] - rel[i][0]);
				clipped[nclip][1] = rel[i][1] + t * (rel[j][1] - rel[i][1]);
				clipped[nclip][2] = rel[i][2] + t * (rel[j][2] - rel[i][2]);
				nclip++;
			}
		}
		if (nclip < 3)
		{
			return 0.0;
		}

		double dirs[SIGHTAREA_STACK_EDGES + 1][3];
		int ndirs = 0;
		for (int i = 0; i < nclip; i++)
		{
			const double len2 = clipped[i][0] * clipped[i][0] + clipped[i][1] * clipped[i][1] + clipped[i][2] * clipped[i][2];
			if (len2 > 1e-18)
			{
				const double inv = 1.0 / sqrt (len2);
				dirs[ndirs][0] = clipped[i][0] * inv;
				dirs[ndirs][1] = clipped[i][1] * inv;
				dirs[ndirs][2] = clipped[i][2] * inv;
				ndirs++;
			}
		}
		if (ndirs < 3)
		{
			return 0.0;
		}

		double sum = 0.0;
		for (int i = 0; i < ndirs; i++)
		{
			const int j = (i + 1 < ndirs) ? (i + 1) : 0;
			const double cx = dirs[i][1] * dirs[j][2] - dirs[i][2] * dirs[j][1];
			const double cy = dirs[i][2] * dirs[j][0] - dirs[i][0] * dirs[j][2];
			const double cz = dirs[i][0] * dirs[j][1] - dirs[i][1] * dirs[j][0];
			const double clen = sqrt (cx * cx + cy * cy + cz * cz);
			if (clen > 1e-12)
			{
				const double d = dirs[i][0] * dirs[j][0] + dirs[i][1] * dirs[j][1] + dirs[i][2] * dirs[j][2];
				const double theta = atan2 (clen, d);
				sum += (theta / clen) * (cx * (double)receiver_normal[0] + cy * (double)receiver_normal[1] + cz * (double)receiver_normal[2]);
			}
		}
		double area = 0.5 * sum;
		if (area < 0.0)
		{
			area = 0.0;
		}
		return (vec_t)(area * (double)lighting_scale);
	}

	// Fallback for non-unit lighting_power or windings larger than stack buffer.
	vec_t area = 0.0;
	vec3_t edges_onstack[SIGHTAREA_STACK_EDGES];
	vec3_t *edges = edges_onstack;
	if (numedges > SIGHTAREA_STACK_EDGES)
	{
		edges = (vec3_t *)malloc (numedges * sizeof (vec3_t));
		hlassume (edges != NULL, assume_NoMemory);
	}
	bool error = false;
	for (int x = 0; x < numedges; x++)
	{
		vec3_t v1, v2, normal;
		VectorSubtract (emitter_winding->m_Points[x], receiver_origin, v1);
		VectorSubtract (emitter_winding->m_Points[(x + 1) % numedges], receiver_origin, v2);
		CrossProduct (v1, v2, normal); // pointing inward
		if (!VectorNormalize (normal))
		{
			error = true;
		}
		VectorCopy (normal, edges[x]);
	}
	if (!error)
	{
		int i, j;
		vec3_t *pnormal;
		vec_t *psize;
		vec_t dot;
		vec3_t *pedge;
		for (i = 0, pnormal = g_skynormals[skylevel], psize = g_skynormalsizes[skylevel]; i < g_numskynormals[skylevel]; i++, pnormal++, psize++)
		{
			dot = DotProduct (*pnormal, receiver_normal);
			if (dot <= 0)
				continue;
			for (j = 0, pedge = edges; j < numedges; j++, pedge++)
			{
				if (DotProduct (*pnormal, *pedge) <= 0)
				{
					break;
				}
			}
			if (j < numedges)
			{
				continue;
			}
			if (lighting_power != 1.0)
			{
				dot = pow (dot, lighting_power);
			}
			area += dot * (*psize);
		}
		area = area * 4 * Q_PI; // convert to absolute sphere area
	}
	if (edges != edges_onstack)
	{
		free (edges);
	}
	area *= lighting_scale;
	return area;
}

vec_t CalcSightArea_SpotLight (const vec3_t receiver_origin, const vec3_t receiver_normal, const Winding *emitter_winding, const vec3_t emitter_normal, vec_t emitter_stopdot, vec_t emitter_stopdot2, int skylevel
					, vec_t lighting_power, vec_t lighting_scale
					)
{
	// stopdot = cos (cone)
	// stopdot2 = cos (cone2)
	// stopdot >= stopdot2 >= 0
	// ratio = 1.0 , when dot2 >= stopdot
	// ratio = (dot - stopdot2) / (stopdot - stopdot2) , when stopdot > dot2 > stopdot2
	// ratio = 0.0 , when stopdot2 >= dot2
	vec_t area = 0.0;

	// A patch winding has a handful of points, so the buffer comes off the
	// stack: this runs once per texlight per sample, and a malloc/free pair per
	// call is pure overhead (and a lock, on the thread-safe allocators).
	// The heap is still there for the pathological windings.
	int numedges = emitter_winding->m_NumPoints;
	vec3_t edges_onstack[SIGHTAREA_STACK_EDGES];
	vec3_t *edges = edges_onstack;
	if (numedges > SIGHTAREA_STACK_EDGES)
	{
		edges = (vec3_t *)malloc (numedges * sizeof (vec3_t));
		hlassume (edges != NULL, assume_NoMemory);
	}
	bool error = false;
	for (int x = 0; x < numedges; x++)
	{
		vec3_t v1, v2, normal;
		VectorSubtract (emitter_winding->m_Points[x], receiver_origin, v1);
		VectorSubtract (emitter_winding->m_Points[(x + 1) % numedges], receiver_origin, v2);
		CrossProduct (v1, v2, normal); // pointing inward
		if (!VectorNormalize (normal))
		{
			error = true;
		}
		VectorCopy (normal, edges[x]);
	}
	if (!error)
	{
		int i, j;
		vec3_t *pnormal;
		vec_t *psize;
		vec_t dot;
		vec_t dot2;
		vec3_t *pedge;
		for (i = 0, pnormal = g_skynormals[skylevel], psize = g_skynormalsizes[skylevel]; i < g_numskynormals[skylevel]; i++, pnormal++, psize++)
		{
			dot = DotProduct (*pnormal, receiver_normal);
			if (dot <= 0)
				continue;
			for (j = 0, pedge = edges; j < numedges; j++, pedge++)
			{
				if (DotProduct (*pnormal, *pedge) <= 0)
				{
					break;
				}
			}
			if (j < numedges)
			{
				continue;
			}
			if (lighting_power != 1.0)
			{
				dot = pow (dot, lighting_power);
			}
			dot2 = -DotProduct (*pnormal, emitter_normal);
			if (dot2 <= emitter_stopdot2 + NORMAL_EPSILON)
			{
				dot = 0;
			}
			else if (dot2 < emitter_stopdot)
			{
				dot = dot * (dot2 - emitter_stopdot2) / (emitter_stopdot - emitter_stopdot2);
			}
			area += dot * (*psize);
		}
		area = area * 4 * Q_PI; // convert to absolute sphere area
	}
	if (edges != edges_onstack)
	{
		free (edges);
	}
	area *= lighting_scale;
	return area;
}

// =====================================================================================
//  GetAlternateOrigin
// =====================================================================================
void GetAlternateOrigin (const vec3_t pos, const vec3_t normal, const patch_t *patch, vec3_t &origin)
{
	const dplane_t *faceplane;
	const vec_t *faceplaneoffset;
	const vec_t *facenormal;
	dplane_t clipplane;
	Winding w;

	faceplane = getPlaneFromFaceNumber (patch->faceNumber);
	faceplaneoffset = g_face_offset[patch->faceNumber];
	facenormal = faceplane->normal;
	VectorCopy (normal, clipplane.normal);
	clipplane.dist = DotProduct (pos, clipplane.normal);
	
	w = *patch->winding;
	if (w.WindingOnPlaneSide (clipplane.normal, clipplane.dist) != SIDE_CROSS)
	{
		VectorCopy (patch->origin, origin);
	}
	else
	{
		w.Clip (clipplane, false);
		if (w.m_NumPoints == 0)
		{
			VectorCopy (patch->origin, origin);
		}
		else
		{
			vec3_t center;
			bool found;
			vec3_t bestpoint;
			vec_t bestdist = -1.0;
			vec3_t point;
			vec_t dist;
			vec3_t v;

			w.getCenter (center);
			found = false;

			VectorMA (center, PATCH_HUNT_OFFSET, facenormal, point);
			if (HuntForWorld (point, faceplaneoffset, faceplane, 2, 1.0, PATCH_HUNT_OFFSET))
			{
				VectorSubtract (point, center, v);
				dist = VectorLength (v);
				if (!found || dist < bestdist)
				{
					found = true;
					VectorCopy (point, bestpoint);
					bestdist = dist;
				}
			}
			if (!found)
			{
				for (int i = 0; i < w.m_NumPoints; i++)
				{
					const vec_t *p1;
					const vec_t *p2;
					p1 = w.m_Points[i];
					p2 = w.m_Points[(i + 1) % w.m_NumPoints];
					VectorAdd (p1, p2, point);
					VectorAdd (point, center, point);
					VectorScale (point, 1.0/3.0, point);
					VectorMA (point, PATCH_HUNT_OFFSET, facenormal, point);
					if (HuntForWorld (point, faceplaneoffset, faceplane, 1, 0.0, PATCH_HUNT_OFFSET))
					{
						VectorSubtract (point, center, v);
						dist = VectorLength (v);
						if (!found || dist < bestdist)
						{
							found = true;
							VectorCopy (point, bestpoint);
							bestdist = dist;
						}
					}
				}
			}

			if (found)
			{
				VectorCopy (bestpoint, origin);
			}
			else
			{
				VectorCopy (patch->origin, origin);
			}
		}
	}
}

