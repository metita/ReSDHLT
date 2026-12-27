#include "qrad.h"
#include "meshtrace.h"
#include "filelib.h"
#include "stringlib.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include <sys/stat.h>

#ifdef SYSTEM_WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#define MAX_MODELS		1024

model_t models[MAX_MODELS];
int num_models;

static vec3_t g_studio_mins[MAX_MODELS];
static vec3_t g_studio_maxs[MAX_MODELS];
static vec3_t g_studio_global_mins;
static vec3_t g_studio_global_maxs;
static bool   g_studio_bounds_valid = false;

namespace
{
// The mesh BVHs only accelerate rays that already reached a model. Index
// their padded boxes too, without changing model IDs, cache keys or GPU data.
// Nodes are in preorder, so a miss can skip a subtree without a ray stack.
struct StudioBoundsNode
{
	vec3_t mins, maxs;
	int model; // -1 on internal nodes
	int skip;
};

// One leaf per model, with at least two children per internal node.
StudioBoundsNode studio_nodes[2 * MAX_MODELS - 1];
int studio_node_count = 0;

void BuildStudioNode( int *begin, int *end )
{
	StudioBoundsNode &node = studio_nodes[studio_node_count++];
	VectorCopy( g_studio_mins[*begin], node.mins );
	VectorCopy( g_studio_maxs[*begin], node.maxs );
	for( int *it = begin + 1; it < end; ++it )
	{
		for( int k = 0; k < 3; ++k )
		{
			node.mins[k] = std::min( node.mins[k], g_studio_mins[*it][k] );
			node.maxs[k] = std::max( node.maxs[k], g_studio_maxs[*it][k] );
		}
	}

	node.model = end - begin == 1 ? *begin : -1;
	if( end - begin > 4 )
	{
		int axis = 0;
		for( int k = 1; k < 3; ++k )
			if( node.maxs[k] - node.mins[k] > node.maxs[axis] - node.mins[axis] )
				axis = k;
		int *mid = begin + (end - begin) / 2;
		std::nth_element( begin, mid, end, [axis]( int a, int b )
		{
			return g_studio_mins[a][axis] + g_studio_maxs[a][axis]
			     < g_studio_mins[b][axis] + g_studio_maxs[b][axis];
		} );
		BuildStudioNode( begin, mid );
		BuildStudioNode( mid, end );
	}
	else if( node.model < 0 )
	{
		// Small groups need just their own boxes, no extra binary levels.
		for( int *it = begin; it < end; ++it )
			BuildStudioNode( it, it + 1 );
	}
	node.skip = studio_node_count;
}

// Studio queries only ask whether ANY model matches. An internal box can
// reject a group but only the original leaf test may report a hit.
template<typename Intersects, typename TestModel>
inline bool AnyStudioHit( const Intersects &intersects, const TestModel &test_model )
{
	for( int i = 0; i < studio_node_count; )
	{
		const StudioBoundsNode &node = studio_nodes[i];
		if( !intersects( node.mins, node.maxs ) )
		{
			i = node.skip;
			continue;
		}
		if( node.model >= 0 && test_model( node.model ) )
			return true;
		++i;
	}
	return false;
}

bool StudioOverlap( const vec3_t lo, const vec3_t hi, vec_t pad )
{
	vec3_t mins, maxs;
	for( int k = 0; k < 3; ++k )
	{
		mins[k] = lo[k] - pad;
		maxs[k] = hi[k] + pad;
	}
	return AnyStudioHit( [&]( const vec3_t bmins, const vec3_t bmaxs )
	{
		return maxs[0] >= bmins[0] && mins[0] <= bmaxs[0]
		    && maxs[1] >= bmins[1] && mins[1] <= bmaxs[1]
		    && maxs[2] >= bmins[2] && mins[2] <= bmaxs[2];
	}, []( int ){ return true; } );
}

// Keep the original float slab test, but divide only once per ray and axis.
struct StudioSegment
{
	const vec_t *origin;
	float inv[3];
	bool parallel[3];

	StudioSegment( const vec_t *p1, const vec_t *p2 ) : origin( p1 )
	{
		for( int k = 0; k < 3; ++k )
		{
			const float d = (float)( p2[k] - p1[k] );
			parallel[k] = fabs( d ) < 1e-8f;
			inv[k] = parallel[k] ? 0.0f : 1.0f / d;
		}
	}

	bool operator()( const vec3_t mins, const vec3_t maxs ) const
	{
		float tmin = 0.0f, tmax = 1.0f;
		for( int k = 0; k < 3; ++k )
		{
			if( parallel[k] )
			{
				if( origin[k] < mins[k] || origin[k] > maxs[k] )
					return false;
				continue;
			}
			float t0 = ( (float)mins[k] - (float)origin[k] ) * inv[k];
			float t1 = ( (float)maxs[k] - (float)origin[k] ) * inv[k];
			if( t0 > t1 ) std::swap( t0, t1 );
			if( t0 > tmin ) tmin = t0;
			if( t1 < tmax ) tmax = t1;
			if( tmin > tmax ) return false;
		}
		return true;
	}
};
}

static void BuildStudioBounds( void )
{
	studio_node_count = 0;
	int ids[MAX_MODELS], count = 0;
	VectorFill( g_studio_global_mins,  99999999.0f );
	VectorFill( g_studio_global_maxs, -99999999.0f );

	for( int i = 0; i < num_models; i++ )
	{
		mmesh_t *pMesh = models[i].mesh.GetMesh();
		if( !pMesh )
		{
			VectorFill( g_studio_mins[i],  99999999.0f );
			VectorFill( g_studio_maxs[i], -99999999.0f );
			continue;
		}
		for( int k = 0; k < 3; k++ )
		{
			g_studio_mins[i][k] = pMesh->mins[k] - 1.0f;
			g_studio_maxs[i][k] = pMesh->maxs[k] + 1.0f;
			if( g_studio_mins[i][k] < g_studio_global_mins[k] ) g_studio_global_mins[k] = g_studio_mins[i][k];
			if( g_studio_maxs[i][k] > g_studio_global_maxs[k] ) g_studio_global_maxs[k] = g_studio_maxs[i][k];
		}
		ids[count++] = i;
	}
	g_studio_bounds_valid = count > 0;
	if( g_studio_bounds_valid )
		BuildStudioNode( ids, ids + count );
}

int ExportStudioBoxes( float *out6, int max_boxes )
{
	if( !g_studio_bounds_valid || num_models <= 0 )
		return 0;
	int count = 0;
	// Slot 0 = global union AABB for fast 1-test early-out in the shader.
	if( out6 && max_boxes > 0 )
	{
		out6[0] = (float)g_studio_global_mins[0];
		out6[1] = (float)g_studio_global_mins[1];
		out6[2] = (float)g_studio_global_mins[2];
		out6[3] = (float)g_studio_global_maxs[0];
		out6[4] = (float)g_studio_global_maxs[1];
		out6[5] = (float)g_studio_global_maxs[2];
	}
	count = 1;
	for( int i = 0; i < num_models; i++ )
	{
		if( !models[i].mesh.GetMesh() )
			continue;
		if( out6 && count < max_boxes )
		{
			float *dst = out6 + count * 6;
			dst[0] = (float)g_studio_mins[i][0];
			dst[1] = (float)g_studio_mins[i][1];
			dst[2] = (float)g_studio_mins[i][2];
			dst[3] = (float)g_studio_maxs[i][0];
			dst[4] = (float)g_studio_maxs[i][1];
			dst[5] = (float)g_studio_maxs[i][2];
		}
		count++;
	}
	return count;
}

namespace
{
	struct StudioTriBuild
	{
		float v0[3], e1[3], e2[3];
		float mins[3], maxs[3], centroid[3];
		float st[6];
		int alpha_tex; // -1 if opaque
	};

	struct AlphaTexPacked
	{
		uint32_t width;
		uint32_t height;
		uint32_t word_ofs; // into alpha_words
	};

	struct StudioBvhNode
	{
		float mins[3], maxs[3];
		uint32_t left_or_first; // bit 31 = leaf
		uint32_t right_or_count;
	};

	static inline float UintAsFloat( uint32_t u )
	{
		float f;
		memcpy( &f, &u, sizeof( float ));
		return f;
	}

	static uint32_t BuildStudioBVHRecursive(
		std::vector<StudioTriBuild> &tris,
		std::vector<StudioBvhNode> &nodes,
		uint32_t start, uint32_t end, int depth )
	{
		const uint32_t nodeIdx = (uint32_t)nodes.size();
		nodes.push_back( StudioBvhNode{} );

		float bmin[3] = {  1e30f,  1e30f,  1e30f };
		float bmax[3] = { -1e30f, -1e30f, -1e30f };
		float cmin[3] = {  1e30f,  1e30f,  1e30f };
		float cmax[3] = { -1e30f, -1e30f, -1e30f };

		for( uint32_t i = start; i < end; i++ )
		{
			for( int k = 0; k < 3; k++ )
			{
				if( tris[i].mins[k] < bmin[k] ) bmin[k] = tris[i].mins[k];
				if( tris[i].maxs[k] > bmax[k] ) bmax[k] = tris[i].maxs[k];
				if( tris[i].centroid[k] < cmin[k] ) cmin[k] = tris[i].centroid[k];
				if( tris[i].centroid[k] > cmax[k] ) cmax[k] = tris[i].centroid[k];
			}
		}

		for( int k = 0; k < 3; k++ )
		{
			nodes[nodeIdx].mins[k] = bmin[k] - 0.01f;
			nodes[nodeIdx].maxs[k] = bmax[k] + 0.01f;
		}

		const uint32_t count = end - start;
		if( count <= 4 || depth >= 18 )
		{
			nodes[nodeIdx].left_or_first = 0x80000000u | start;
			nodes[nodeIdx].right_or_count = count;
			return nodeIdx;
		}

		int axis = 0;
		float extent = cmax[0] - cmin[0];
		if( cmax[1] - cmin[1] > extent ) { axis = 1; extent = cmax[1] - cmin[1]; }
		if( cmax[2] - cmin[2] > extent ) { axis = 2; extent = cmax[2] - cmin[2]; }

		if( extent < 1e-4f )
		{
			nodes[nodeIdx].left_or_first = 0x80000000u | start;
			nodes[nodeIdx].right_or_count = count;
			return nodeIdx;
		}

		const uint32_t mid = start + count / 2;
		std::nth_element( tris.begin() + start, tris.begin() + mid, tris.begin() + end,
			[axis]( const StudioTriBuild &a, const StudioTriBuild &b ) {
				return a.centroid[axis] < b.centroid[axis];
			});

		const uint32_t left = BuildStudioBVHRecursive( tris, nodes, start, mid, depth + 1 );
		const uint32_t right = BuildStudioBVHRecursive( tris, nodes, mid, end, depth + 1 );
		nodes[nodeIdx].left_or_first = left;
		nodes[nodeIdx].right_or_count = right;
		return nodeIdx;
	}
}

struct BvhModelHeader
{
	float mins[3];
	float maxs[3];
	float lightspot[3];
	float lightspot_r2;
	uint32_t root;
	uint32_t ao_cpu = 0; // AO requires the legacy box/plane tests in these modes.
};

bool ExportStudioBVH( std::vector<float> &out )
{
	const bool has_studio = ( g_studio_bounds_valid && num_models > 0 );
	const bool has_opaque = ( g_opaque_face_count > 0 );
	if( !has_studio && !has_opaque )
		return false;

	std::vector<int> valid_models;
	if( has_studio )
	{
		valid_models.reserve( num_models );
		for( int i = 0; i < num_models; i++ )
		{
			if( models[i].mesh.GetMesh() )
				valid_models.push_back( i );
		}
	}
	if( valid_models.empty() && !has_opaque )
		return false;

	std::vector<StudioTriBuild> all_tris;
	std::vector<StudioBvhNode> all_nodes;
	std::vector<BvhModelHeader> headers;
	headers.reserve( valid_models.size() + ( has_opaque ? (size_t)g_opaque_face_count : 0u ));
	std::vector<AlphaTexPacked> alpha_texs;
	std::vector<uint32_t> alpha_words;
	std::map<std::pair<const void*, int>, int> alpha_tex_map;

	float global_mins[3] = {  1e30f,  1e30f,  1e30f };
	float global_maxs[3] = { -1e30f, -1e30f, -1e30f };
	auto expand_global = [&]( const float mn[3], const float mx[3] )
	{
		for( int k = 0; k < 3; k++ )
		{
			if( mn[k] < global_mins[k] ) global_mins[k] = mn[k];
			if( mx[k] > global_maxs[k] ) global_maxs[k] = mx[k];
		}
	};

	for( size_t mi = 0; mi < valid_models.size(); mi++ )
	{
		const int idx = valid_models[mi];
		model_t &m = models[idx];
		mmesh_t *pMesh = m.mesh.GetMesh();
		const void *extradata = m.extradata;
		const uint32_t tri_start = (uint32_t)all_tris.size();

		for( uint f = 0; f < pMesh->numfacets; f++ )
		{
			const mfacet_t &fac = pMesh->facets[f];
			int alpha_tex = -1;
			if( fac.texture && fac.texture->index )
			{
				if( fac.texture->flags & STUDIO_NF_ADDITIVE )
					continue;
				if( ( fac.texture->flags & STUDIO_NF_TRANSPARENT )
					&& fac.texture->width > 0 && fac.texture->height > 0 )
				{
					const auto key = std::make_pair( extradata, (int)fac.texture->index );
					auto it = alpha_tex_map.find( key );
					if( it == alpha_tex_map.end() )
					{
						const uint32_t w = (uint32_t)fac.texture->width;
						const uint32_t h = (uint32_t)fac.texture->height;
						const uint32_t npix = w * h;
						const uint32_t nwords = ( npix + 31u ) >> 5u;
						const uint32_t wofs = (uint32_t)alpha_words.size();
						alpha_words.resize( wofs + nwords, 0u );
						const byte *pixels = (const byte *)extradata + fac.texture->index;
						for( uint32_t p = 0; p < npix; p++ )
						{
							if( pixels[p] != 0xFF )
								alpha_words[wofs + ( p >> 5u )] |= ( 1u << ( p & 31u ));
						}
						alpha_tex = (int)alpha_texs.size();
						alpha_texs.push_back( AlphaTexPacked{ w, h, wofs } );
						alpha_tex_map[key] = alpha_tex;
					}
					else
					{
						alpha_tex = it->second;
					}
				}
			}
			StudioTriBuild tb;
			tb.alpha_tex = alpha_tex;
			for( int k = 0; k < 3; k++ )
			{
				const float v0 = (float)fac.triangle[0].point[k];
				const float v1 = (float)fac.triangle[1].point[k];
				const float v2 = (float)fac.triangle[2].point[k];
				tb.v0[k] = v0;
				tb.e1[k] = (float)fac.edge1[k];
				tb.e2[k] = (float)fac.edge2[k];
				tb.mins[k] = std::min( v0, std::min( v1, v2 ));
				tb.maxs[k] = std::max( v0, std::max( v1, v2 ));
				tb.centroid[k] = ( v0 + v1 + v2 ) * ( 1.0f / 3.0f );
			}
			auto safe_uv = []( float v ) -> float { return std::isfinite( v ) ? v : 0.0f; };
			tb.st[0] = safe_uv( fac.triangle[0].st[0] ); tb.st[1] = safe_uv( fac.triangle[0].st[1] );
			tb.st[2] = safe_uv( fac.triangle[1].st[0] ); tb.st[3] = safe_uv( fac.triangle[1].st[1] );
			tb.st[4] = safe_uv( fac.triangle[2].st[0] ); tb.st[5] = safe_uv( fac.triangle[2].st[1] );
			all_tris.push_back( tb );
		}

		BvhModelHeader hdr;
		hdr.ao_cpu = pMesh->trace_mode != SHADOW_NORMAL ? 1u : 0u;
		for( int k = 0; k < 3; k++ )
		{
			hdr.mins[k] = (float)g_studio_mins[idx][k];
			hdr.maxs[k] = (float)g_studio_maxs[idx][k];
			hdr.lightspot[k] = m.has_lightspot ? (float)m.lightspot[k] : 0.0f;
		}
		hdr.lightspot_r2 = m.has_lightspot ? (float)( m.lightspot_radius * m.lightspot_radius ) : 0.0f;
		hdr.root = ( all_tris.size() > tri_start )
			? BuildStudioBVHRecursive( all_tris, all_nodes, tri_start, (uint32_t)all_tris.size(), 0 )
			: 0xFFFFFFFEu;
		expand_global( hdr.mins, hdr.maxs );
		headers.push_back( hdr );
	}

	// Append opaque brush entities (g_opaque_face_list) to the same BVH:
	// - Plain solid opaque brushes (including '{' alpha-tested grates/fences) are
	//   raytraced natively on the GPU with zero shader changes.
	// - Transparent (colored glass) or switchable-style opaque brushes emit an AABB
	//   with root = 0xFFFFFFFFu so only samples whose rays hit them fall back to CPU.
	for( unsigned oi = 0; oi < g_opaque_face_count; oi++ )
	{
		const opaqueList_t &op = g_opaque_face_list[oi];
		if( op.modelnum < 0 || op.modelnum >= g_nummodels )
			continue;
		const dmodel_t &dm = g_dmodels[op.modelnum];

		BvhModelHeader hdr;
		for( int k = 0; k < 3; k++ )
		{
			hdr.mins[k] = (float)( dm.mins[k] + op.origin[k] ) - 1.0f;
			hdr.maxs[k] = (float)( dm.maxs[k] + op.origin[k] ) + 1.0f;
			hdr.lightspot[k] = 0.0f;
		}
		hdr.lightspot_r2 = 0.0f;

		if( op.transparency || op.style != -1 )
		{
			hdr.root = 0xFFFFFFFFu;
			expand_global( hdr.mins, hdr.maxs );
			headers.push_back( hdr );
			continue;
		}

		const uint32_t tri_start = (uint32_t)all_tris.size();
		for( int fi = dm.firstface; fi < dm.firstface + dm.numfaces; fi++ )
		{
			const dface_t &df = g_dfaces[fi];
			if( df.numedges < 3 )
				continue;

			const texinfo_t &ti = g_texinfo[df.texinfo];
			const radtexture_t &tex = g_textures[ti.miptex];
			int alpha_tex = -1;
			if( tex.name[0] == '{' && tex.canvas != NULL && tex.width > 0 && tex.height > 0 )
			{
				const auto key = std::make_pair( (const void *)tex.canvas, ti.miptex );
				auto it = alpha_tex_map.find( key );
				if( it == alpha_tex_map.end() )
				{
					const uint32_t w = (uint32_t)tex.width;
					const uint32_t h = (uint32_t)tex.height;
					const uint32_t npix = w * h;
					const uint32_t nwords = ( npix + 31u ) >> 5u;
					const uint32_t wofs = (uint32_t)alpha_words.size();
					alpha_words.resize( wofs + nwords, 0u );
					for( uint32_t p = 0; p < npix; p++ )
					{
						if( tex.canvas[p] != 0xFF )
							alpha_words[wofs + ( p >> 5u )] |= ( 1u << ( p & 31u ));
					}
					alpha_tex = (int)alpha_texs.size();
					alpha_texs.push_back( AlphaTexPacked{ w, h, wofs } );
					alpha_tex_map[key] = alpha_tex;
				}
				else
				{
					alpha_tex = it->second;
				}
			}

			const int nverts = df.numedges;
			std::vector<float> vx( (size_t)nverts ), vy( (size_t)nverts ), vz( (size_t)nverts );
			std::vector<float> vs( (size_t)nverts, 0.0f ), vt( (size_t)nverts, 0.0f );
			const float inv_w = ( alpha_tex >= 0 ) ? ( 1.0f / (float)tex.width ) : 0.0f;
			const float inv_h = ( alpha_tex >= 0 ) ? ( 1.0f / (float)tex.height ) : 0.0f;
			for( int ei = 0; ei < nverts; ei++ )
			{
				const int e = g_dsurfedges[df.firstedge + ei];
				const vec_t *vl = g_dvertexes[( e >= 0 ) ? g_dedges[e].v[0] : g_dedges[-e].v[1]].point;
				vx[ei] = (float)( vl[0] + op.origin[0] );
				vy[ei] = (float)( vl[1] + op.origin[1] );
				vz[ei] = (float)( vl[2] + op.origin[2] );
				if( alpha_tex >= 0 )
				{
					const float su = (float)( DotProduct( vl, ti.vecs[0] ) + ti.vecs[0][3] ) * inv_w;
					const float tv = (float)( DotProduct( vl, ti.vecs[1] ) + ti.vecs[1][3] ) * inv_h;
					vs[ei] = std::isfinite( su ) ? su : 0.0f;
					vt[ei] = std::isfinite( tv ) ? tv : 0.0f;
				}
			}

			for( int k = 1; k + 1 < nverts; k++ )
			{
				StudioTriBuild tb;
				tb.alpha_tex = alpha_tex;
				const float p0[3] = { vx[0], vy[0], vz[0] };
				const float p1[3] = { vx[k], vy[k], vz[k] };
				const float p2[3] = { vx[k + 1], vy[k + 1], vz[k + 1] };
				for( int a = 0; a < 3; a++ )
				{
					tb.v0[a] = p0[a];
					tb.e1[a] = p1[a] - p0[a];
					tb.e2[a] = p2[a] - p0[a];
					tb.mins[a] = std::min( p0[a], std::min( p1[a], p2[a] ));
					tb.maxs[a] = std::max( p0[a], std::max( p1[a], p2[a] ));
					tb.centroid[a] = ( p0[a] + p1[a] + p2[a] ) * ( 1.0f / 3.0f );
				}
				tb.st[0] = vs[0];     tb.st[1] = vt[0];
				tb.st[2] = vs[k];     tb.st[3] = vt[k];
				tb.st[4] = vs[k + 1]; tb.st[5] = vt[k + 1];
				all_tris.push_back( tb );
			}
		}

		hdr.root = ( all_tris.size() > tri_start )
			? BuildStudioBVHRecursive( all_tris, all_nodes, tri_start, (uint32_t)all_tris.size(), 0 )
			: 0xFFFFFFFEu;
		expand_global( hdr.mins, hdr.maxs );
		headers.push_back( hdr );
	}

	if( headers.empty() )
		return false;

	uint32_t num_alpha_tris = 0;
	for( const StudioTriBuild &t : all_tris )
	{
		if( t.alpha_tex >= 0 ) num_alpha_tris++;
	}

	const uint32_t base_ofs = (uint32_t)out.size();
	const uint32_t nmodels = (uint32_t)headers.size();
	const uint32_t nodes_ofs = base_ofs + 9u + nmodels * 12u;
	const uint32_t tris_ofs = nodes_ofs + (uint32_t)all_nodes.size() * 8u;
	const uint32_t alpha_meta_ofs = tris_ofs + (uint32_t)all_tris.size() * 10u;
	const uint32_t alpha_bits_ofs = alpha_meta_ofs + num_alpha_tris * 9u;
	const size_t total_floats = (size_t)alpha_bits_ofs - base_ofs + alpha_words.size();
	out.reserve( out.size() + total_floats );

	// Global header (9 floats)
	out.push_back( UintAsFloat( nmodels ));
	out.push_back( UintAsFloat( nodes_ofs ));
	out.push_back( UintAsFloat( tris_ofs ));
	out.push_back( global_mins[0] );
	out.push_back( global_mins[1] );
	out.push_back( global_mins[2] );
	out.push_back( global_maxs[0] );
	out.push_back( global_maxs[1] );
	out.push_back( global_maxs[2] );

	// Per-model headers (12 floats each)
	for( const BvhModelHeader &hdr : headers )
	{
		out.push_back( hdr.mins[0] );
		out.push_back( hdr.mins[1] );
		out.push_back( hdr.mins[2] );
		out.push_back( hdr.maxs[0] );
		out.push_back( hdr.maxs[1] );
		out.push_back( hdr.maxs[2] );
		out.push_back( hdr.lightspot[0] );
		out.push_back( hdr.lightspot[1] );
		out.push_back( hdr.lightspot[2] );
		out.push_back( hdr.lightspot_r2 );
		out.push_back( UintAsFloat( hdr.root ));
		out.push_back( UintAsFloat( hdr.ao_cpu ));
	}

	// BVH nodes (8 floats each)
	for( const StudioBvhNode &n : all_nodes )
	{
		out.push_back( n.mins[0] );
		out.push_back( n.mins[1] );
		out.push_back( n.mins[2] );
		out.push_back( n.maxs[0] );
		out.push_back( n.maxs[1] );
		out.push_back( n.maxs[2] );
		out.push_back( UintAsFloat( n.left_or_first ));
		out.push_back( UintAsFloat( n.right_or_count ));
	}

	// Triangles (10 floats each: v0, e1, e2, alphaMetaOfs)
	uint32_t cur_alpha_meta = alpha_meta_ofs;
	for( const StudioTriBuild &t : all_tris )
	{
		out.push_back( t.v0[0] ); out.push_back( t.v0[1] ); out.push_back( t.v0[2] );
		out.push_back( t.e1[0] ); out.push_back( t.e1[1] ); out.push_back( t.e1[2] );
		out.push_back( t.e2[0] ); out.push_back( t.e2[1] ); out.push_back( t.e2[2] );
		if( t.alpha_tex >= 0 )
		{
			out.push_back( UintAsFloat( cur_alpha_meta ));
			cur_alpha_meta += 9u;
		}
		else
		{
			out.push_back( UintAsFloat( 0u ));
		}
	}

	// Alpha triangle metadata (9 floats each: st0, st1, st2, width, height, bitsOfs)
	for( const StudioTriBuild &t : all_tris )
	{
		if( t.alpha_tex < 0 ) continue;
		const AlphaTexPacked &at = alpha_texs[t.alpha_tex];
		out.push_back( t.st[0] ); out.push_back( t.st[1] );
		out.push_back( t.st[2] ); out.push_back( t.st[3] );
		out.push_back( t.st[4] ); out.push_back( t.st[5] );
		out.push_back( UintAsFloat( at.width ));
		out.push_back( UintAsFloat( at.height ));
		out.push_back( UintAsFloat( alpha_bits_ofs + at.word_ofs ));
	}

	// 1-bit alpha bitmaps
	for( uint32_t w : alpha_words )
	{
		out.push_back( UintAsFloat( w ));
	}

	return true;
}

bool StudioSphereNearAny( const vec3_t center, vec_t radius )
{
	return ( g_studio_bounds_valid && StudioOverlap( center, center, radius ) )
	    || OpaqueSphereNearAny( center, radius );
}

char g_moddir[_MAX_PATH] = "";	// -moddir

// =====================================================================================
//  Where the .mdl files are
//      First the folder above the map's (a map compiled from <mod>/maps finds
//      them there), then the game: the -moddir folder, or Counter-Strike in a
//      Steam library when none is given. In the game the same folders the
//      engine reads: <mod>_addon, <mod>, <mod>_downloads and valve.
// =====================================================================================
static std::vector<std::string> g_modelpaths;
static std::map<std::string, int> g_missingmodels;	// name -> entities using it

static bool IsDir( const std::string &path )
{
	struct stat st;
	return !stat( path.c_str(), &st ) && ( st.st_mode & S_IFDIR );
}

static std::string TrimSlashes( std::string path )
{
	while( !path.empty() && ( path.back() == '/' || path.back() == '\\' ))
		path.pop_back();
	return path;
}

static void AddModelPath( const std::string &dir )
{
	// stat fails on Windows with a trailing slash
	std::string path = TrimSlashes( dir );
	if( path.empty() || !IsDir( path )) return;
	path += "/";
	FlipSlashes( &path[0] );
	for( const std::string &known : g_modelpaths )
	{
		if( !Q_stricmp( known.c_str(), path.c_str() )) return;
	}
	g_modelpaths.push_back( path );
}

static void AddGamePaths( const std::string &moddir )
{
	const std::string mod = TrimSlashes( moddir );
	const size_t slash = mod.find_last_of( "/\\" );
	const std::string root = slash == std::string::npos ? "." : mod.substr( 0, slash );
	AddModelPath( mod + "_addon" );
	AddModelPath( mod );
	AddModelPath( mod + "_downloads" );
	AddModelPath( root + "/valve" );
}

// Steam folders that may hold steamapps: the install itself, and every
// library listed in its libraryfolders.vdf
static std::vector<std::string> SteamLibraries( void )
{
	std::vector<std::string> roots, libraries;
#ifdef SYSTEM_WIN32
	char steam[MAX_PATH];
	DWORD size = sizeof( steam );
	if( RegGetValueA( HKEY_CURRENT_USER, "Software\\Valve\\Steam", "SteamPath", RRF_RT_REG_SZ, NULL, steam, &size ) == ERROR_SUCCESS )
		roots.push_back( steam );
#else
	const char *home = getenv( "HOME" );
	if( home )
	{
		roots.push_back( std::string( home ) + "/.steam/steam" );
		roots.push_back( std::string( home ) + "/.local/share/Steam" );
	}
#endif
	for( const std::string &root : roots )
	{
		libraries.push_back( root );

		FILE *f = fopen(( root + "/steamapps/libraryfolders.vdf" ).c_str(), "rb" );
		if( !f ) continue;
		char line[1024];
		while( fgets( line, sizeof( line ), f ))
		{
			// "path"		"D:\\SteamLibrary"
			const char *key = strstr( line, "\"path\"" );
			if( !key ) continue;
			const char *open = strchr( key + 6, '"' );
			if( !open ) continue;
			std::string path;
			for( const char *c = open + 1; *c && *c != '"'; c++ )
			{
				if( *c == '\\' && c[1] ) c++;
				path += *c;
			}
			libraries.push_back( path );
		}
		fclose( f );
	}
	return libraries;
}

static void FindModelPaths( void )
{
	g_modelpaths.clear();
	// empty when the map was given without a folder: the current one
	AddModelPath( *g_Wadpath ? g_Wadpath : "." );

	if( *g_moddir )
	{
		if( !IsDir( g_moddir ))
			Warning( "-moddir: %s is not a folder", g_moddir );
		AddGamePaths( g_moddir );
		return;
	}

	for( const std::string &library : SteamLibraries() )
	{
		const std::string cstrike = library + "/steamapps/common/Half-Life/cstrike";
		if( IsDir( cstrike ))
		{
			AddGamePaths( cstrike );
			return;
		}
	}
}

// Full path of a model in the first folder that has it
static bool FindModelFile( const char *modelname, char *out, size_t outsize )
{
	for( const std::string &dir : g_modelpaths )
	{
		snprintf( out, outsize, "%s%s", dir.c_str(), modelname );
		FlipSlashes( out );
		if( q_exists( out )) return true;
	}
	return false;
}

static void StudioFingerprintBytes(uint64_t& hash, const void* data, size_t size)
{
	const byte* bytes = (const byte*)data;
	for (size_t i = 0; i < size; ++i)
	{
		hash ^= bytes[i];
		hash *= UINT64_C(1099511628211);
	}
}

uint64_t StudioModelFingerprint(void)
{
	uint64_t hash = UINT64_C(1469598103934665603);
	StudioFingerprintBytes(hash, &num_models, sizeof(num_models));
	for (int i = 0; i < num_models; ++i)
	{
		const model_t* model = &models[i];
		StudioFingerprintBytes(hash, model->name, strlen(model->name) + 1);
		StudioFingerprintBytes(hash, model->origin, sizeof(model->origin));
		StudioFingerprintBytes(hash, model->angles, sizeof(model->angles));
		StudioFingerprintBytes(hash, model->scale, sizeof(model->scale));
		StudioFingerprintBytes(hash, &model->trace_mode, sizeof(model->trace_mode));
		StudioFingerprintBytes(hash, &model->body, sizeof(model->body));
		StudioFingerprintBytes(hash, &model->skin, sizeof(model->skin));
		StudioFingerprintBytes(hash, &model->has_lightspot, sizeof(model->has_lightspot));
		StudioFingerprintBytes(hash, model->lightspot, sizeof(model->lightspot));
		StudioFingerprintBytes(hash, &model->lightspot_radius, sizeof(model->lightspot_radius));

		const studiohdr_t* header = (const studiohdr_t*)model->extradata;
		if (header && header->length > 0)
		{
			StudioFingerprintBytes(hash, &header->length, sizeof(header->length));
			StudioFingerprintBytes(hash, header, (size_t)header->length);
		}
	}
	return hash;
}

model_t *LoadStudioModel( const char *modelname, const vec3_t origin, const vec3_t angles, const vec3_t scale, int body, int skin, int trace_mode )
{
	if( num_models >= MAX_MODELS )
	{
		Developer( DEVELOPER_LEVEL_ERROR, "LoadStudioModel: MAX_MODELS exceeded\n" );
		return NULL;
	}
	char path[_MAX_PATH];
	if( !FindModelFile( modelname, path, sizeof( path )))
	{
		std::string key = modelname;
		for( char &c : key )
			c = c == '\\' ? '/' : (char)tolower( (unsigned char)c );
		g_missingmodels[key]++;
		return NULL;
	}

	// the name, not the full path: it has to fit name[64]
	model_t *m = &models[num_models];
	memset( m, 0, sizeof( *m ));
	safe_strncpy(m->name, modelname, sizeof(m->name));
	FlipSlashes(m->name);
	const int filelen = LoadFile(path, (char**)&m->extradata);

	studiohdr_t *phdr = (studiohdr_t *)m->extradata;
	if( !phdr || filelen < (int)sizeof( studiohdr_t ) || phdr->ident != 0x54534449 || phdr->version != 10 || phdr->length < (int)sizeof( studiohdr_t ) || phdr->length > filelen )
	{
		Warning( "LoadStudioModel: invalid studio model %s, it casts no shadow", modelname );
		if( m->extradata )
		{
			Free( m->extradata );
			m->extradata = NULL;
		}
		return NULL;
	}

	// well the textures place in separate file (very stupid case)
	if( phdr->numtextures == 0 )
	{
		char texpath[_MAX_PATH];
		byte *texdata = NULL, *moddata;
		studiohdr_t *thdr, *newhdr;

		// <name>T.mdl, next to the model
		safe_strncpy(texpath, path, sizeof(texpath));
		StripExtension(texpath);
		safe_strncat(texpath, "T.mdl", sizeof(texpath));

		if( !q_exists( texpath ))
		{
			Warning( "LoadStudioModel: missing external texture model %s for %s, it casts no shadow", texpath, modelname );
			Free( m->extradata );
			m->extradata = NULL;
			return NULL;
		}

		const int texlen = LoadFile(texpath, (char**)&texdata);
		moddata = (byte *)m->extradata;
		phdr = (studiohdr_t *)moddata;
		thdr = (studiohdr_t *)texdata;

		if( !thdr || texlen < (int)sizeof( studiohdr_t ) || thdr->length < (int)sizeof( studiohdr_t ) || thdr->length > texlen || thdr->numtextures <= 0 )
		{
			Warning( "LoadStudioModel: invalid external texture model %s for %s, it casts no shadow", texpath, modelname );
			Free( moddata );
			if( texdata ) Free( texdata );
			m->extradata = NULL;
			return NULL;
		}

		// merge textures with main model buffer
		m->extradata = malloc( phdr->length + thdr->length - sizeof( studiohdr_t ));	// we don't need two headers
		memcpy( m->extradata, moddata, phdr->length );
		memcpy( (byte *)m->extradata + phdr->length, texdata + sizeof( studiohdr_t ), thdr->length - sizeof( studiohdr_t ));

		// merge header
		newhdr = (studiohdr_t *)m->extradata;
		const int reloc = phdr->length - (int)sizeof( studiohdr_t );

		newhdr->numskinfamilies = thdr->numskinfamilies;
		newhdr->numtextures = thdr->numtextures;
		newhdr->numskinref = thdr->numskinref;
		newhdr->textureindex = thdr->textureindex + reloc;
		newhdr->skinindex = thdr->skinindex + reloc;
		newhdr->texturedataindex = thdr->texturedataindex + reloc;
		newhdr->length = phdr->length + thdr->length - (int)sizeof( studiohdr_t );

		// and finally merge datapointers for textures
		mstudiotexture_t *ptexture = (mstudiotexture_t *)(((byte *)newhdr) + newhdr->textureindex);
		for( int i = 0; i < newhdr->numtextures; i++ )
		{
			ptexture[i].index += reloc;
		}

		free( moddata );
		free( texdata );
	}

	VectorCopy( origin, m->origin );
	VectorCopy( angles, m->angles );
	VectorCopy( scale, m->scale );

	m->trace_mode = trace_mode;

	m->body = body;
	m->skin = skin;

	if( !m->mesh.StudioConstructMesh( m ))
	{
		Warning( "LoadStudioModel: couldn't build shadow mesh for %s, it casts no shadow", modelname );
		m->mesh.FreeMesh();
		Free( m->extradata );
		memset( m, 0, sizeof( *m ));
		return NULL;
	}

	num_models++;
	return m;
}

// =====================================================================================
//  Where the game lights a studio model from
//      The engine (R_StudioDynamicLight) first looks from the model toward the
//      sun (sv_skyvec). If that line reaches the sky, the model takes
//      sv_skycolor and no lightmap is read. Otherwise R_LightPoint follows
//      sv_skyvec (straight down without a light_environment) for 2048 units and
//      reads the single lightmap texel of the first face it crosses. The whole
//      model gets that one color, so a model shadowing that texel goes black.
// =====================================================================================
#define GAME_LIGHTPOINT_RANGE	2048.0

// rendermode values of the game (const.h)
#define RENDER_NORMAL		0
#define RENDER_TRANSADD		5

static void SetVec( vec3_t v, vec_t x, vec_t y, vec_t z )
{
	v[0] = x;
	v[1] = y;
	v[2] = z;
}

static vec3_t g_game_skyvec;	// sv_skyvec: the direction sunlight travels in

static void FindGameSkyVec( void )
{
	VectorClear( g_game_skyvec );

	// light_environment sets the cvars when it spawns, so the last one wins;
	// info_sunlight exists to say which one it is
	const entity_t *sun = NULL;
	for( int i = 0; i < g_numentities; i++ )
	{
		const char *classname = ValueForKey( &g_entities[i], "classname" );
		if( !strcmp( classname, "info_sunlight" ))
		{
			sun = &g_entities[i];
			break;
		}
		if( !strcmp( classname, "light_environment" ))
			sun = &g_entities[i];
	}
	if( !sun ) return;

	// same angle rules as the sun in CreateDirectLights
	vec3_t angles;
	GetVectorForKey( sun, "angles", angles );
	vec_t angle = FloatForKey( sun, "angle" );
	if( angle == ANGLE_UP )
	{
		SetVec( g_game_skyvec, 0, 0, 1 );
		return;
	}
	if( angle == ANGLE_DOWN )
	{
		SetVec( g_game_skyvec, 0, 0, -1 );
		return;
	}
	if( !angle ) angle = angles[1];
	vec_t pitch = FloatForKey( sun, "pitch" );
	if( !pitch ) pitch = angles[0];

	g_game_skyvec[0] = (vec_t)( cos( angle / 180 * Q_PI ) * cos( pitch / 180 * Q_PI ));
	g_game_skyvec[1] = (vec_t)( sin( angle / 180 * Q_PI ) * cos( pitch / 180 * Q_PI ));
	g_game_skyvec[2] = (vec_t)sin( pitch / 180 * Q_PI );
}

// Port of the engine's RecursiveLightPoint over the world BSP. It does not stop
// at solid leaves: it takes the first face on a crossed node plane whose
// lightmap extents hold the crossing point.
static bool GameLightPoint_r( int nodenum, const vec3_t start, const vec3_t end, vec3_t texel_out, vec_t &radius_out )
{
	if( nodenum < 0 ) return false;

	const dnode_t *node = &g_dnodes[nodenum];
	const dplane_t *plane = &g_dplanes[node->planenum];
	const vec_t front = DotProduct( start, plane->normal ) - plane->dist;
	const vec_t back = DotProduct( end, plane->normal ) - plane->dist;
	const int side = front < 0;

	if(( back < 0 ) == side )
		return GameLightPoint_r( node->children[side], start, end, texel_out, radius_out );

	vec3_t mid;
	const vec_t frac = front / ( front - back );
	for( int k = 0; k < 3; k++ )
		mid[k] = start[k] + ( end[k] - start[k] ) * frac;

	if( GameLightPoint_r( node->children[side], start, mid, texel_out, radius_out ))
		return true;

	for( int i = 0; i < node->numfaces; i++ )
	{
		const int facenum = node->firstface + i;
		const texinfo_t *tex = &g_texinfo[ParseTexinfoForFace( &g_dfaces[facenum] )];
		if( tex->flags & TEX_SPECIAL ) continue; // no lightmap

		int mins[2], maxs[2];
		GetFaceExtents( facenum, mins, maxs );

		int texel[2];
		bool inside = true;
		for( int j = 0; j < 2 && inside; j++ )
		{
			const int st = (int)( DotProduct( mid, tex->vecs[j] ) + tex->vecs[j][3] );
			const int d = st - mins[j] * TEXTURE_STEP;
			if( d < 0 || d > ( maxs[j] - mins[j] ) * TEXTURE_STEP )
				inside = false;
			texel[j] = mins[j] * TEXTURE_STEP + ( d >> 4 ) * TEXTURE_STEP;
		}
		if( !inside ) continue;

		// the texel sits on the lightmap grid, up to one texel away from mid:
		// solve s, t and the plane for its position
		const vec_t *a = tex->vecs[0], *b = tex->vecs[1], *n = plane->normal;
		const vec_t rs = texel[0] - a[3], rt = texel[1] - b[3], rn = plane->dist;
		const vec_t det = a[0] * ( b[1] * n[2] - b[2] * n[1] ) - a[1] * ( b[0] * n[2] - b[2] * n[0] ) + a[2] * ( b[0] * n[1] - b[1] * n[0] );
		if( fabs( det ) > NORMAL_EPSILON )
		{
			texel_out[0] = ( rs * ( b[1] * n[2] - b[2] * n[1] ) - a[1] * ( rt * n[2] - b[2] * rn ) + a[2] * ( rt * n[1] - b[1] * rn )) / det;
			texel_out[1] = ( a[0] * ( rt * n[2] - b[2] * rn ) - rs * ( b[0] * n[2] - b[2] * n[0] ) + a[2] * ( b[0] * rn - rt * n[0] )) / det;
			texel_out[2] = ( a[0] * ( b[1] * rn - rt * n[1] ) - a[1] * ( b[0] * rn - rt * n[0] ) + rs * ( b[0] * n[1] - b[1] * n[0] )) / det;
		}
		else
		{
			VectorCopy( mid, texel_out );
		}

		// the texel blurs the light samples around it (lmcache_side in
		// lightmap.cpp): reach the farthest one, diagonally
		const vec_t scale = qmin( VectorLength( a ), VectorLength( b ));
		const vec_t texel_size = scale > NORMAL_EPSILON ? TEXTURE_STEP / scale : TEXTURE_STEP;
		const int density = g_extra && !g_fastmode ? 3 : 1;
		const int blur_side = (int)ceil(( 0.5 * g_blur * density - 0.5 ) * ( 1 - NORMAL_EPSILON ));
		const vec_t spacing = texel_size / density;
		radius_out = blur_side * spacing * (vec_t)1.41421356 + 0.5f * spacing;
		return true;
	}

	return GameLightPoint_r( node->children[!side], mid, end, texel_out, radius_out );
}

enum gamelight_t
{
	GAMELIGHT_SKY,		// lit by sv_skycolor, the lightmap is not read
	GAMELIGHT_TEXEL,	// lit by one lightmap texel
	GAMELIGHT_NONE		// no lightmap along the line: drawn black
};

static gamelight_t FindGameLightSpot( const vec3_t origin, vec3_t texel_out, vec_t &radius_out )
{
	vec3_t dir, src, end;
	VectorCopy( g_game_skyvec, dir );
	if( VectorCompare( dir, vec3_origin ))
		SetVec( dir, 0, 0, -1 );

	VectorCopy( origin, src );
	src[2] -= dir[2] * 8.0f;

	if( !VectorCompare( g_game_skyvec, vec3_origin ))
	{
		VectorMA( src, -GAME_LIGHTPOINT_RANGE, dir, end );
		if( TestLine( src, end ) == CONTENTS_SKY )
			return GAMELIGHT_SKY;
	}

	VectorMA( src, GAME_LIGHTPOINT_RANGE, dir, end );
	if( GameLightPoint_r( g_dmodels[0].headnode[0], src, end, texel_out, radius_out ))
		return GAMELIGHT_TEXEL;
	return GAMELIGHT_NONE;
}

static bool IsStudioModelName( const char *model )
{
	const size_t len = strlen( model );
	return model[0] != '*' && len > 4 && !Q_stricmp( model + len - 4, ".mdl" );
}

// -studioshadowall leaves out models the game draws see-through
static bool IsOpaqueRenderMode( const entity_t *e )
{
	// renderamt defaults to 0, which hides the model in any other mode
	const int rendermode = IntForKey( e, "rendermode" );
	if( rendermode == RENDER_NORMAL )
		return true;
	if( rendermode == RENDER_TRANSADD )
		return false;
	return IntForKey( e, "renderamt" ) >= 255;
}

// Point entities whose model key only tells the editor what to draw. The game
// never sets that model on them, so they are invisible: the player spawns
// carry models/player/gsg9/gsg9.mdl in the CS FGD.
static bool GameDrawsModel( const char *classname )
{
	return Q_strnicmp( classname, "info_", 5 )
		&& Q_strnicmp( classname, "light", 5 )
		&& Q_strnicmp( classname, "path_", 5 );
}

// =====================================================================================
//  LoadStudioModels
// =====================================================================================
void LoadStudioModels( void )
{
	memset( models, 0, sizeof( models ));
	num_models = 0;

	FindGameSkyVec();
	FindModelPaths();
	g_missingmodels.clear();

	int count_sky = 0, count_texel = 0, count_dark = 0, count_spots = 0;

	for( int i = 0; i < g_numentities; i++ )
	{
		const char *name, *model;
		vec3_t origin, angles;

		entity_t* e = &g_entities[i];
		name = ValueForKey( e, "classname" );
		model = ValueForKey( e, "model" );
		GetVectorForKey( e, "origin", origin );

		// what the game will light this model with, for every .mdl on the map
		gamelight_t gamelight = GAMELIGHT_NONE;
		vec3_t lightspot;
		vec_t lightspot_radius = 0;
		const bool studio = IsStudioModelName( model ) && GameDrawsModel( name );
		if( studio )
		{
			gamelight = FindGameLightSpot( origin, lightspot, lightspot_radius );
			if( gamelight == GAMELIGHT_SKY )
				count_sky++;
			else if( gamelight == GAMELIGHT_TEXEL )
				count_texel++;
			else
			{
				count_dark++;
				const dleaf_t *leaf = PointInLeaf( origin );
				Warning( "%s (%s) at (%.0f %.0f %.0f) has no lightmap below it: the game will draw it black%s",
					name, model, origin[0], origin[1], origin[2],
					leaf->contents == CONTENTS_SOLID ? ". Its origin is inside a solid brush" : "" );
			}
		}

		if( !g_studioshadow ) continue;

		if( !Q_stricmp( name, "env_static" ))
		{
			int spawnflags = IntForKey( e, "spawnflags" );
			if( spawnflags & 4 ) continue; // shadow disabled
		
			model = ValueForKey( e, "model" );

			if( !model || !*model )
			{
				Developer( DEVELOPER_LEVEL_WARNING, "env_static has empty model field\n" );
				continue;
			}
		}
		else if( *ValueForKey( e, "zhlt_studioshadow" ))
		{
			if( !IntForKey( e, "zhlt_studioshadow" ) || !*model )
				continue;
		}
		else if( !g_studioshadowall || !studio || !IsOpaqueRenderMode( e ))
		{
			continue;
		}

		GetVectorForKey( e, "angles", angles );

		angles[0] = -angles[0]; // Stupid quake bug workaround
		int trace_mode = SHADOW_NORMAL;	// default mode

		// make sure what field is present
		if( strcmp( ValueForKey( e, "zhlt_shadowmode" ), "" ))
			trace_mode = IntForKey( e, "zhlt_shadowmode" );

		int body = IntForKey( e, "body" );
		int skin = IntForKey( e, "skin" );

		float scale = FloatForKey( e, "scale" );
		vec3_t xform;

		GetVectorForKey( e, "xform", xform );

		if( VectorCompare( xform, vec3_origin ))
			VectorFill( xform, scale );

		// check xform values
		if( xform[0] < 0.01f ) xform[0] = 1.0f;
		if( xform[1] < 0.01f ) xform[1] = 1.0f;
		if( xform[2] < 0.01f ) xform[2] = 1.0f;
		if( xform[0] > 16.0f ) xform[0] = 16.0f;
		if( xform[1] > 16.0f ) xform[1] = 16.0f;
		if( xform[2] > 16.0f ) xform[2] = 16.0f;

		model_t *m = LoadStudioModel( model, origin, angles, xform, body, skin, trace_mode );

		// keep the texel the game reads out of this model's own shadow, or the
		// model darkens itself; with the sun on it the game never reads it
		if( m && g_studiolightspot && gamelight == GAMELIGHT_TEXEL )
		{
			m->has_lightspot = true;
			VectorCopy( lightspot, m->lightspot );
			m->lightspot_radius = lightspot_radius;
			count_spots++;
		}
	}

	BuildStudioBounds();
	Log( "%i opaque studio models\n", num_models );
	if( !g_missingmodels.empty() )
	{
		for( const auto &missing : g_missingmodels )
		{
			Warning( "LoadStudioModel: couldn't find %s (%i %s), it casts no shadow",
				missing.first.c_str(), missing.second, missing.second == 1 ? "entity" : "entities" );
		}
		Log( "Models were looked for in:\n" );
		for( const std::string &dir : g_modelpaths )
			Log( "    %s\n", dir.c_str() );
		if( !*g_moddir )
			Log( "Use -moddir <game>/cstrike (or the mod's folder) to read them from the game\n" );
	}
	if( count_sky + count_texel + count_dark )
	{
		Log( "studio models lit in game: %i by the sun, %i by a lightmap texel, %i black\n", count_sky, count_texel, count_dark );
	}
	if( count_spots )
	{
		Log( "%i shadowing models keep their own light texel unshadowed\n", count_spots );
	}
}

void FreeStudioModels( void )
{
	for( int i = 0; i < num_models; i++ )
	{
		model_t *m = &models[i];

		// first, delete the mesh
		m->mesh.FreeMesh();

		// unload the model
		Free( m->extradata );
	}

	memset( models, 0, sizeof( models ));
	num_models = 0;
	g_studio_bounds_valid = false;
	studio_node_count = 0;
}

void MoveBounds( const vec3_t start, const vec3_t mins, const vec3_t maxs, const vec3_t end, vec3_t outmins, vec3_t outmaxs )
{
	for( int i = 0; i < 3; i++ )
	{
		if( end[i] > start[i] )
		{
			outmins[i] = start[i] + mins[i] - 1.0f;
			outmaxs[i] = end[i] + maxs[i] + 1.0f;
		}
		else
		{
			outmins[i] = end[i] + mins[i] - 1.0f;
			outmaxs[i] = start[i] + maxs[i] + 1.0f;
		}
	}
}

void StudioBeamCandidates( const vec3_t lo, const vec3_t hi, const vec3_t target, studio_candidates_t &out )
{
	out.count = 0;
	out.last_leaf = 0;
	if( !g_studio_bounds_valid ) return;
	// Regression control: visit the complete scene BVH for every ray.
	static const bool enabled = [] {
		const char *value = std::getenv( "SDHLT_CPU_STUDIO_BEAM" );
		return !value || std::strcmp( value, "0" ) != 0;
	}();
	if( !enabled )
	{
		out.count = -1;
		return;
	}
	// At t from the light, the entire beam fits in target + t * [lo-target, hi-target].
	// Intersect that interval against each slab. Reject only when there is no
	// common t. The extra unit covers float rounding in StudioSegment.
	const auto intersects = [&]( const vec3_t mins, const vec3_t maxs )
	{
		double near_t = 0, far_t = 1;
		for( int k = 0; k < 3; ++k )
		{
			const double origin = target[k];
			const double u = hi[k] - origin, v = lo[k] - origin;
			const double a = mins[k] - origin - 1, b = maxs[k] - origin + 1;
			if( a > 0 )
			{
				if( u < a ) return false;
				near_t = qmax( near_t, a / u );
			}
			else if( u < a )
				far_t = qmin( far_t, a / u );
			if( b < 0 )
			{
				if( v > b ) return false;
				near_t = qmax( near_t, b / v );
			}
			else if( v > b )
				far_t = qmin( far_t, b / v );
			if( near_t > far_t ) return false;
		}
		return true;
	};
	AnyStudioHit( intersects, [&]( int i )
	{
		// A single prop can cover a room even if none of its triangles
		// crosses this beam. Only SHADOW_NORMAL uses a geometric ray
		// through the mesh tree. Keep swept-box modes conservative.
		const mmesh_t *mesh = models[i].mesh.GetMesh();
		if( !mesh )
			return false;
		if( mesh->nodes && mesh->trace_mode == SHADOW_NORMAL )
		{
			const uint end = mesh->nodes[0].skip;
			uint n = 0;
			for( int budget = 64; n < end && budget > 0; --budget )
			{
				const mesh_bvh_node_t &node = mesh->nodes[n];
				if( !intersects( node.mins, node.maxs ) )
					n = node.skip;
				else if( node.count )
					break;
				else
					++n;
			}
			if( n == end )
				return false;
		}
		if( out.count == sizeof(out.models) / sizeof(out.models[0]) )
		{
			out.count = -1;
			return true;
		}
		out.models[out.count++] = (unsigned short)i;
		return false;
	} );
}

bool TestSegmentAgainstStudioList( const vec_t* p1, const vec_t* p2, studio_candidates_t *candidates )
{
	if( !num_models || !g_studio_bounds_valid ) return false; // easy out
	const StudioSegment segment( p1, p2 );
	TraceMesh trm;
	bool ready = false;
	const auto test = [&]( int i )
	{
		model_t *m = &models[i];

		if( m->has_lightspot )
		{
			const vec_t r2 = m->lightspot_radius * m->lightspot_radius;
			vec3_t d1, d2;
			VectorSubtract( p1, m->lightspot, d1 );
			VectorSubtract( p2, m->lightspot, d2 );
			if( DotProduct( d1, d1 ) < r2 || DotProduct( d2, d2 ) < r2 )
				return false; // the texel the game lights this model from
		}

		mmesh_t *pMesh = m->mesh.GetMesh();

		if( !pMesh )
			return false;

		if( !ready )
		{
			trm.SetupTrace( p1, p2 );
			ready = true;
		}
		trm.SetTraceModExtradata( m->extradata );
		trm.SetTraceMesh( pMesh );
		// The beam belongs to one tile and one light on this worker.
		const bool first = candidates && candidates->count > 0 && candidates->models[0] == i;
		return trm.DoTrace( first ? &candidates->last_leaf : nullptr );
	};
	if( !candidates || candidates->count < 0 )
		return AnyStudioHit( segment, test );
	for( int k = 0; k < candidates->count; ++k )
	{
		const int i = candidates->models[k];
		if( segment( g_studio_mins[i], g_studio_maxs[i] ) && test( i ) )
			return true;
	}
	return false;
}

bool StudioBoxIntersectsAABB( const vec3_t lo, const vec3_t hi )
{
	return g_studio_bounds_valid && StudioOverlap( lo, hi, 1.0f );
}

bool StudioRayBoxMayHit( const vec3_t tile_min, const vec3_t tile_max, const vec3_t ray_vec, double max_t )
{
	if( !num_models || !g_studio_bounds_valid )
		return false;
	const vec3_t zero = { 0.0f, 0.0f, 0.0f };
	const vec3_t ray_end = {
		(vec_t)( ray_vec[0] * max_t ),
		(vec_t)( ray_vec[1] * max_t ),
		(vec_t)( ray_vec[2] * max_t )
	};
	const StudioSegment segment( zero, ray_end );
	return AnyStudioHit( [&]( const vec3_t bmins, const vec3_t bmaxs )
	{
		const vec3_t emin = {
			bmins[0] - tile_max[0] - 1.0f,
			bmins[1] - tile_max[1] - 1.0f,
			bmins[2] - tile_max[2] - 1.0f
		};
		const vec3_t emax = {
			bmaxs[0] - tile_min[0] + 1.0f,
			bmaxs[1] - tile_min[1] + 1.0f,
			bmaxs[2] - tile_min[2] + 1.0f
		};
		return segment( emin, emax );
	}, []( int ){ return true; } );
}
