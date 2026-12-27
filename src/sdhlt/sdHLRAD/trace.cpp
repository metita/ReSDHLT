#include <vector>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include "cmdlib.h"
#include "mathlib.h"
#include "bspfile.h"
#include "log.h" //--vluzacn
#include "winding.h"
#include "qrad.h"
#include "profiling.h"
#include "gpu_gather.h"
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

// #define      ON_EPSILON      0.001

typedef struct tnode_s
{
    planetypes      type;
    vec3_t          normal;
    float           dist;
    int             children[2];
    int             pad;
} tnode_t;

static tnode_t* tnodes;
static tnode_t* tnode_p;
static bool     s_tnodes_have_sky = false;
static bool     s_verify_packets = false;

/*
 * ==============
 * MakeTnode
 * 
 * Converts the disk node structure into the efficient tracing structure
 * ==============
 */
static void     MakeTnode(const int nodenum)
{
    tnode_t*        t;
    dplane_t*       plane;
    int             i;
    dnode_t*        node;

    t = tnode_p++;

    node = g_dnodes + nodenum;
    plane = g_dplanes + node->planenum;

    t->type = plane->type;
    VectorCopy(plane->normal, t->normal);
	if (plane->normal[(plane->type)%3] < 0)
		if (plane->type < 3)
			Warning ("MakeTnode: negative plane");
		else
			Developer (DEVELOPER_LEVEL_MESSAGE, "Warning: MakeTnode: negative plane\n");
    t->dist = plane->dist;

    for (i = 0; i < 2; i++)
    {
        if (node->children[i] < 0)
        {
            const int c = g_dleafs[-node->children[i] - 1].contents;
            t->children[i] = c;
            if (c == CONTENTS_SKY)
                s_tnodes_have_sky = true;
        }
        else
        {
            t->children[i] = tnode_p - tnodes;
            MakeTnode(node->children[i]);
        }
    }

}

/*
 * =============
 * MakeTnodes
 * 
 * Loads the node structure out of a .bsp file to be used for light occlusion
 * =============
 */
#if 0 // turn on for debugging. --vluzacn
#include <windows.h>
 #define PERR(bSuccess, api){if(!(bSuccess)) printf("%s:Error %d from %s \
    on line %d\n", __FILE__, GetLastError(), api, __LINE__);}
 void cls( HANDLE hConsole )
 {
    COORD coordScreen = { 0, 0 };    /* here's where we'll home the
                                        cursor */ 
    BOOL bSuccess;
    DWORD cCharsWritten;
    CONSOLE_SCREEN_BUFFER_INFO csbi; /* to get buffer info */ 
    DWORD dwConSize;                 /* number of character cells in
                                        the current buffer */ 

    /* get the number of character cells in the current buffer */ 

    bSuccess = GetConsoleScreenBufferInfo( hConsole, &csbi );
    PERR( bSuccess, "GetConsoleScreenBufferInfo" );
    dwConSize = csbi.dwSize.X * csbi.dwSize.Y;

    /* fill the entire screen with blanks */ 

    bSuccess = FillConsoleOutputCharacter( hConsole, (TCHAR) ' ',
       dwConSize, coordScreen, &cCharsWritten );
    PERR( bSuccess, "FillConsoleOutputCharacter" );

    /* get the current text attribute */ 

    bSuccess = GetConsoleScreenBufferInfo( hConsole, &csbi );
    PERR( bSuccess, "ConsoleScreenBufferInfo" );

    /* now set the buffer's attributes accordingly */ 

    bSuccess = FillConsoleOutputAttribute( hConsole, csbi.wAttributes,
       dwConSize, coordScreen, &cCharsWritten );
    PERR( bSuccess, "FillConsoleOutputAttribute" );

    /* put the cursor at (0, 0) */ 

    bSuccess = SetConsoleCursorPosition( hConsole, coordScreen );
    PERR( bSuccess, "SetConsoleCursorPosition" );
    return;
 }
#include <conio.h>
void ViewTNode ()
{
	int nodecount;
	int nodes[128];
	int parents[128];
	int selection;
	int linestart;
	nodes[0] = 0;
	parents[0] = -1;
	nodecount = 1;
	selection = 0;
	linestart = 0;
	HANDLE hConsole = CreateFile("CONOUT$", GENERIC_WRITE|GENERIC_READ, FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, 0);
	while (1)
	{
		cls (hConsole);
		cprintf ("\nTNodes:\n");
		{
			int i;
			for (i=0; i<nodecount; i++)
				if (i>=linestart && i<linestart+30)
				{
					int j;
					if (i==selection)
						cprintf (">  ");
					else
						cprintf ("%3d", i);
					for (j=i; j=parents[j], j>=0;)
						cprintf ("|");
					if (nodes[i] == CONTENTS_SOLID)
						cprintf ("SOLID");
					else if (nodes[i] == CONTENTS_SKY)
						cprintf ("SKY");
					else if (nodes[i] < 0)
						cprintf ("EMPTY (%d)", nodes[i]);
					else
					{
						cprintf ("NODE %d", nodes[i]);
						tnode_t* tnode;
						tnode = &tnodes[nodes[i]];
						planetypes d[6] = {plane_x, plane_y, plane_z, plane_anyx, plane_anyy, plane_anyz};
						char s[6][16] = {"_X", "_Y", "_Z", "anyX", "anyY", "anyZ"};
						int k;
						for (k=0; k<6; k++)
							if (tnode->type == d[k])
							{
								cprintf (" %s", s[k]);
								break;
							}
						if (k == 6)
							cprintf (" type=%d", tnode->type);
						cprintf (" N,D=(%g,%g,%g),%g", tnode->normal[0], tnode->normal[1], tnode->normal[2], tnode->dist);
						cprintf (" C=(%d,%d)", tnode->children[0], tnode->children[1]);
						cprintf (" pad=%d", tnode->pad);
					}
					cprintf ("\n");
				}
			}
		int c;
		while (1)
		{
			switch (c=getch ())
			{
			case 'q':
				exit (0);
				break;
			case 224:
				break;
			case 72:
				cprintf ("KEY: UP\n");
				selection--;
				if (selection < 0)
					selection = 0;
				break;
			case 80:
				cprintf ("KEY: DOWN\n");
				selection++;
				if (selection > nodecount-1)
					selection = nodecount-1;
				break;
			case 73:
				cprintf ("KEY: PGUP\n");
				linestart -= 10;
				if (linestart < 0)
					linestart = 0;
				if (linestart >= nodecount)
					linestart = nodecount /10 *10;
				break;
			case 81:
				cprintf ("KEY: PGDOWN\n");
				linestart += 10;
				if (linestart < 0)
					linestart = 0;
				if (linestart >= nodecount)
					linestart = nodecount /10 *10;
				break;
			case 75:
				cprintf ("KEY: LEFT\n");
				{
					int i, j;
					for (i=0; i<nodecount; i++)
					{
						for (j=i; j=parents[j], j>=0;)
							if (j==selection)
								break;
						if (j>=0)
							break;
					}
					if (i>=nodecount)
					{
						if (parents[selection] >= 0)
							selection = parents[selection];
						break;
					}
				}
				{
					int map[128];
					int mcount = 0;
					int i;
					int j;
					for (i=0; i<nodecount; i++)
					{
						map[i] = mcount;
						for (j=i; j=parents[j], j>=0;)
							if (j==selection)
								map[i] = -1;
						if (map[i] >= 0)
							mcount++;
					}
					for (i=0; i<nodecount; i++)
					{
						if (map[i] >= 0)
						{
							nodes[map[i]] = nodes[i];
							if (parents[i] >= 0)
								parents[map[i]] = map[parents[i]];
						}
					}
					nodecount = mcount;
					selection = map[selection];
				}
				break;
			case 77:
				cprintf ("KEY: RIGHT\n");
				{
					if (nodes[selection] < 0)
						break;
					int j;
					for (j=0; j<nodecount; j++)
						if (parents[j] >= 0 && parents[j] == selection)
							break;
					if (j<nodecount)
						break;
					tnode_t* tnode;
					tnode = &tnodes[nodes[selection]];
					for (j=0; j<nodecount; j++)
						if (parents[j] >= 0 && parents[j] > selection)
							parents[j] += 2;
					for (j = nodecount-1; j > selection; j--)
					{
						nodes[j+2] = nodes[j];
						parents[j+2] = parents[j];
					}
					nodecount += 2;
					nodes[selection+1] = tnode->children[0];
					nodes[selection+2] = tnode->children[1];
					parents[selection+1] = selection;
					parents[selection+2] = selection;
				}
				break;
			default:
				cprintf ("KEY: U%d\n", c);
				continue;
			}
			break;
		}
	}
}
#endif
void            MakeTnodes(dmodel_t* /*bm*/)
{
    const char *verify = std::getenv("SDHLT_CPU_VERIFY_PACKETS");
    s_verify_packets = verify && !std::strcmp(verify, "1");
    // 32 byte align the structs
    tnodes = (tnode_t*)calloc((g_numnodes + 1), sizeof(tnode_t));

	// The alignment doesn't have any effect at all. --vluzacn
	int ofs = 31 - (int)(((uintptr_t)tnodes + (uintptr_t)31) & (uintptr_t)31);
	tnodes = (tnode_t *)((byte *)tnodes + ofs);
    tnode_p = tnodes;
    s_tnodes_have_sky = false;

    MakeTnode(0);
#if 0 //debug. vluzacn
	ViewTNode ();
#endif
}

// The GPU gather traces the same tree the CPU does, so it needs the same
// tnodes. They live here and nowhere else; this hands out a copy in the flat
// layout the kernel's Tnode struct expects, rather than exposing the array.
int             ExportTnodes(gputnode_t* out, int max)
{
    int count = (int)(tnode_p - tnodes);
    if (!out)
    {
        return count;
    }
    if (count > max)
    {
        return -1;
    }
    for (int i = 0; i < count; i++)
    {
        const tnode_t* t = &tnodes[i];
        gputnode_t* o = &out[i];
        o->normal[0] = (float)t->normal[0];
        o->normal[1] = (float)t->normal[1];
        o->normal[2] = (float)t->normal[2];
        o->dist = (float)t->dist;
        o->type = (int)t->type;
        o->children[0] = t->children[0];
        o->children[1] = t->children[1];
        o->pad = 0;
    }
    return count;
}

//==========================================================

// A ray is walked down the BSP with this, ~1.8 billion node visits per map, so
// the call overhead is worth removing where it is free to do so: the three tail
// positions (both children on one side, and the far half of a split segment)
// become a loop, and only the genuine two-way splits still recurse. Semantics
// are unchanged, node for node.
template<bool any_hit = false>
static int TestLine_r(const int node_in, const vec3_t start_in, const vec3_t stop_in
						   , int &linecontent
						   , vec_t *skyhit
						   )
{
    struct stackframe_t
    {
        int     node;
        vec3_t  start;
        vec3_t  stop;
    };
    stackframe_t    stack[64];
    int             sp = 0;

    int             node = node_in;
    vec3_t          start, stop;

    VectorCopy (start_in, start);
    VectorCopy (stop_in, stop);

    while (1)
    {
        PROF_CALL(PROF_TESTLINE_R);

        if (node < 0)
        {
            if (node == linecontent)
            {
                if (sp == 0)
                    return CONTENTS_EMPTY;
                --sp;
                node = stack[sp].node;
                VectorCopy(stack[sp].start, start);
                VectorCopy(stack[sp].stop, stop);
                continue;
            }
            if (node == CONTENTS_SOLID)
            {
                return CONTENTS_SOLID;
            }
            if (node == CONTENTS_SKY)
            {
                if (skyhit)
                {
                    VectorCopy (start, skyhit);
                }
                return CONTENTS_SKY;
            }
            if (linecontent)
            {
                return CONTENTS_SOLID;
            }
            linecontent = node;
            if (sp == 0)
                return CONTENTS_EMPTY;
            --sp;
            node = stack[sp].node;
            VectorCopy(stack[sp].start, start);
            VectorCopy(stack[sp].stop, stop);
            continue;
        }

        const tnode_t* const tnode = &tnodes[node];
        float front, back;
        if (tnode->type < plane_anyx)
        {
            const int axis = tnode->type;
            front = start[axis] - tnode->dist;
            back = stop[axis] - tnode->dist;
        }
        else
        {
            front = (start[0] * tnode->normal[0] + start[1] * tnode->normal[1] + start[2] * tnode->normal[2]) - tnode->dist;
            back = (stop[0] * tnode->normal[0] + stop[1] * tnode->normal[1] + stop[2] * tnode->normal[2]) - tnode->dist;
        }

        if (front > ON_EPSILON/2 && back > ON_EPSILON/2)
        {
            node = tnode->children[0];
            continue;
        }
        if (front < -ON_EPSILON/2 && back < -ON_EPSILON/2)
        {
            node = tnode->children[1];
            continue;
        }
        if (fabs(front) <= ON_EPSILON && fabs(back) <= ON_EPSILON)
        {
            const int r1 = TestLine_r<any_hit>(tnode->children[0], start, stop
                , linecontent
                , skyhit
                );
            if (r1 == CONTENTS_SOLID)
                return CONTENTS_SOLID;
            const int r2 = TestLine_r<any_hit>(tnode->children[1], start, stop
                , linecontent
                , skyhit
                );
            if (r2 == CONTENTS_SOLID)
                return CONTENTS_SOLID;
            if (r1 == CONTENTS_SKY || r2 == CONTENTS_SKY)
                return CONTENTS_SKY;
            if (sp == 0)
                return CONTENTS_EMPTY;
            --sp;
            node = stack[sp].node;
            VectorCopy(stack[sp].start, start);
            VectorCopy(stack[sp].stop, stop);
            continue;
        }
        const int side = (front - back) < 0;
        const int near_child = tnode->children[side];
        const int far_child = tnode->children[!side];
        // A shadow only needs to know if the entire segment is clear
        // in a single medium. Account for a terminal far side immediately.
        // Sky queries still need the first hit and its position.
        if (any_hit && far_child < 0)
        {
            if (far_child == CONTENTS_SOLID || far_child == CONTENTS_SKY ||
                (linecontent && linecontent != far_child))
                return CONTENTS_SOLID;
            linecontent = far_child;
        }
        // A terminal near half needs no stack frame. Preserve the entry
        // point for sky and the medium transition rules of the leaf path.
        // The coplanar case above must still visit both children.
        if (near_child < 0)
        {
            if (near_child == CONTENTS_SOLID)
                return CONTENTS_SOLID;
            if (near_child == CONTENTS_SKY)
            {
                if (skyhit)
                    VectorCopy(start, skyhit);
                return CONTENTS_SKY;
            }
            if (linecontent && linecontent != near_child)
                return CONTENTS_SOLID;
            linecontent = near_child;
            if (far_child < 0 && (far_child != CONTENTS_SKY || !skyhit))
            {
                node = far_child;
                continue;
            }
        }
        float frac = front / (front - back);
        if (frac < 0) frac = 0;
        if (frac > 1) frac = 1;
        vec3_t mid;
        mid[0] = start[0] + (stop[0] - start[0]) * frac;
        mid[1] = start[1] + (stop[1] - start[1]) * frac;
        mid[2] = start[2] + (stop[2] - start[2]) * frac;
        if (near_child < 0)
        {
            node = far_child;
            VectorCopy(mid, start);
        }
        else if (any_hit && far_child < 0)
        {
            node = near_child;
            VectorCopy(mid, stop);
        }
        else if (sp < 64)
        {
            stack[sp].node = far_child;
            VectorCopy(mid, stack[sp].start);
            VectorCopy(stop, stack[sp].stop);
            ++sp;
            node = near_child;
            VectorCopy(mid, stop);
        }
        else
        {
            const int r = TestLine_r<any_hit>(near_child, start, mid
                , linecontent
                , skyhit
                );
            if (r != CONTENTS_EMPTY)
                return r;
            node = far_child;
            VectorCopy(mid, start);
        }
    }
}

int             TestLine(const vec3_t start, const vec3_t stop
						 , vec_t *skyhit
						 )
{
    PROF_CALL(PROF_TESTLINE);
	int linecontent = 0;
    return TestLine_r(0, start, stop
		, linecontent
		, skyhit
		);
}

// =====================================================================================
//  FindTnodeForSphere
//      Exact BSP sphere classification: walks from root node 0 as long as the
//      sphere B(center, radius + ON_EPSILON) lies strictly on one side of the
//      splitting plane. Returns either:
//        - a negative leaf contents value (every segment inside the sphere stays
//          strictly inside this single leaf), or
//        - the lowest internal tnode index whose subtree contains the entire sphere.
// =====================================================================================
int             FindTnodeForSphere(const vec3_t center, vec_t radius)
{
    int             node = 0;
    const vec_t     r = radius + ON_EPSILON;

    while (node >= 0)
    {
        const tnode_t*  tnode = &tnodes[node];
        vec_t           d;
        switch (tnode->type)
        {
        case plane_x:
            d = center[0] - tnode->dist;
            break;
        case plane_y:
            d = center[1] - tnode->dist;
            break;
        case plane_z:
            d = center[2] - tnode->dist;
            break;
        default:
            d = (center[0] * tnode->normal[0] + center[1] * tnode->normal[1] + center[2] * tnode->normal[2]) - tnode->dist;
            break;
        }
        if (d > r)
        {
            node = tnode->children[0];
        }
        else if (d < -r)
        {
            node = tnode->children[1];
        }
        else
        {
            return node;
        }
    }
    return node;
}

// Descend only when every endpoint would take the exact same axial branch
// as TestLine_r. A tilted plane or contact with the split band stops proof.
int             RefineTnodeForAxialBounds(int node, const vec3_t mins, const vec3_t maxs)
{
    while (node >= 0)
    {
        const tnode_t* tnode = &tnodes[node];
        if (tnode->type > plane_z)
            break;
        const int axis = tnode->type;
        const float lo = mins[axis] - tnode->dist;
        const float hi = maxs[axis] - tnode->dist;
        if (lo > ON_EPSILON/2)
            node = tnode->children[0];
        else if (hi < -ON_EPSILON/2)
            node = tnode->children[1];
        else
            break;
    }
    return node;
}

// Find a coordinate that cannot affect a BSP trace anywhere inside this
// envelope. A crossing removes its axis. Tilted planes and expensive
// subtrees decline the shortcut. Keep a margin for rounded ray midpoints.
static unsigned AOTraceAxes(int node, const vec3_t mins, const vec3_t maxs, unsigned axes, int &budget)
{
    while (node >= 0 && axes != 7)
    {
        const tnode_t &n = tnodes[node];
        if (--budget < 0 || n.type >= plane_anyx)
            return 7;
        const int axis = n.type;
        if (mins[axis] - n.dist > 1.0f)
            node = n.children[0];
        else if (maxs[axis] - n.dist < -1.0f)
            node = n.children[1];
        else
        {
            axes = AOTraceAxes(n.children[0], mins, maxs, axes | (1u << axis), budget);
            node = n.children[1];
        }
    }
    return axes;
}

int AOIndependentAxis(int node, const vec3_t mins, const vec3_t maxs)
{
    int budget = 48;
    const unsigned axes = AOTraceAxes(node, mins, maxs, 0, budget);
    int result = -1;
    for (int k = 0; k < 3; ++k)
        if (!(axes & (1u << k)) && (result < 0 || maxs[k] - mins[k] > maxs[result] - mins[result]))
            result = k;
    return result;
}

static inline double BoxPlaneMargin(const vec3_t mins, const vec3_t maxs)
{
    const double mx = qmax(fabs((double)mins[0]), fabs((double)maxs[0]))
                    + qmax(fabs((double)mins[1]), fabs((double)maxs[1]))
                    + qmax(fabs((double)mins[2]), fabs((double)maxs[2]));
    return (double)ON_EPSILON + 1e-4 * mx + 1e-3;
}

// Descend through both axial and tilted BSP planes whenever the entire AABB
// lies strictly on one side of the splitting plane with conservative float margin.
int             RefineTnodeForBounds(int node, const vec3_t mins, const vec3_t maxs)
{
    const double margin = BoxPlaneMargin(mins, maxs);
    while (node >= 0)
    {
        const tnode_t* tnode = &tnodes[node];
        if (tnode->type < plane_anyx)
        {
            const int axis = tnode->type;
            const float lo = mins[axis] - tnode->dist;
            const float hi = maxs[axis] - tnode->dist;
            if (lo > ON_EPSILON / 2)
                node = tnode->children[0];
            else if (hi < -ON_EPSILON / 2)
                node = tnode->children[1];
            else
                break;
        }
        else
        {
            const double nx = tnode->normal[0], ny = tnode->normal[1], nz = tnode->normal[2];
            const double lo = (nx > 0.0 ? (double)mins[0] : (double)maxs[0]) * nx
                            + (ny > 0.0 ? (double)mins[1] : (double)maxs[1]) * ny
                            + (nz > 0.0 ? (double)mins[2] : (double)maxs[2]) * nz
                            - (double)tnode->dist;
            const double hi = (nx > 0.0 ? (double)maxs[0] : (double)mins[0]) * nx
                            + (ny > 0.0 ? (double)maxs[1] : (double)mins[1]) * ny
                            + (nz > 0.0 ? (double)maxs[2] : (double)mins[2]) * nz
                            - (double)tnode->dist;
            if (lo > margin)
                node = tnode->children[0];
            else if (hi < -margin)
                node = tnode->children[1];
            else
                break;
        }
    }
    return node;
}

static bool     TestBoxAllEmpty_r(int node, const vec3_t mins, const vec3_t maxs,
                                  double margin, int& content, int& budget)
{
    while (1)
    {
        if (node < 0)
        {
            if (node == CONTENTS_SOLID || node == CONTENTS_SKY)
                return false;
            if (!content)
                content = node;
            return node == content;
        }
        if (--budget < 0)
            return false;
        const tnode_t* tnode = &tnodes[node];
        double lo, hi;
        double m;
        if (tnode->type < plane_anyx)
        {
            const int axis = tnode->type;
            lo = (double)mins[axis] - (double)tnode->dist;
            hi = (double)maxs[axis] - (double)tnode->dist;
            m = ON_EPSILON;
        }
        else
        {
            const double nx = tnode->normal[0], ny = tnode->normal[1], nz = tnode->normal[2];
            lo = (nx > 0.0 ? (double)mins[0] : (double)maxs[0]) * nx
               + (ny > 0.0 ? (double)mins[1] : (double)maxs[1]) * ny
               + (nz > 0.0 ? (double)mins[2] : (double)maxs[2]) * nz
               - (double)tnode->dist;
            hi = (nx > 0.0 ? (double)maxs[0] : (double)mins[0]) * nx
               + (ny > 0.0 ? (double)maxs[1] : (double)mins[1]) * ny
               + (nz > 0.0 ? (double)maxs[2] : (double)mins[2]) * nz
               - (double)tnode->dist;
            m = margin;
        }
        const bool go_front = hi >= -m;
        const bool go_back = lo <= m;
        if (go_front && go_back)
        {
            if (!TestBoxAllEmpty_r(tnode->children[0], mins, maxs, margin, content, budget))
                return false;
            node = tnode->children[1];
        }
        else if (go_front)
        {
            node = tnode->children[0];
        }
        else
        {
            node = tnode->children[1];
        }
    }
}

bool            TestBoxAllEmpty(int node, const vec3_t mins, const vec3_t maxs, int& content, int& budget)
{
    return TestBoxAllEmpty_r(node, mins, maxs, BoxPlaneMargin(mins, maxs), content, budget);
}

static bool     TestBoxAllSolid_r(int node, const vec3_t mins, const vec3_t maxs,
                                  double margin, int& budget)
{
    while (1)
    {
        if (node < 0)
            return node == CONTENTS_SOLID;
        if (--budget < 0)
            return false;
        const tnode_t* tnode = &tnodes[node];
        double lo, hi;
        double m;
        if (tnode->type < plane_anyx)
        {
            const int axis = tnode->type;
            lo = (double)mins[axis] - (double)tnode->dist;
            hi = (double)maxs[axis] - (double)tnode->dist;
            m = ON_EPSILON;
        }
        else
        {
            const double nx = tnode->normal[0], ny = tnode->normal[1], nz = tnode->normal[2];
            lo = (nx > 0.0 ? (double)mins[0] : (double)maxs[0]) * nx
               + (ny > 0.0 ? (double)mins[1] : (double)maxs[1]) * ny
               + (nz > 0.0 ? (double)mins[2] : (double)maxs[2]) * nz
               - (double)tnode->dist;
            hi = (nx > 0.0 ? (double)maxs[0] : (double)mins[0]) * nx
               + (ny > 0.0 ? (double)maxs[1] : (double)mins[1]) * ny
               + (nz > 0.0 ? (double)maxs[2] : (double)mins[2]) * nz
               - (double)tnode->dist;
            m = margin;
        }
        const bool go_front = hi >= -m;
        const bool go_back = lo <= m;
        if (go_front && go_back)
        {
            if (!TestBoxAllSolid_r(tnode->children[0], mins, maxs, margin, budget))
                return false;
            node = tnode->children[1];
        }
        else if (go_front)
        {
            node = tnode->children[0];
        }
        else
        {
            node = tnode->children[1];
        }
    }
}

bool            TestBoxAllSolid(int node, const vec3_t mins, const vec3_t maxs, int& budget)
{
    return TestBoxAllSolid_r(node, mins, maxs, BoxPlaneMargin(mins, maxs), budget);
}

static bool     TestBoxNoSky_r(int node, const vec3_t mins, const vec3_t maxs, double margin, int& budget)
{
    while (1)
    {
        if (node < 0)
            return node != CONTENTS_SKY;
        if (--budget < 0)
            return false;
        const tnode_t* tnode = &tnodes[node];
        double lo, hi, m;
        if (tnode->type < plane_anyx)
        {
            const int axis = tnode->type;
            lo = (double)mins[axis] - (double)tnode->dist;
            hi = (double)maxs[axis] - (double)tnode->dist;
            m = ON_EPSILON;
        }
        else
        {
            const double nx = tnode->normal[0], ny = tnode->normal[1], nz = tnode->normal[2];
            lo = (nx > 0.0 ? (double)mins[0] : (double)maxs[0]) * nx
               + (ny > 0.0 ? (double)mins[1] : (double)maxs[1]) * ny
               + (nz > 0.0 ? (double)mins[2] : (double)maxs[2]) * nz
               - (double)tnode->dist;
            hi = (nx > 0.0 ? (double)maxs[0] : (double)mins[0]) * nx
               + (ny > 0.0 ? (double)maxs[1] : (double)mins[1]) * ny
               + (nz > 0.0 ? (double)maxs[2] : (double)mins[2]) * nz
               - (double)tnode->dist;
            m = margin;
        }
        const bool go_front = hi >= -m;
        const bool go_back = lo <= m;
        if (go_front && go_back)
        {
            if (!TestBoxNoSky_r(tnode->children[0], mins, maxs, margin, budget))
                return false;
            node = tnode->children[1];
        }
        else if (go_front)
        {
            node = tnode->children[0];
        }
        else
        {
            node = tnode->children[1];
        }
    }
}

int             ClassifyAOBoxFast(int node, const vec3_t seg_mins, const vec3_t seg_maxs,
                                  const vec3_t end_mins, const vec3_t end_maxs,
                                  int empty_budget, int solid_budget)
{
    node = RefineTnodeForBounds(node, seg_mins, seg_maxs);
    if (node < 0)
        return node;

    const double seg_margin = BoxPlaneMargin(seg_mins, seg_maxs);
    int content = 0;
    int eb = empty_budget;
    if (TestBoxAllEmpty_r(node, seg_mins, seg_maxs, seg_margin, content, eb))
        return CONTENTS_EMPTY;

    if (solid_budget > 0)
    {
        const int end_node = RefineTnodeForBounds(node, end_mins, end_maxs);
        bool all_solid = (end_node == CONTENTS_SOLID);
        if (!all_solid && end_node >= 0)
        {
            int sb = solid_budget;
            all_solid = TestBoxAllSolid_r(end_node, end_mins, end_maxs, BoxPlaneMargin(end_mins, end_maxs), sb);
        }
        if (all_solid)
        {
            if (!s_tnodes_have_sky)
                return CONTENTS_SOLID;
            int skyb = empty_budget;
            if (TestBoxNoSky_r(node, seg_mins, seg_maxs, seg_margin, skyb))
                return CONTENTS_SOLID;
        }
    }
    return node;
}

bool            GetSingleLeafPairTnode(int node, single_tnode_t& out)
{
    if (node < 0)
        return false;
    const tnode_t* tn = &tnodes[node];
    if (tn->children[0] >= 0 || tn->children[1] >= 0)
        return false;
    out.type = tn->type;
    out.normal[0] = tn->normal[0];
    out.normal[1] = tn->normal[1];
    out.normal[2] = tn->normal[2];
    out.dist = tn->dist;
    out.c0 = tn->children[0];
    out.c1 = tn->children[1];
    return true;
}

static int      ClassifyUniformSubbox(int node, const vec3_t mins, const vec3_t maxs, int budget)
{
    if (node < 0)
        return node;
    node = RefineTnodeForBounds(node, mins, maxs);
    if (node < 0)
        return node;
    const double margin = BoxPlaneMargin(mins, maxs);
    int content = 0;
    int eb = budget;
    if (TestBoxAllEmpty_r(node, mins, maxs, margin, content, eb) && content < 0)
        return content;
    int sb = budget;
    if (TestBoxAllSolid_r(node, mins, maxs, margin, sb))
        return CONTENTS_SOLID;
    return 0;
}

// Proves whether `node` acts identically to a single leaf-pair plane inside [seg_mins, seg_maxs]
// for rays originating in [spot_min, spot_max]. Handles both thick walls and thin walls
// (where another room sits behind an 8-unit wall: only the thin entry slab on the splitting
// plane needs to be CONTENTS_SOLID because TestLine_r hits it first at `mid`).
bool            TryClassifyAOSingleWall(int node, const vec3_t spot_min, const vec3_t spot_max,
                                        const vec3_t seg_mins, const vec3_t seg_maxs,
                                        single_tnode_t& out, int budget)
{
    if (node < 0)
        return false;
    const tnode_t* tn = &tnodes[node];
    if (tn->children[0] < 0 && tn->children[1] < 0)
    {
        out.type = tn->type;
        out.normal[0] = tn->normal[0];
        out.normal[1] = tn->normal[1];
        out.normal[2] = tn->normal[2];
        out.dist = tn->dist;
        out.c0 = tn->children[0];
        out.c1 = tn->children[1];
        return true;
    }
    if (tn->type >= plane_anyx)
        return false;

    const int axis = tn->type;
    const double m = BoxPlaneMargin(seg_mins, seg_maxs);
    const vec_t fsplit = (vec_t)((double)tn->dist - m);
    const vec_t bsplit = (vec_t)((double)tn->dist + m);

    vec3_t fmins = { seg_mins[0], seg_mins[1], seg_mins[2] };
    if (fsplit > fmins[axis]) fmins[axis] = fsplit;
    vec3_t bmaxs = { seg_maxs[0], seg_maxs[1], seg_maxs[2] };
    if (bsplit < bmaxs[axis]) bmaxs[axis] = bsplit;

    // Case 1: all ray origins strictly on front side of wall plane (front > ON_EPSILON/2).
    if (spot_min[axis] - tn->dist > ON_EPSILON / 2 && fmins[axis] <= seg_maxs[axis])
    {
        const int eff_c0 = ClassifyUniformSubbox(tn->children[0], fmins, seg_maxs, budget);
        if (eff_c0 < 0 && eff_c0 != CONTENTS_SOLID && eff_c0 != CONTENTS_SKY)
        {
            vec3_t smins = { seg_mins[0] - (vec_t)ON_EPSILON, seg_mins[1] - (vec_t)ON_EPSILON, seg_mins[2] - (vec_t)ON_EPSILON };
            vec3_t smaxs = { seg_maxs[0] + (vec_t)ON_EPSILON, seg_maxs[1] + (vec_t)ON_EPSILON, seg_maxs[2] + (vec_t)ON_EPSILON };
            smins[axis] = fsplit;
            smaxs[axis] = bsplit;
            int c1_ref = tn->children[1];
            if (c1_ref >= 0)
                c1_ref = RefineTnodeForBounds(c1_ref, smins, smaxs);
            bool slab_solid = (c1_ref == CONTENTS_SOLID);
            if (!slab_solid && c1_ref >= 0)
            {
                int sb = budget;
                slab_solid = TestBoxAllSolid_r(c1_ref, smins, smaxs, BoxPlaneMargin(smins, smaxs), sb);
            }
            if (slab_solid)
            {
                out.type = tn->type;
                out.normal[0] = tn->normal[0];
                out.normal[1] = tn->normal[1];
                out.normal[2] = tn->normal[2];
                out.dist = tn->dist;
                out.c0 = eff_c0;
                out.c1 = CONTENTS_SOLID;
                return true;
            }
        }
        return false;
    }

    // Case 2: all ray origins strictly on back side of wall plane (front < -ON_EPSILON/2).
    if (spot_max[axis] - tn->dist < -ON_EPSILON / 2 && seg_mins[axis] <= bmaxs[axis])
    {
        const int eff_c1 = ClassifyUniformSubbox(tn->children[1], seg_mins, bmaxs, budget);
        if (eff_c1 < 0 && eff_c1 != CONTENTS_SOLID && eff_c1 != CONTENTS_SKY)
        {
            vec3_t smins = { seg_mins[0] - (vec_t)ON_EPSILON, seg_mins[1] - (vec_t)ON_EPSILON, seg_mins[2] - (vec_t)ON_EPSILON };
            vec3_t smaxs = { seg_maxs[0] + (vec_t)ON_EPSILON, seg_maxs[1] + (vec_t)ON_EPSILON, seg_maxs[2] + (vec_t)ON_EPSILON };
            smins[axis] = fsplit;
            smaxs[axis] = bsplit;
            int c0_ref = tn->children[0];
            if (c0_ref >= 0)
                c0_ref = RefineTnodeForBounds(c0_ref, smins, smaxs);
            bool slab_solid = (c0_ref == CONTENTS_SOLID);
            if (!slab_solid && c0_ref >= 0)
            {
                int sb = budget;
                slab_solid = TestBoxAllSolid_r(c0_ref, smins, smaxs, BoxPlaneMargin(smins, smaxs), sb);
            }
            if (slab_solid)
            {
                out.type = tn->type;
                out.normal[0] = tn->normal[0];
                out.normal[1] = tn->normal[1];
                out.normal[2] = tn->normal[2];
                out.dist = tn->dist;
                out.c0 = CONTENTS_SOLID;
                out.c1 = eff_c1;
                return true;
            }
        }
        return false;
    }

    return false;
}

bool            TestLineSolidFromNode(int start_node, const vec3_t start, const vec3_t stop)
{
    PROF_CALL(PROF_TESTLINE);
    if (start_node < 0)
        return start_node == CONTENTS_SOLID;
    // Ultra-fast single-leaf-pair shortcut: common when an AO cone straddles a single wall plane.
    const tnode_t* tn0 = &tnodes[start_node];
    if (tn0->children[0] < 0 && tn0->children[1] < 0)
    {
        float front, back;
        if (tn0->type < plane_anyx)
        {
            const int axis = tn0->type;
            front = start[axis] - tn0->dist;
            back = stop[axis] - tn0->dist;
        }
        else
        {
            front = (start[0] * tn0->normal[0] + start[1] * tn0->normal[1] + start[2] * tn0->normal[2]) - tn0->dist;
            back = (stop[0] * tn0->normal[0] + stop[1] * tn0->normal[1] + stop[2] * tn0->normal[2]) - tn0->dist;
        }
        if (front > ON_EPSILON / 2 && back > ON_EPSILON / 2)
            return tn0->children[0] == CONTENTS_SOLID;
        if (front < -ON_EPSILON / 2 && back < -ON_EPSILON / 2)
            return tn0->children[1] == CONTENTS_SOLID;
        if (fabs(front) <= ON_EPSILON && fabs(back) <= ON_EPSILON)
        {
            const int c0 = tn0->children[0], c1 = tn0->children[1];
            if (c0 == CONTENTS_SOLID || c1 == CONTENTS_SOLID)
                return true;
            if (c0 == CONTENTS_SKY || c1 == CONTENTS_SKY)
                return false;
            return c0 != c1;
        }
        const int side = (front - back) < 0;
        const int c_near = tn0->children[side];
        const int c_far = tn0->children[!side];
        if (c_near == CONTENTS_SOLID)
            return true;
        if (c_near == CONTENTS_SKY)
            return false;
        if (c_far == CONTENTS_SOLID)
            return true;
        if (c_far == CONTENTS_SKY)
            return false;
        return c_far != c_near;
    }
    int linecontent = 0;
    return TestLine_r(start_node, start, stop, linecontent, NULL) == CONTENTS_SOLID;
}

int             TestLineFromNode(int start_node, const vec3_t start, const vec3_t stop
						 , vec_t *skyhit
						 )
{
    PROF_CALL(PROF_TESTLINE);
	int linecontent = 0;
    return TestLine_r(start_node, start, stop
		, linecontent
		, skyhit
		);
}

// Four PCF rays often share almost the entire BSP walk. Keep their individual
// endpoints and the scalar midpoint operation order. At a divergent or
// coplanar node trace just that subtree normally, then resume the packet.
// A sky packet uses parallel rays and records each lane's first sky hit.
// A solid far child alone cannot reject it, since the near half may hit sky.
#if defined(__SSE2__) || defined(_M_X64)
template<bool common_start, bool sky>
static int TracePacketSIMD(int start_node, const vec_t* const taps[4], const vec3_t target)
{
    struct Points { __m128 p[3]; };
    struct Frame { Points start, end; int node; };
    Frame stack[24];
    int depth = 0, node = start_node;
    Points start, end;
    for (int k = 0; k < 3; ++k)
    {
        const __m128 varying = _mm_setr_ps(taps[0][k], taps[1][k], taps[2][k], taps[3][k]);
        const __m128 fixed = _mm_set1_ps(target[k]);
        start.p[k] = common_start ? fixed : varying;
        end.p[k] = sky ? _mm_add_ps(varying, fixed) : common_start ? varying : fixed;
    }
    const __m128 eps = _mm_set1_ps((float)ON_EPSILON);
    const __m128 half = _mm_set1_ps((float)(ON_EPSILON / 2));
    const __m128 neg_half = _mm_set1_ps((float)(-ON_EPSILON / 2));
    const __m128 sign = _mm_set1_ps(-0.0f);
    int visible = 15, hits = 0, medium = 0, lane_medium[4] = {};
    auto enter_medium = [&](int leaf)
    {
        if (medium)
            return medium == leaf;
        for (int k = 0; k < 4; ++k)
            if (lane_medium[k] && lane_medium[k] != leaf) visible &= ~(1 << k);
        medium = leaf;
        return visible != 0;
    };
    for (;;)
    {
        if (node < 0)
        {
            if (sky && node == CONTENTS_SKY)
                return hits | visible;
            if (node == CONTENTS_SOLID || node == CONTENTS_SKY || !enter_medium(node))
                return hits;
        }
        else
        {
            const tnode_t &tn = tnodes[node];
            auto project = [&](const Points &v)
            {
                const __m128 d = tn.type < plane_anyx ? v.p[tn.type] :
                    _mm_add_ps(_mm_add_ps(_mm_mul_ps(v.p[0], _mm_set1_ps(tn.normal[0])),
                                          _mm_mul_ps(v.p[1], _mm_set1_ps(tn.normal[1]))),
                               _mm_mul_ps(v.p[2], _mm_set1_ps(tn.normal[2])));
                return _mm_sub_ps(d, _mm_set1_ps(tn.dist));
            };
            const __m128 a = project(start), b = project(end);
            const int front = _mm_movemask_ps(_mm_cmpgt_ps(_mm_min_ps(a, b), half));
            if (front == 15) { node = tn.children[0]; continue; }
            const int back = _mm_movemask_ps(_mm_cmplt_ps(_mm_max_ps(a, b), neg_half));
            if (back == 15) { node = tn.children[1]; continue; }
            const __m128 delta = _mm_sub_ps(a, b);
            const int sides = _mm_movemask_ps(_mm_cmplt_ps(delta, _mm_setzero_ps()));
            if (!(front | back) && (sides == 0 || sides == 15) && depth < 24 &&
                !_mm_movemask_ps(_mm_cmple_ps(_mm_max_ps(_mm_andnot_ps(sign, a), _mm_andnot_ps(sign, b)), eps)))
            {
                const int side = sides != 0;
                const int near_child = tn.children[side], far_child = tn.children[!side];
                if (sky && near_child == CONTENTS_SKY)
                    return hits | visible;
                if (near_child == CONTENTS_SOLID || near_child == CONTENTS_SKY ||
                    (!sky && (far_child == CONTENTS_SOLID || far_child == CONTENTS_SKY)))
                    return hits;
                if (near_child < 0)
                {
                    if (!enter_medium(near_child))
                        return hits;
                    if (far_child < 0)
                    {
                        node = far_child;
                        continue;
                    }
                }
                const __m128 frac = _mm_max_ps(_mm_setzero_ps(),
                    _mm_min_ps(_mm_set1_ps(1.0f), _mm_div_ps(a, delta)));
                Points mid;
                for (int k = 0; k < 3; ++k)
                    mid.p[k] = _mm_add_ps(start.p[k], _mm_mul_ps(_mm_sub_ps(end.p[k], start.p[k]), frac));
                if (near_child < 0)
                {
                    start = mid;
                    node = far_child;
                    continue;
                }
                // A far leaf containing the already established medium
                // cannot change a surviving ray's visibility.
                if (far_child >= 0 || far_child != medium)
                    stack[depth++] = {mid, end, far_child};
                node = near_child;
                end = mid;
                continue;
            }
            // Some rays stay on one side while the rest cross the split.
            // Trace the detached pieces alone and keep the shared subtree
            // in a packet. Visibility requires a single medium and no sky
            // or solid leaf, so only a shadow query may swap segment order.
            if (!sky && ((front != 0) != (back != 0)))
            {
                const int side = back != 0;
                const int split = 15 ^ (front | back);
                const int other = tn.children[!side];
                const int starts_back = sides & split;
                const int coplanar = _mm_movemask_ps(_mm_cmple_ps(
                    _mm_max_ps(_mm_andnot_ps(sign, a), _mm_andnot_ps(sign, b)), eps));
                if ((starts_back == 0 || starts_back == split) && !(coplanar & split))
                {
                    const bool change_end = ((starts_back != 0) == bool(side));
                    const __m128 keep = side ? _mm_cmplt_ps(_mm_max_ps(a, b), neg_half)
                                             : _mm_cmpgt_ps(_mm_min_ps(a, b), half);
                    const __m128 denom = _mm_or_ps(_mm_and_ps(keep, _mm_set1_ps(1.0f)), _mm_andnot_ps(keep, delta));
                    const __m128 frac = _mm_max_ps(_mm_setzero_ps(), _mm_min_ps(_mm_set1_ps(1.0f), _mm_div_ps(a, denom)));
                    alignas(16) float piece[3][4], cut[3][4];
                    for (int k = 0; k < 3; ++k)
                    {
                        const __m128 mid = _mm_add_ps(start.p[k], _mm_mul_ps(_mm_sub_ps(end.p[k], start.p[k]), frac));
                        __m128 &orig = change_end ? end.p[k] : start.p[k];
                        if (other >= 0)
                        {
                            _mm_store_ps(piece[k], orig);
                            _mm_store_ps(cut[k], mid);
                        }
                        orig = _mm_or_ps(_mm_and_ps(keep, orig), _mm_andnot_ps(keep, mid));
                    }
                    if (other == CONTENTS_SKY || other == CONTENTS_SOLID)
                        visible &= ~split;
                    else
                    {
                        for (int k = 0; k < 4; ++k)
                        {
                            if (!(visible & split & (1 << k))) continue;
                            if (medium) lane_medium[k] = medium;
                            if (other < 0)
                            {
                                if (lane_medium[k] && lane_medium[k] != other) visible &= ~(1 << k);
                                lane_medium[k] = other;
                                continue;
                            }
                            vec3_t p = {piece[0][k], piece[1][k], piece[2][k]};
                            vec3_t q = {cut[0][k], cut[1][k], cut[2][k]};
                            if (TestLine_r<true>(other, change_end ? q : p, change_end ? p : q, lane_medium[k], NULL) != CONTENTS_EMPTY)
                                visible &= ~(1 << k);
                        }
                    }
                    if (!visible) return 0;
                    node = tn.children[side];
                    continue;
                }
            }
            alignas(16) float s[3][4], e[3][4];
            for (int k = 0; k < 3; ++k)
            {
                _mm_store_ps(s[k], start.p[k]);
                _mm_store_ps(e[k], end.p[k]);
            }
            for (int k = 0; k < 4; ++k)
            {
                if (!(visible & (1 << k))) continue;
                vec3_t p = {s[0][k], s[1][k], s[2][k]}, q = {e[0][k], e[1][k], e[2][k]};
                if (medium) lane_medium[k] = medium;
                const int result = TestLine_r<!sky>(node, p, q, lane_medium[k], NULL);
                if (sky && result == CONTENTS_SKY)
                    hits |= 1 << k;
                if (result != CONTENTS_EMPTY)
                    visible &= ~(1 << k);
            }
        }
        if (!visible || !depth)
            return sky ? hits : visible;
        const Frame &f = stack[--depth];
        node = f.node;
        start = f.start;
        end = f.end;
    }
}
#endif

template<bool common_start, bool sky>
static int TracePacketScalar(int start_node, const vec_t* const taps[4], const vec3_t target)
{
    int mask = 0;
    for (int k = 0; k < 4; ++k)
    {
        vec3_t end;
        if (sky)
            VectorAdd(taps[k], target, end);
        if (TestLineFromNode(start_node, common_start ? target : taps[k],
                             sky ? end : common_start ? taps[k] : target) == (sky ? CONTENTS_SKY : CONTENTS_EMPTY))
            mask |= 1 << k;
    }
    return mask;
}

template<bool common_start, bool sky = false>
static int VisiblePacket(int start_node, const vec_t* const taps[4], const vec3_t target)
{
#if defined(__SSE2__) || defined(_M_X64)
    const int mask = TracePacketSIMD<common_start, sky>(start_node, taps, target);
    if (s_verify_packets && mask != TracePacketScalar<common_start, sky>(start_node, taps, target))
        Error("Visibility packet mismatch at BSP node %d (patch %d, sky %d)", start_node, int(common_start), int(sky));
    return mask;
#else
    return TracePacketScalar<common_start, sky>(start_node, taps, target);
#endif
}

int VisiblePCFTaps4(int start_node, const vec_t* const taps[4], const vec3_t target)
{
    const int v = VisiblePacket<false>(start_node, taps, target);
    return (v & 1) + ((v >> 1) & 1) + ((v >> 2) & 1) + (v >> 3);
}

int SkyPCFTaps4(const vec_t* const taps[4], const vec3_t offset)
{
    const int v = VisiblePacket<false, true>(0, taps, offset);
    return (v & 1) + ((v >> 1) & 1) + ((v >> 2) & 1) + (v >> 3);
}

int VisiblePatchLights4(const vec3_t pos, const vec3_t targets[4])
{
    const vec_t* const rays[4] = { targets[0], targets[1], targets[2], targets[3] };
    return VisiblePacket<true>(0, rays, pos);
}

// =====================================================================================
//  TestBeamClear
//      Whether TestLine returns CONTENTS_EMPTY for every segment from a point
//      of one convex set to a point of another, without tracing any of them.
//      Each set is given by points whose hull it is: a box's corners, or a
//      single point.
//
//      The segments are a + t (b - a), t from 0 to 1. TestLine_r splits a
//      segment at each plane it crosses and walks each piece down its own side;
//      the walk here does the same for the whole bundle, carrying the range of t
//      the bundle can still be in. At a plane the distance of a + t (b - a) is
//      (1 - t) d(a) + t d(b), so over the bundle it lies between
//      (1 - t) min d(a) + t min d(b) and the same with the maxima: two lines,
//      and the range a child needs is where the right one is on its side by
//      more than the margin.
//
//      The margin is ON_EPSILON plus a little per unit of coordinate size.
//      TestLine_r sends a piece to one side only when it clears ON_EPSILON/2,
//      and its midpoints drift off the segment by float rounding; the rest of
//      the margin covers that drift.
//
//      TestLine returns CONTENTS_EMPTY exactly when the leaves along the segment
//      are neither solid nor sky and all of one contents. If every leaf the walk
//      reaches is like that, each segment's leaves - a subset - are too. The
//      test is symmetric, so which end a caller traces from does not matter.
//
//      false only means "not proven", and the caller traces as before. A walk
//      that passes budget nodes gives up.
// =====================================================================================
struct beamset_t
{
    const double (*a)[3];
    int na;
    const double (*b)[3];
    int nb;
    double margin;
    double amin[3], amax[3], bmin[3], bmax[3];
};

// Extrema along each Cartesian axis are independent of the BSP plane.
// Non-axial planes still use the actual hull, not an enclosing box.
static void BeamAxialBounds(const double (*p)[3], int n, double lo[3], double hi[3])
{
    for (int k = 0; k < 3; ++k)
        lo[k] = hi[k] = p[0][k];
    for (int i = 1; i < n; ++i)
        for (int k = 0; k < 3; ++k)
        {
            lo[k] = qmin(lo[k], p[i][k]);
            hi[k] = qmax(hi[k], p[i][k]);
        }
}

static bool     TestBeamClear_r(int node, const beamset_t& s, double t0, double t1, int& content, int& budget)
{
    while (1)
    {
        if (node < 0)
        {
            if (node == CONTENTS_SOLID || node == CONTENTS_SKY)
            {
                return false;
            }
            if (!content)
            {
                content = node;
            }
            return node == content;
        }
        if (--budget < 0)
        {
            return false;
        }
        const tnode_t* tnode = &tnodes[node];
        double mina = 1e30, maxa = -1e30, minb = 1e30, maxb = -1e30;
        if (tnode->type < plane_anyx)
        {
            const int axis = tnode->type;
            mina = s.amin[axis] - tnode->dist;
            maxa = s.amax[axis] - tnode->dist;
            minb = s.bmin[axis] - tnode->dist;
            maxb = s.bmax[axis] - tnode->dist;
        }
        else
        {
            const double n[3] = {tnode->normal[0], tnode->normal[1], tnode->normal[2]};
            for (int k = 0; k < s.na; k++)
            {
                const double d = s.a[k][0] * n[0] + s.a[k][1] * n[1] + s.a[k][2] * n[2] - tnode->dist;
                mina = d < mina? d: mina;
                maxa = d > maxa? d: maxa;
            }
            for (int k = 0; k < s.nb; k++)
            {
                const double d = s.b[k][0] * n[0] + s.b[k][1] * n[1] + s.b[k][2] * n[2] - tnode->dist;
                minb = d < minb? d: minb;
                maxb = d > maxb? d: maxb;
            }
        }
        if (mina > s.margin && minb > s.margin)
        {
            node = tnode->children[0];
            continue;
        }
        if (maxa < -s.margin && maxb < -s.margin)
        {
            node = tnode->children[1];
            continue;
        }
        // front: where (1 - t) maxa + t maxb >= -margin
        double flo = t0, fhi = t1;
        {
            const double g0 = maxa + s.margin, g1 = maxb + s.margin;            // wanted >= 0
            const double ga = g0 + (g1 - g0) * t0, gb = g0 + (g1 - g0) * t1;
            if (ga < 0 && gb < 0)
            {
                flo = 2;
                fhi = -1;
            }
            else if (ga < 0)
            {
                flo = -g0 / (g1 - g0);                                     // rises through 0
            }
            else if (gb < 0)
            {
                fhi = -g0 / (g1 - g0);                                     // falls through 0
            }
        }
        // back: where (1 - t) mina + t minb <= margin
        double blo = t0, bhi = t1;
        {
            const double g0 = s.margin - mina, g1 = s.margin - minb;            // wanted >= 0
            const double ga = g0 + (g1 - g0) * t0, gb = g0 + (g1 - g0) * t1;
            if (ga < 0 && gb < 0)
            {
                blo = 2;
                bhi = -1;
            }
            else if (ga < 0)
            {
                blo = -g0 / (g1 - g0);
            }
            else if (gb < 0)
            {
                bhi = -g0 / (g1 - g0);
            }
        }
        const bool front = flo <= fhi;
        const bool back = blo <= bhi;
        if (front && back)
        {
            if (!TestBeamClear_r (tnode->children[0], s, flo, fhi, content, budget))
            {
                return false;
            }
            node = tnode->children[1];
            t0 = blo;
            t1 = bhi;
        }
        else if (front)
        {
            node = tnode->children[0];
            t0 = flo;
            t1 = fhi;
        }
        else if (back)
        {
            node = tnode->children[1];
            t0 = blo;
            t1 = bhi;
        }
        else
        {
            return true;                                                // cannot happen: every t is on some side
        }
    }
}

static double   BeamSize(const double (*p)[3], int n, double size)
{
    for (int k = 0; k < n; k++)
    {
        size = qmax (size, fabs (p[k][0]) + fabs (p[k][1]) + fabs (p[k][2]));
    }
    return size;
}

bool            TestBeamClear(const double (*a)[3], int na, const double (*b)[3], int nb, int budget)
{
    if (na <= 0 || nb <= 0)
        return false;
    beamset_t s;
    s.a = a;
    s.na = na;
    s.b = b;
    s.nb = nb;
    s.margin = ON_EPSILON + 4e-6 * BeamSize (b, nb, BeamSize (a, na, 0));
    BeamAxialBounds(a, na, s.amin, s.amax);
    BeamAxialBounds(b, nb, s.bmin, s.bmax);
    int content = 0;
    return TestBeamClear_r (0, s, 0.0, 1.0, content, budget);
}

#define MAX_PROBE_DEPTH 256
// =====================================================================================
//  TestBeamBlocked
//      The other half of the bundle test: whether TestLine returns something
//      other than CONTENTS_EMPTY for every segment from a point of one set to a
//      point of the other (each the hull of up to 8 points).
//
//      A segment that crosses the inside of a solid or sky leaf, by more than
//      the margin from each of the leaf's planes, reaches that leaf in
//      TestLine_r (each plane sends the piece of the segment beyond it to the
//      leaf's side), and TestLine cannot return CONTENTS_EMPTY after a solid or
//      sky leaf - nor before one, since anything it returns early is not
//      CONTENTS_EMPTY either.
//
//      The leaf to try is the one that stopped a segment already known to be
//      blocked: the probe already recorded its path. If the
//      segments between every corner of one set and every corner of the other
//      cross that leaf's inside, every segment between the sets does. For a
//      fixed end, the other ends whose segment crosses a convex cell form a
//      convex set; so a corner of b reaches the cell from all of a, and then
//      any point of a reaches it from all of b.
// =====================================================================================
static int TestLineProbe_r(int node, const vec3_t origin, const vec3_t stop, int &linecontent,
                           int *stack, int depth, int *out, int &outdepth)
{
    // Recurse only when a split needs both sides. The common path follows
    // a run of one-sided planes before entering an empty near leaf.
    vec3_t start;
    VectorCopy(origin, start);
    while (node >= 0)
    {
        if (depth >= MAX_PROBE_DEPTH)
        {
            outdepth = 0;
            return TestLine_r(node, start, stop, linecontent, NULL);
        }
        const tnode_t &tn = tnodes[node];
        const float front = (tn.type < plane_anyx ? start[tn.type] : DotProduct(start, tn.normal)) - tn.dist;
        const float back = (tn.type < plane_anyx ? stop[tn.type] : DotProduct(stop, tn.normal)) - tn.dist;
        if (front > ON_EPSILON / 2 && back > ON_EPSILON / 2)
        {
            stack[depth++] = node * 2;
            node = tn.children[0];
            continue;
        }
        if (front < -ON_EPSILON / 2 && back < -ON_EPSILON / 2)
        {
            stack[depth++] = node * 2 + 1;
            node = tn.children[1];
            continue;
        }
        if (fabs(front) <= ON_EPSILON && fabs(back) <= ON_EPSILON)
        {
            stack[depth] = node * 2;
            const int first = TestLineProbe_r(tn.children[0], start, stop, linecontent, stack, depth + 1, out, outdepth);
            if (first == CONTENTS_SOLID)
                return CONTENTS_SOLID;
            stack[depth] = node * 2 + 1;
            const int second = TestLineProbe_r(tn.children[1], start, stop, linecontent, stack, depth + 1, out, outdepth);
            return second == CONTENTS_SOLID ? CONTENTS_SOLID :
                (first == CONTENTS_SKY || second == CONTENTS_SKY ? CONTENTS_SKY : CONTENTS_EMPTY);
        }
        const int side = (front - back) < 0;
        const int near_child = tn.children[side], far_child = tn.children[!side];
        stack[depth] = node * 2 + side;
        if (near_child < 0)
        {
            if (near_child == CONTENTS_SOLID || near_child == CONTENTS_SKY)
            {
                ++depth;
                node = near_child;
                break;
            }
            if (linecontent && linecontent != near_child)
            {
                outdepth = 0;
                return CONTENTS_SOLID;
            }
            linecontent = near_child;
        }
        if (near_child >= 0 || far_child >= 0)
        {
            float frac = front / (front - back);
            if (frac < 0) frac = 0;
            if (frac > 1) frac = 1;
            vec3_t mid;
            for (int k = 0; k < 3; ++k)
                mid[k] = start[k] + (stop[k] - start[k]) * frac;
            if (near_child >= 0)
            {
                const int result = TestLineProbe_r(near_child, start, mid, linecontent, stack, depth + 1, out, outdepth);
                if (result != CONTENTS_EMPTY)
                    return result;
            }
            VectorCopy(mid, start);
        }
        stack[depth++] = node * 2 + !side;
        node = far_child;
    }
    if (node == linecontent)
        return CONTENTS_EMPTY;
    if (node == CONTENTS_SOLID || node == CONTENTS_SKY)
    {
        memcpy(out, stack, depth * sizeof(int));
        outdepth = depth;
        return node;
    }
    if (linecontent)
    {
        outdepth = 0;
        return CONTENTS_SOLID;
    }
    linecontent = node;
    return CONTENTS_EMPTY;
}

// For the common fan of eight rays ending at one light, clip each ray's
// interval as we visit a plane. No MAX_PROBE_DEPTH x 8 scratch tables, and
// the first empty interval stops the proof.
static bool BeamBlockedAtLight(const double (*a)[3], int na, const double b[3], const int *path, int pathlen, double margin)
{
    double t0[8] = {}, t1[8] = {1,1,1,1,1,1,1,1};
    for (int i = 0; i < pathlen; ++i)
    {
        const tnode_t* tn = &tnodes[path[i] >> 1];
        const double side = (path[i] & 1) ? -1.0 : 1.0;
        auto distance = [&](const double p[3])
        {
            const double d = tn->type < plane_anyx ? p[tn->type] : DotProduct(p, tn->normal);
            return side * (d - tn->dist) - margin;
        };
        const double gb = distance(b);
        for (int k = 0; k < na; ++k)
        {
            const double ga = distance(a[k]);
            if (ga <= 0)
            {
                if (gb <= 0) return false;
                t0[k] = qmax(t0[k], ga / (ga - gb));
            }
            else if (gb <= 0)
                t1[k] = qmin(t1[k], ga / (ga - gb));
            if (!(t0[k] < t1[k])) return false;
        }
    }
    return true;
}

// The transfer-matrix proof needs both sets of corners. Keep its large
// scratch arrays out of the per-light stack frame.
static bool BeamBlockedBetweenHulls(const double (*a)[3], int na, const double (*b)[3], int nb,
                                    const int *path, int pathlen, double margin)
{
    // each corner's distance to each plane of the path, signed so that the
    // leaf's side is positive and shrunk by the margin
    double da[MAX_PROBE_DEPTH][8], db[MAX_PROBE_DEPTH][8];
    for (int i = 0; i < pathlen; i++)
    {
        const tnode_t* tnode = &tnodes[path[i] >> 1];
        const double s = (path[i] & 1)? -1.0: 1.0;
        for (int k = 0; k < na; k++)
        {
            da[i][k] = s * (a[k][0] * tnode->normal[0] + a[k][1] * tnode->normal[1] + a[k][2] * tnode->normal[2] - tnode->dist) - margin;
        }
        for (int k = 0; k < nb; k++)
        {
            db[i][k] = s * (b[k][0] * tnode->normal[0] + b[k][1] * tnode->normal[1] + b[k][2] * tnode->normal[2] - tnode->dist) - margin;
        }
    }
    for (int ka = 0; ka < na; ka++)
    {
        for (int kb = 0; kb < nb; kb++)
        {
            // the part of this corner pair's segment inside the leaf, shrunk
            // by the margin: where every g(t) = (1 - t) ga + t gb is positive
            double t0 = 0, t1 = 1;
            for (int i = 0; i < pathlen; i++)
            {
                const double ga = da[i][ka], gb = db[i][kb];
                if (ga <= 0 && gb <= 0)
                {
                    return false;
                }
                if (ga <= 0)
                {
                    t0 = qmax (t0, ga / (ga - gb));                 // rises through 0
                }
                else if (gb <= 0)
                {
                    t1 = qmin (t1, ga / (ga - gb));                 // falls through 0
                }
                if (!(t0 < t1))
                {
                    return false;                                   // a strict inside, or nothing
                }
            }
        }
    }
    return true;
}

static bool BeamBlockedOnPath(const double (*a)[3], int na, const double (*b)[3], int nb, const int *path, int pathlen)
{
    if (!pathlen || na <= 0 || nb <= 0 || na > 8 || nb > 8)
        return false;
    double size = 0;
    for (int k = 0; k < na; k++)
    {
        size = qmax (size, fabs (a[k][0]) + fabs (a[k][1]) + fabs (a[k][2]));
    }
    for (int k = 0; k < nb; k++)
    {
        size = qmax (size, fabs (b[k][0]) + fabs (b[k][1]) + fabs (b[k][2]));
    }
    const double margin = ON_EPSILON + 4e-6 * size;
    if (nb == 1)
        return BeamBlockedAtLight(a, na, b[0], path, pathlen, margin);
    return BeamBlockedBetweenHulls(a, na, b, nb, path, pathlen, margin);
}

// =====================================================================================
//  BeamRayBlocked
//      TestLine (start, stop) != CONTENTS_EMPTY for one ray of a set whose rays
//      all run between the hulls a and b, using and updating what is known of
//      the set (state, BEAM_*). The answer is the ray's own either way.
// =====================================================================================
#define BEAM_BUDGET 1024
bool            BeamRayBlocked(const vec3_t start, const vec3_t stop, signed char* state,
                               const double (*a)[3], int na, const double (*b)[3], int nb)
{
    if (*state == BEAM_CLEAR)
    {
        return false;
    }
    if (*state == BEAM_BLOCKED)
    {
        return true;
    }
    if (*state != BEAM_UNTRIED)
        return TestLine (start, stop) != CONTENTS_EMPTY;
    // The first ray is already a counterexample to the opposite proof.
    // Keep its blocking path rather than clipping the segment a second time.
    int stack[MAX_PROBE_DEPTH], path[MAX_PROBE_DEPTH];
    int pathlen = 0, linecontent = 0;
    const bool blocked = TestLineProbe_r (0, start, stop, linecontent, stack, 0, path, pathlen) != CONTENTS_EMPTY;
    if (blocked)
        *state = BeamBlockedOnPath(a, na, b, nb, path, pathlen) ? BEAM_BLOCKED : BEAM_MIXED;
    else
        *state = TestBeamClear (a, na, b, nb, BEAM_BUDGET) ? BEAM_CLEAR : BEAM_MIXED;
    return blocked;
}

// =====================================================================================
//  TestBeamSkyProof
//      Exact parallel-ray beam classification for sky rays (a[k] -> a[k] + ray_vec).
//      Proves either:
//        BEAM_CLEAR   : every ray in the convex hull of a[0..na-1] returns CONTENTS_SKY
//        BEAM_BLOCKED : no ray in the convex hull of a[0..na-1] returns CONTENTS_SKY
//        BEAM_MIXED   : not proven; caller traces normally
//      Uses the probe ray's terminal leaf L (CONTENTS_SKY or CONTENTS_SOLID):
//      first verifies every corner ray enters L strictly inside its planes and finds
//      the latest entry parameter t_max_enter, then walks the parallel beam over
//      [0, t_max_enter] to confirm no contradicting leaf exists before L.
// =====================================================================================
struct skybeam_t
{
    const double (*a)[3];
    int na;
    double dir[3];
    double margin;
    bool forbid_solid; // true when proving BEAM_CLEAR (all hit SKY); false when proving BEAM_BLOCKED (none hit SKY)
};

static bool     TestBeamSkyPrefix_r(int node, const skybeam_t& s, double t0, double t1, int& content, int& budget)
{
    while (1)
    {
        if (node < 0)
        {
            if (s.forbid_solid)
            {
                if (node == CONTENTS_SOLID)
                    return false;
                if (node == CONTENTS_SKY)
                    return true;
                if (!content)
                    content = node;
                return node == content;
            }
            else
            {
                if (node == CONTENTS_SKY)
                    return false;
                return true;
            }
        }
        if (--budget < 0)
            return false;
        const tnode_t* tnode = &tnodes[node];
        double mina = 1e30, maxa = -1e30, dv;
        if (tnode->type < plane_anyx)
        {
            const int axis = tnode->type;
            for (int k = 0; k < s.na; k++)
            {
                const double d = s.a[k][axis] - tnode->dist;
                if (d < mina) mina = d;
                if (d > maxa) maxa = d;
            }
            dv = s.dir[axis];
        }
        else
        {
            const double n0 = tnode->normal[0], n1 = tnode->normal[1], n2 = tnode->normal[2];
            for (int k = 0; k < s.na; k++)
            {
                const double d = s.a[k][0] * n0 + s.a[k][1] * n1 + s.a[k][2] * n2 - tnode->dist;
                if (d < mina) mina = d;
                if (d > maxa) maxa = d;
            }
            dv = s.dir[0] * n0 + s.dir[1] * n1 + s.dir[2] * n2;
        }
        // front: (maxa + margin) + t * dv >= 0
        double flo = t0, fhi = t1;
        {
            const double g0 = maxa + s.margin;
            const double ga = g0 + dv * t0;
            const double gb = g0 + dv * t1;
            if (ga < 0.0 && gb < 0.0)
            {
                flo = 2.0; fhi = -1.0;
            }
            else if (ga < 0.0)
            {
                flo = -g0 / dv;
            }
            else if (gb < 0.0)
            {
                fhi = -g0 / dv;
            }
        }
        // back: (margin - mina) - t * dv >= 0
        double blo = t0, bhi = t1;
        {
            const double g0 = s.margin - mina;
            const double ga = g0 - dv * t0;
            const double gb = g0 - dv * t1;
            if (ga < 0.0 && gb < 0.0)
            {
                blo = 2.0; bhi = -1.0;
            }
            else if (ga < 0.0)
            {
                blo = g0 / dv;
            }
            else if (gb < 0.0)
            {
                bhi = g0 / dv;
            }
        }
        const bool front = flo <= fhi;
        const bool back = blo <= bhi;
        if (front && back)
        {
            if (!TestBeamSkyPrefix_r(tnode->children[0], s, flo, fhi, content, budget))
                return false;
            node = tnode->children[1];
            t0 = blo;
            t1 = bhi;
        }
        else if (front)
        {
            node = tnode->children[0];
            t0 = flo;
            t1 = fhi;
        }
        else if (back)
        {
            node = tnode->children[1];
            t0 = blo;
            t1 = bhi;
        }
        else
        {
            return true;
        }
    }
}

signed char     TestBeamSkyProof(const double (*a)[3], int na, const vec3_t ray_vec,
                                 const vec3_t probestart, const vec3_t probestop,
                                 bool probe_hit_sky, int budget, double* out_t_max)
{
    if (na <= 0 || na > 8)
        return BEAM_MIXED;
    int stack[MAX_PROBE_DEPTH];
    int path[MAX_PROBE_DEPTH];
    int pathlen = 0;
    int linecontent = 0;
    const int r = TestLineProbe_r(0, probestart, probestop, linecontent, stack, 0, path, pathlen);
    const int wanted = probe_hit_sky ? CONTENTS_SKY : CONTENTS_SOLID;
    if (r != wanted || pathlen == 0)
        return BEAM_MIXED;

    // Precompute exact plane distances for each corner and path plane (without margin)
    // so we can bound the beam's true world extent along [0, t_enter] instead of BOGUS_RANGE.
    double raw_a[MAX_PROBE_DEPTH][8], raw_dv[MAX_PROBE_DEPTH];
    for (int i = 0; i < pathlen; i++)
    {
        const tnode_t* tnode = &tnodes[path[i] >> 1];
        const double sign = (path[i] & 1) ? -1.0 : 1.0;
        if (tnode->type < plane_anyx)
        {
            const int axis = tnode->type;
            raw_dv[i] = sign * (double)ray_vec[axis];
            for (int k = 0; k < na; k++)
                raw_a[i][k] = sign * (a[k][axis] - (double)tnode->dist);
        }
        else
        {
            const double n0 = tnode->normal[0], n1 = tnode->normal[1], n2 = tnode->normal[2];
            raw_dv[i] = sign * ((double)ray_vec[0] * n0 + (double)ray_vec[1] * n1 + (double)ray_vec[2] * n2);
            for (int k = 0; k < na; k++)
                raw_a[i][k] = sign * (a[k][0] * n0 + a[k][1] * n1 + a[k][2] * n2 - (double)tnode->dist);
        }
    }

    // Stage 1: find nominal entry parameter t_raw_enter using ON_EPSILON.
    double t_raw_enter = 0.0;
    for (int k = 0; k < na; k++)
    {
        double t0 = 0.0, t1 = 1.0;
        for (int i = 0; i < pathlen; i++)
        {
            const double ga = raw_a[i][k] - ON_EPSILON;
            const double gb = ga + raw_dv[i];
            if (ga <= 0.0 && gb <= 0.0)
                return BEAM_MIXED;
            if (ga <= 0.0)
                t0 = qmax(t0, ga / (ga - gb));
            else if (gb <= 0.0)
                t1 = qmin(t1, ga / (ga - gb));
            if (!(t0 < t1))
                return BEAM_MIXED;
        }
        if (t0 > t_raw_enter)
            t_raw_enter = t0;
    }

    // Compute conservative float drift margin over the actual prefix [0, t_est]
    // (NOT scaled by BOGUS_RANGE = 131072, which would exceed DEFAULT_HUNT_OFFSET = 0.5).
    const double t_est = qmin(1.0, t_raw_enter + 0.01);
    const double ray_l1 = fabs((double)ray_vec[0]) + fabs((double)ray_vec[1]) + fabs((double)ray_vec[2]);
    double prefix_size = 0.0;
    for (int k = 0; k < na; k++)
    {
        prefix_size = qmax(prefix_size, fabs(a[k][0]) + fabs(a[k][1]) + fabs(a[k][2]));
        prefix_size = qmax(prefix_size,
            fabs(a[k][0] + t_est * (double)ray_vec[0]) +
            fabs(a[k][1] + t_est * (double)ray_vec[1]) +
            fabs(a[k][2] + t_est * (double)ray_vec[2]));
    }
    const double margin = ON_EPSILON + 4e-6 * prefix_size + 4e-7 * ray_l1;

    // Stage 2: verify every corner strictly enters the terminal leaf with full margin.
    double t_max_enter = 0.0;
    for (int k = 0; k < na; k++)
    {
        double t0 = 0.0, t1 = 1.0;
        for (int i = 0; i < pathlen; i++)
        {
            const double ga = raw_a[i][k] - margin;
            const double gb = ga + raw_dv[i];
            if (ga <= 0.0 && gb <= 0.0)
                return BEAM_MIXED;
            if (ga <= 0.0)
                t0 = qmax(t0, ga / (ga - gb));
            else if (gb <= 0.0)
                t1 = qmin(t1, ga / (ga - gb));
            if (!(t0 < t1))
                return BEAM_MIXED;
        }
        if (t0 > t_max_enter)
            t_max_enter = t0;
    }
    if (t_max_enter > t_est)
        return BEAM_MIXED;

    skybeam_t s;
    s.a = a;
    s.na = na;
    s.dir[0] = ray_vec[0];
    s.dir[1] = ray_vec[1];
    s.dir[2] = ray_vec[2];
    s.margin = margin;
    s.forbid_solid = probe_hit_sky;
    int content = 0;
    if (!TestBeamSkyPrefix_r(0, s, 0.0, qmin(1.0, t_max_enter + 1e-6), content, budget))
        return BEAM_MIXED;
    if (out_t_max)
        *out_t_max = qmin(1.0, t_max_enter + 1e-4);
    return probe_hit_sky ? BEAM_CLEAR : BEAM_BLOCKED;
}


typedef struct
{
	Winding *winding;
	dplane_t plane;
	int numedges;
	dplane_t *edges;
	int texinfo;
	bool tex_alphatest;
	vec_t tex_vecs[2][4];
	int tex_width;
	int tex_height;
	const byte *tex_canvas;
} opaqueface_t;
opaqueface_t *opaquefaces;

typedef struct opaquenode_s
{
	planetypes type;
	vec3_t normal;
	vec_t dist;
	int children[2];
	int firstface;
	int numfaces;
} opaquenode_t;
opaquenode_t *opaquenodes;

#ifndef OPAQUE_NODE_INLINECALL
typedef struct
{
	vec3_t mins, maxs;
	int headnode;
} opaquemodel_t;
#endif
opaquemodel_t *opaquemodels;

bool TryMerge (opaqueface_t *f, const opaqueface_t *f2)
{
	if (!f->winding || !f2->winding)
	{
		return false;
	}
	if (fabs (f2->plane.dist - f->plane.dist) > ON_EPSILON
		|| fabs (f2->plane.normal[0] - f->plane.normal[0]) > NORMAL_EPSILON
		|| fabs (f2->plane.normal[1] - f->plane.normal[1]) > NORMAL_EPSILON
		|| fabs (f2->plane.normal[2] - f->plane.normal[2]) > NORMAL_EPSILON
		)
	{
		return false;
	}
	if ((f->tex_alphatest || f2->tex_alphatest) && f->texinfo != f2->texinfo)
	{
		return false;
	}

	Winding *w = f->winding;
	const Winding *w2 = f2->winding;
	const vec_t *pA, *pB, *pC, *pD, *p2A, *p2B, *p2C, *p2D;
	int i, i2;

	for (i = 0; i < w->m_NumPoints; i++)
	{
		for (i2 = 0; i2 < w2->m_NumPoints; i2++)
		{
			pA = w->m_Points[(i+w->m_NumPoints-1)%w->m_NumPoints];
			pB = w->m_Points[i];
			pC = w->m_Points[(i+1)%w->m_NumPoints];
			pD = w->m_Points[(i+2)%w->m_NumPoints];
			p2A = w2->m_Points[(i2+w2->m_NumPoints-1)%w2->m_NumPoints];
			p2B = w2->m_Points[i2];
			p2C = w2->m_Points[(i2+1)%w2->m_NumPoints];
			p2D = w2->m_Points[(i2+2)%w2->m_NumPoints];
			if (!VectorCompare (pB, p2C) || !VectorCompare (pC, p2B))
			{
				continue;
			}
			break;
		}
		if (i2 == w2->m_NumPoints)
		{
			continue;
		}
		break;
	}
	if (i == w->m_NumPoints)
	{
		return false;
	}

	const vec_t *normal = f->plane.normal;
	vec3_t e1, e2;
	dplane_t pl1, pl2;
	int side1, side2;

	VectorSubtract (p2D, pA, e1);
	CrossProduct (normal, e1, pl1.normal); // pointing outward
	if (VectorNormalize (pl1.normal) == 0.0)
	{
		Developer (DEVELOPER_LEVEL_WARNING, "Warning: TryMerge: Empty edge.\n");
		return false;
	}
	pl1.dist = DotProduct (pA, pl1.normal);
	if (DotProduct (pB, pl1.normal) - pl1.dist < -ON_EPSILON)
	{
		return false;
	}
	side1 = (DotProduct (pB, pl1.normal) - pl1.dist > ON_EPSILON)? 1: 0;

	VectorSubtract (pD, p2A, e2);
	CrossProduct (normal, e2, pl2.normal); // pointing outward
	if (VectorNormalize (pl2.normal) == 0.0)
	{
		Developer (DEVELOPER_LEVEL_WARNING, "Warning: TryMerge: Empty edge.\n");
		return false;
	}
	pl2.dist = DotProduct (p2A, pl2.normal);
	if (DotProduct (p2B, pl2.normal) - pl2.dist < -ON_EPSILON)
	{
		return false;
	}
	side2 = (DotProduct (p2B, pl2.normal) - pl2.dist > ON_EPSILON)? 1: 0;

	Winding *neww = new Winding (w->m_NumPoints + w2->m_NumPoints - 4 + side1 + side2);
	int j, k;
	k = 0;
	for (j = (i + 2) % w->m_NumPoints; j != i; j = (j + 1) % w->m_NumPoints)
	{
		VectorCopy (w->m_Points[j], neww->m_Points[k]);
		k++;
	}
	if (side1)
	{
		VectorCopy (w->m_Points[j], neww->m_Points[k]);
		k++;
	}
	for (j = (i2 + 2) % w2->m_NumPoints; j != i2; j = (j + 1) % w2->m_NumPoints)
	{
		VectorCopy (w2->m_Points[j], neww->m_Points[k]);
		k++;
	}
	if (side2)
	{
		VectorCopy (w2->m_Points[j], neww->m_Points[k]);
		k++;
	}
	neww->RemoveColinearPoints ();
	if (neww->m_NumPoints < 3)
	{
		Developer (DEVELOPER_LEVEL_WARNING, "Warning: TryMerge: Empty winding.\n");
		delete neww;
		neww = NULL;
	}
	delete f->winding;
	f->winding = neww;
	return true;
}

int MergeOpaqueFaces (int firstface, int numfaces)
{
	int i, j, newnum;
	opaqueface_t *faces = &opaquefaces[firstface];
	for (i = 0; i < numfaces; i++)
	{
		for (j = 0; j < i; j++)
		{
			if (TryMerge (&faces[i], &faces[j]))
			{
				delete faces[j].winding;
				faces[j].winding = NULL;
				j = -1;
				continue;
			}
		}
	}
	for (i = 0, j = 0; i < numfaces; i++)
	{
		if (faces[i].winding)
		{
			faces[j] = faces[i];
			j++;
		}
	}
	newnum = j;
	for (; j < numfaces; j++)
	{
		memset (&faces[j], 0, sizeof(opaqueface_t));
	}
	return newnum;
}

void BuildFaceEdges (opaqueface_t *f)
{
	if (!f->winding)
		return;
	f->numedges = f->winding->m_NumPoints;
	f->edges = (dplane_t *)calloc (f->numedges, sizeof (dplane_t));
	const vec_t *p1, *p2;
	const vec_t *n = f->plane.normal;
	vec3_t e;
	dplane_t *pl;
	int x;
	for (x = 0; x < f->winding->m_NumPoints; x++)
	{
		p1 = f->winding->m_Points[x];
		p2 = f->winding->m_Points[(x+1)%f->winding->m_NumPoints];
		pl = &f->edges[x];
		VectorSubtract (p2, p1, e);
		CrossProduct (n, e, pl->normal);
		if (VectorNormalize (pl->normal) == 0.0)
		{
			Developer (DEVELOPER_LEVEL_WARNING, "Warning: BuildFaceEdges: Empty edge.\n");
			VectorClear (pl->normal);
			pl->dist = -1;
			continue;
		}
		pl->dist = DotProduct (pl->normal, p1);
	}
}

void CreateOpaqueNodes ()
{
	int i, j;
	opaquemodels = (opaquemodel_t *)calloc (g_nummodels, sizeof (opaquemodel_t));
	opaquenodes = (opaquenode_t *)calloc (g_numnodes, sizeof (opaquenode_t));
	opaquefaces = (opaqueface_t *)calloc (g_numfaces, sizeof (opaqueface_t));
	for (i = 0; i < g_numfaces; i++)
	{
		opaqueface_t *of = &opaquefaces[i];
		dface_t *df = &g_dfaces[i];
		of->winding = new Winding (*df);
		if (of->winding->m_NumPoints < 3)
		{
			delete of->winding;
			of->winding = NULL;
		}
		of->plane = g_dplanes[df->planenum];
		if (df->side)
		{
			VectorInverse (of->plane.normal);
			of->plane.dist = -of->plane.dist;
		}
		of->texinfo = df->texinfo;
		texinfo_t *info = &g_texinfo[of->texinfo];
		for (j = 0; j < 2; j++)
		{
			for (int k = 0; k < 4; k++)
			{
				of->tex_vecs[j][k] = info->vecs[j][k];
			}
		}
		radtexture_t *tex = &g_textures[info->miptex];
		of->tex_alphatest = tex->name[0] == '{';
		of->tex_width = tex->width;
		of->tex_height = tex->height;
		of->tex_canvas = tex->canvas;
	}
	for (i = 0; i < g_numnodes; i++)
	{
		opaquenode_t *on = &opaquenodes[i];
		dnode_t *dn = &g_dnodes[i];
		on->type = g_dplanes[dn->planenum].type;
		VectorCopy (g_dplanes[dn->planenum].normal, on->normal);
		on->dist = g_dplanes[dn->planenum].dist;
		on->children[0] = dn->children[0];
		on->children[1] = dn->children[1];
		on->firstface = dn->firstface;
		on->numfaces = dn->numfaces;
		on->numfaces = MergeOpaqueFaces (on->firstface, on->numfaces);
	}
	for (i = 0; i < g_numfaces; i++)
	{
		BuildFaceEdges (&opaquefaces[i]);
	}
	for (i = 0; i < g_nummodels; i++)
	{
		opaquemodel_t *om = &opaquemodels[i];
		dmodel_t *dm = &g_dmodels[i];
		om->headnode = dm->headnode[0];
		for (j = 0; j < 3; j++)
		{
			om->mins[j] = dm->mins[j] - 1;
			om->maxs[j] = dm->maxs[j] + 1;
		}
	}
}

void DeleteOpaqueNodes ()
{
	int i;
	for (i = 0; i < g_numfaces; i++)
	{
		opaqueface_t *of = &opaquefaces[i];
		if (of->winding)
			delete of->winding;
		if (of->edges)
			free (of->edges);
	}
	free (opaquefaces);
	free (opaquenodes);
	free (opaquemodels);
}

int TestLineOpaque_face (int facenum, const vec3_t hit)
{
	opaqueface_t *thisface = &opaquefaces[facenum];
	int x;
	if (thisface->numedges == 0)
	{
		Developer (DEVELOPER_LEVEL_WARNING, "Warning: TestLineOpaque: Empty face.\n");
		return 0;
	}
	for (x = 0; x < thisface->numedges; x++)
	{
		if (DotProduct (hit, thisface->edges[x].normal) - thisface->edges[x].dist > ON_EPSILON)
		{
			return 0;
		}
	}
	if (thisface->tex_alphatest)
	{
		double x, y;
		x = DotProduct (hit, thisface->tex_vecs[0]) + thisface->tex_vecs[0][3];
		y = DotProduct (hit, thisface->tex_vecs[1]) + thisface->tex_vecs[1][3];
		x = floor (x - thisface->tex_width * floor (x / thisface->tex_width));
		y = floor (y - thisface->tex_height * floor (y / thisface->tex_height));
		x = x > thisface->tex_width - 1? thisface->tex_width - 1: x < 0? 0: x;
		y = y > thisface->tex_height - 1? thisface->tex_height - 1: y < 0? 0: y;
		if (thisface->tex_canvas[(int)y * thisface->tex_width + (int)x] == 0xFF)
		{
			return 0;
		}
	}
	return 1;
}

int TestLineOpaque_r (int nodenum, const vec3_t start, const vec3_t stop)
{
	opaquenode_t *thisnode;
	vec_t front, back;
	if (nodenum < 0)
	{
		return 0;
	}
	thisnode = &opaquenodes[nodenum];
	switch (thisnode->type)
	{
	case plane_x:
		front = start[0] - thisnode->dist;
		back = stop[0] - thisnode->dist;
		break;
	case plane_y:
		front = start[1] - thisnode->dist;
		back = stop[1] - thisnode->dist;
		break;
	case plane_z:
		front = start[2] - thisnode->dist;
		back = stop[2] - thisnode->dist;
		break;
	default:
		front = DotProduct (start, thisnode->normal) - thisnode->dist;
		back = DotProduct (stop, thisnode->normal) - thisnode->dist;
	}
	if (front > ON_EPSILON / 2 && back > ON_EPSILON / 2)
	{
		return TestLineOpaque_r (thisnode->children[0], start, stop);
	}
	if (front < -ON_EPSILON / 2 && back < -ON_EPSILON / 2)
	{
		return TestLineOpaque_r (thisnode->children[1], start, stop);
	}
	if (fabs (front) <= ON_EPSILON && fabs (back) <= ON_EPSILON)
	{
		return TestLineOpaque_r (thisnode->children[0], start, stop)
			|| TestLineOpaque_r (thisnode->children[1], start, stop);
	}
	{
		int side;
		vec_t frac;
		vec3_t mid;
		int facenum;
		side = (front - back) < 0;
		frac = front / (front - back);
		if (frac < 0) frac = 0;
		if (frac > 1) frac = 1;
		mid[0] = start[0] + (stop[0] - start[0]) * frac;
		mid[1] = start[1] + (stop[1] - start[1]) * frac;
		mid[2] = start[2] + (stop[2] - start[2]) * frac;
		for (facenum = thisnode->firstface; facenum < thisnode->firstface + thisnode->numfaces; facenum++)
		{
			if (TestLineOpaque_face (facenum, mid))
			{
				return 1;
			}
		}
		return TestLineOpaque_r (thisnode->children[side], start, mid)
			|| TestLineOpaque_r (thisnode->children[!side], mid, stop);
	}
}

// Union of every opaque entity's bounds, in world space, plus a flat binary BVH
// so per-ray opaque checks run in O(log N) instead of scanning all opaque models.
vec3_t g_opaque_bounds_mins;
vec3_t g_opaque_bounds_maxs;
bool   g_opaque_bounds_valid = false;

struct opaque_bvh_item_t
{
	vec3_t   mins;
	vec3_t   maxs;
	vec3_t   centroid;
	unsigned index;
};

struct opaque_bvh_node_t
{
	vec3_t mins;
	vec3_t maxs;
	int    left;  // >= 0: child node index; < 0: leaf
	int    right; // when leaf: first item index in s_opaque_bvh_indices
	int    count; // when leaf: item count; 0 for internal
};

static std::vector<opaque_bvh_node_t> s_opaque_bvh_nodes;
static std::vector<unsigned>          s_opaque_bvh_indices;

static int BuildOpaqueBVH_r (std::vector<opaque_bvh_item_t> &items, int start, int end)
{
	const int node_idx = (int)s_opaque_bvh_nodes.size ();
	s_opaque_bvh_nodes.push_back (opaque_bvh_node_t());

	vec3_t bmins = {  99999999.0,  99999999.0,  99999999.0 };
	vec3_t bmaxs = { -99999999.0, -99999999.0, -99999999.0 };
	vec3_t cmins = {  99999999.0,  99999999.0,  99999999.0 };
	vec3_t cmaxs = { -99999999.0, -99999999.0, -99999999.0 };

	for (int i = start; i < end; i++)
	{
		for (int k = 0; k < 3; k++)
		{
			if (items[i].mins[k] < bmins[k]) bmins[k] = items[i].mins[k];
			if (items[i].maxs[k] > bmaxs[k]) bmaxs[k] = items[i].maxs[k];
			if (items[i].centroid[k] < cmins[k]) cmins[k] = items[i].centroid[k];
			if (items[i].centroid[k] > cmaxs[k]) cmaxs[k] = items[i].centroid[k];
		}
	}

	const int count = end - start;
	int axis = 0;
	vec_t best_ext = cmaxs[0] - cmins[0];
	for (int k = 1; k < 3; k++)
	{
		const vec_t ext = cmaxs[k] - cmins[k];
		if (ext > best_ext)
		{
			best_ext = ext;
			axis = k;
		}
	}

	if (count <= 2 || best_ext <= 1e-4)
	{
		opaque_bvh_node_t &n = s_opaque_bvh_nodes[node_idx];
		VectorCopy (bmins, n.mins);
		VectorCopy (bmaxs, n.maxs);
		n.left = -1;
		n.right = (int)s_opaque_bvh_indices.size ();
		n.count = count;
		for (int i = start; i < end; i++)
		{
			s_opaque_bvh_indices.push_back (items[i].index);
		}
		return node_idx;
	}

	const int mid = start + (count >> 1);
	std::nth_element (items.begin () + start, items.begin () + mid, items.begin () + end,
		[axis](const opaque_bvh_item_t &a, const opaque_bvh_item_t &b)
		{
			return a.centroid[axis] < b.centroid[axis];
		});

	const int left_idx  = BuildOpaqueBVH_r (items, start, mid);
	const int right_idx = BuildOpaqueBVH_r (items, mid, end);

	opaque_bvh_node_t &n = s_opaque_bvh_nodes[node_idx];
	VectorCopy (bmins, n.mins);
	VectorCopy (bmaxs, n.maxs);
	n.left = left_idx;
	n.right = right_idx;
	n.count = 0;
	return node_idx;
}

static inline bool SegmentIntersectsAABB (const vec_t* p1, const vec_t* p2, const vec3_t mins, const vec3_t maxs)
{
	vec_t tmin = 0.0;
	vec_t tmax = 1.0;
	for (int k = 0; k < 3; k++)
	{
		const vec_t d = p2[k] - p1[k];
		if (fabs (d) < 1e-12)
		{
			if (p1[k] < mins[k] || p1[k] > maxs[k])
			{
				return false;
			}
		}
		else
		{
			const vec_t inv = (vec_t)1.0 / d;
			vec_t t0 = (mins[k] - p1[k]) * inv;
			vec_t t1 = (maxs[k] - p1[k]) * inv;
			if (t0 > t1)
			{
				const vec_t tmp = t0;
				t0 = t1;
				t1 = tmp;
			}
			if (t0 > tmin) tmin = t0;
			if (t1 < tmax) tmax = t1;
			if (tmin > tmax)
			{
				return false;
			}
		}
	}
	return true;
}

void BuildOpaqueBounds ()
{
	g_opaque_bounds_valid = false;
	VectorFill (g_opaque_bounds_mins,  99999999.0);
	VectorFill (g_opaque_bounds_maxs, -99999999.0);
	s_opaque_bvh_nodes.clear ();
	s_opaque_bvh_indices.clear ();

	if (g_opaque_face_count == 0)
	{
		return;
	}

	std::vector<opaque_bvh_item_t> items;
	items.reserve (g_opaque_face_count);

	for (unsigned x = 0; x < g_opaque_face_count; x++)
	{
		const opaquemodel_t *m = &opaquemodels[g_opaque_face_list[x].modelnum];
		opaque_bvh_item_t it;
		it.index = x;
		for (int k = 0; k < 3; k++)
		{
			const vec_t lo = m->mins[k] + g_opaque_face_list[x].origin[k];
			const vec_t hi = m->maxs[k] + g_opaque_face_list[x].origin[k];
			if (lo < g_opaque_bounds_mins[k]) g_opaque_bounds_mins[k] = lo;
			if (hi > g_opaque_bounds_maxs[k]) g_opaque_bounds_maxs[k] = hi;
			it.mins[k] = lo - ON_EPSILON;
			it.maxs[k] = hi + ON_EPSILON;
			it.centroid[k] = (vec_t)0.5 * (lo + hi);
		}
		items.push_back (it);
		g_opaque_bounds_valid = true;
	}

	s_opaque_bvh_nodes.reserve (items.size () * 2);
	s_opaque_bvh_indices.reserve (items.size ());
	BuildOpaqueBVH_r (items, 0, (int)items.size ());
}

bool TestOpaqueBVH (const vec_t* p1, const vec_t* p2, vec3_t &scaleout, int &opaquestyleout)
{
	if (s_opaque_bvh_nodes.empty ())
	{
		return false;
	}
	if (!SegmentIntersectsAABB (p1, p2, s_opaque_bvh_nodes[0].mins, s_opaque_bvh_nodes[0].maxs))
	{
		return false;
	}

	int stack[64];
	int sp = 0;
	stack[sp++] = 0;

	while (sp > 0)
	{
		const opaque_bvh_node_t &n = s_opaque_bvh_nodes[stack[--sp]];
		if (n.left < 0)
		{
			const int end = n.right + n.count;
			for (int i = n.right; i < end; i++)
			{
				const unsigned x = s_opaque_bvh_indices[i];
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
		}
		else
		{
			const int l = n.left;
			const int r = n.right;
			if (SegmentIntersectsAABB (p1, p2, s_opaque_bvh_nodes[r].mins, s_opaque_bvh_nodes[r].maxs))
			{
				stack[sp++] = r;
			}
			if (SegmentIntersectsAABB (p1, p2, s_opaque_bvh_nodes[l].mins, s_opaque_bvh_nodes[l].maxs))
			{
				stack[sp++] = l;
			}
		}
	}
	return false;
}

bool OpaqueSphereNearAny (const vec3_t center, vec_t radius)
{
	if (s_opaque_bvh_nodes.empty ())
	{
		return false;
	}
	const vec_t r = radius + (vec_t)1.0;
	auto hits_box = [&](const vec3_t mins, const vec3_t maxs) -> bool
	{
		return center[0] + r >= mins[0] && center[0] - r <= maxs[0]
			&& center[1] + r >= mins[1] && center[1] - r <= maxs[1]
			&& center[2] + r >= mins[2] && center[2] - r <= maxs[2];
	};
	if (!hits_box (s_opaque_bvh_nodes[0].mins, s_opaque_bvh_nodes[0].maxs))
	{
		return false;
	}
	int stack[64];
	int sp = 0;
	stack[sp++] = 0;
	while (sp > 0)
	{
		const opaque_bvh_node_t &n = s_opaque_bvh_nodes[stack[--sp]];
		if (n.left < 0)
		{
			const int end = n.right + n.count;
			for (int i = n.right; i < end; i++)
			{
				const unsigned x = s_opaque_bvh_indices[i];
				const opaquemodel_t *m = &opaquemodels[g_opaque_face_list[x].modelnum];
				const vec_t *org = g_opaque_face_list[x].origin;
				if (center[0] + r >= m->mins[0] + org[0] && center[0] - r <= m->maxs[0] + org[0]
					&& center[1] + r >= m->mins[1] + org[1] && center[1] - r <= m->maxs[1] + org[1]
					&& center[2] + r >= m->mins[2] + org[2] && center[2] - r <= m->maxs[2] + org[2])
				{
					return true;
				}
			}
		}
		else
		{
			if (hits_box (s_opaque_bvh_nodes[n.right].mins, s_opaque_bvh_nodes[n.right].maxs))
			{
				stack[sp++] = n.right;
			}
			if (hits_box (s_opaque_bvh_nodes[n.left].mins, s_opaque_bvh_nodes[n.left].maxs))
			{
				stack[sp++] = n.left;
			}
		}
	}
	return false;
}

bool SegmentBoxMayHitOpaque (const vec3_t lo, const vec3_t hi)
{
	if (StudioBoxIntersectsAABB (lo, hi))
		return true;
	if (s_opaque_bvh_nodes.empty ())
		return false;
	const vec_t pad = (vec_t)1.0;
	auto hits_box = [&](const vec3_t mins, const vec3_t maxs) -> bool
	{
		return hi[0] + pad >= mins[0] && lo[0] - pad <= maxs[0]
			&& hi[1] + pad >= mins[1] && lo[1] - pad <= maxs[1]
			&& hi[2] + pad >= mins[2] && lo[2] - pad <= maxs[2];
	};
	if (!hits_box (s_opaque_bvh_nodes[0].mins, s_opaque_bvh_nodes[0].maxs))
		return false;
	int stack[64];
	int sp = 0;
	stack[sp++] = 0;
	while (sp > 0)
	{
		const opaque_bvh_node_t &n = s_opaque_bvh_nodes[stack[--sp]];
		if (n.left < 0)
		{
			const int end = n.right + n.count;
			for (int i = n.right; i < end; i++)
			{
				const unsigned x = s_opaque_bvh_indices[i];
				const opaquemodel_t *m = &opaquemodels[g_opaque_face_list[x].modelnum];
				const vec_t *org = g_opaque_face_list[x].origin;
				if (hi[0] + pad >= m->mins[0] + org[0] && lo[0] - pad <= m->maxs[0] + org[0]
					&& hi[1] + pad >= m->mins[1] + org[1] && lo[1] - pad <= m->maxs[1] + org[1]
					&& hi[2] + pad >= m->mins[2] + org[2] && lo[2] - pad <= m->maxs[2] + org[2])
					return true;
			}
		}
		else
		{
			if (hits_box (s_opaque_bvh_nodes[n.right].mins, s_opaque_bvh_nodes[n.right].maxs))
				stack[sp++] = n.right;
			if (hits_box (s_opaque_bvh_nodes[n.left].mins, s_opaque_bvh_nodes[n.left].maxs))
				stack[sp++] = n.left;
		}
	}
	return false;
}

bool SkyBeamMayHitOpaque (const vec3_t tile_min, const vec3_t tile_max, const vec3_t ray_vec, double max_t)
{
	if (StudioRayBoxMayHit (tile_min, tile_max, ray_vec, max_t))
		return true;
	if (s_opaque_bvh_nodes.empty ())
		return false;
	const vec3_t zero = { 0.0, 0.0, 0.0 };
	const vec3_t ray_end = {
		(vec_t)((double)ray_vec[0] * max_t),
		(vec_t)((double)ray_vec[1] * max_t),
		(vec_t)((double)ray_vec[2] * max_t)
	};
	const vec_t pad = (vec_t)1.0;
	auto hits_box = [&](const vec3_t bmins, const vec3_t bmaxs) -> bool
	{
		const vec3_t emin = {
			bmins[0] - tile_max[0] - pad,
			bmins[1] - tile_max[1] - pad,
			bmins[2] - tile_max[2] - pad
		};
		const vec3_t emax = {
			bmaxs[0] - tile_min[0] + pad,
			bmaxs[1] - tile_min[1] + pad,
			bmaxs[2] - tile_min[2] + pad
		};
		return SegmentIntersectsAABB (zero, ray_end, emin, emax);
	};
	if (!hits_box (s_opaque_bvh_nodes[0].mins, s_opaque_bvh_nodes[0].maxs))
		return false;
	int stack[64];
	int sp = 0;
	stack[sp++] = 0;
	while (sp > 0)
	{
		const opaque_bvh_node_t &n = s_opaque_bvh_nodes[stack[--sp]];
		if (n.left < 0)
		{
			const int end = n.right + n.count;
			for (int i = n.right; i < end; i++)
			{
				const unsigned x = s_opaque_bvh_indices[i];
				const opaquemodel_t *m = &opaquemodels[g_opaque_face_list[x].modelnum];
				const vec_t *org = g_opaque_face_list[x].origin;
				const vec3_t bmins = { m->mins[0] + org[0], m->mins[1] + org[1], m->mins[2] + org[2] };
				const vec3_t bmaxs = { m->maxs[0] + org[0], m->maxs[1] + org[1], m->maxs[2] + org[2] };
				if (hits_box (bmins, bmaxs))
					return true;
			}
		}
		else
		{
			if (hits_box (s_opaque_bvh_nodes[n.right].mins, s_opaque_bvh_nodes[n.right].maxs))
				stack[sp++] = n.right;
			if (hits_box (s_opaque_bvh_nodes[n.left].mins, s_opaque_bvh_nodes[n.left].maxs))
				stack[sp++] = n.left;
		}
	}
	return false;
}

int TestLineOpaque (int modelnum, const vec3_t modelorigin, const vec3_t start, const vec3_t stop)
{
	opaquemodel_t *thismodel = &opaquemodels[modelnum];
	vec_t front, back, frac;
	vec3_t p1, p2;
	VectorSubtract (start, modelorigin, p1);
	VectorSubtract (stop, modelorigin, p2);
	int axial;
	for (axial = 0; axial < 3; axial++)
	{
		front = p1[axial] - thismodel->maxs[axial];
		back = p2[axial] - thismodel->maxs[axial];
		if (front >= -ON_EPSILON && back >= -ON_EPSILON)
		{
			return 0;
		}
		if (front > ON_EPSILON || back > ON_EPSILON)
		{
			frac = front / (front - back);
			if (front > back)
			{
				p1[0] = p1[0] + (p2[0] - p1[0]) * frac;
				p1[1] = p1[1] + (p2[1] - p1[1]) * frac;
				p1[2] = p1[2] + (p2[2] - p1[2]) * frac;
			}
			else
			{
				p2[0] = p1[0] + (p2[0] - p1[0]) * frac;
				p2[1] = p1[1] + (p2[1] - p1[1]) * frac;
				p2[2] = p1[2] + (p2[2] - p1[2]) * frac;
			}
		}
		front = thismodel->mins[axial] - p1[axial];
		back = thismodel->mins[axial] - p2[axial];
		if (front >= -ON_EPSILON && back >= -ON_EPSILON)
		{
			return 0;
		}
		if (front > ON_EPSILON || back > ON_EPSILON)
		{
			frac = front / (front - back);
			if (front > back)
			{
				p1[0] = p1[0] + (p2[0] - p1[0]) * frac;
				p1[1] = p1[1] + (p2[1] - p1[1]) * frac;
				p1[2] = p1[2] + (p2[2] - p1[2]) * frac;
			}
			else
			{
				p2[0] = p1[0] + (p2[0] - p1[0]) * frac;
				p2[1] = p1[1] + (p2[1] - p1[1]) * frac;
				p2[2] = p1[2] + (p2[2] - p1[2]) * frac;
			}
		}
	}
	return TestLineOpaque_r (thismodel->headnode, p1, p2);
}

int CountOpaqueFaces_r (opaquenode_t *node)
{
	int count;
	count = node->numfaces;
	if (node->children[0] >= 0)
	{
		count += CountOpaqueFaces_r (&opaquenodes[node->children[0]]);
	}
	if (node->children[1] >= 0)
	{
		count += CountOpaqueFaces_r (&opaquenodes[node->children[1]]);
	}
	return count;
}

int CountOpaqueFaces (int modelnum)
{
	return CountOpaqueFaces_r (&opaquenodes[opaquemodels[modelnum].headnode]);
}

int TestPointOpaque_r (int nodenum, bool solid, const vec3_t point)
{
	opaquenode_t *thisnode;
	vec_t dist;
	while (1)
	{
		if (nodenum < 0)
		{
			if (solid && g_dleafs[-nodenum-1].contents == CONTENTS_SOLID)
				return 1;
			else
				return 0;
		}
		thisnode = &opaquenodes[nodenum];
		switch (thisnode->type)
		{
		case plane_x:
			dist = point[0] - thisnode->dist;
			break;
		case plane_y:
			dist = point[1] - thisnode->dist;
			break;
		case plane_z:
			dist = point[2] - thisnode->dist;
			break;
		default:
			dist = DotProduct (point, thisnode->normal) - thisnode->dist;
		}
		if (dist > HUNT_WALL_EPSILON)
		{
			nodenum = thisnode->children[0];
		}
		else if (dist < -HUNT_WALL_EPSILON)
		{
			nodenum = thisnode->children[1];
		}
		else
		{
			break;
		}
	}
	{
		int facenum;
		for (facenum = thisnode->firstface; facenum < thisnode->firstface + thisnode->numfaces; facenum++)
		{
			if (TestLineOpaque_face (facenum, point))
			{
				return 1;
			}
		}
	}
	return TestPointOpaque_r (thisnode->children[0], solid, point)
		|| TestPointOpaque_r (thisnode->children[1], solid, point);
}

#ifndef OPAQUE_NODE_INLINECALL
int TestPointOpaque (int modelnum, const vec3_t modelorigin, bool solid, const vec3_t point)
{
	opaquemodel_t *thismodel = &opaquemodels[modelnum];
	vec3_t newpoint;
	VectorSubtract (point, modelorigin, newpoint);
	int axial;
	for (axial = 0; axial < 3; axial++)
	{
		if (newpoint[axial] > thismodel->maxs[axial])
			return 0;
		if (newpoint[axial] < thismodel->mins[axial])
			return 0;
	}
	return TestPointOpaque_r (thismodel->headnode, solid, newpoint);
}
#endif

