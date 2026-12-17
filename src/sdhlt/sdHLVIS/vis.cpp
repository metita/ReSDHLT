/*
 
    VISIBLE INFORMATION SET    -aka-    V I S

    Code based on original code from Valve Software, 
    Modified by Sean "Zoner" Cavanaugh (seanc@gearboxsoftware.com) with permission.
    Modified by Tony "Merl" Moore (merlinis@bigpond.net.au)
    Contains code by Skyler "Zipster" York (zipster89134@hotmail.com) - Included with permission.
    Modified by amckern (amckern@yahoo.com)
    Modified by vluzacn (vluzacn@163.com)
    Modified by seedee (cdaniel9000@gmail.com)

*/

#include "vis.h"
#ifdef SYSTEM_WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
// std:clamp() is at least MVSC 19
#define CLAMP(x, min, max) x <= min ? min : x >= max ? max : x
#endif

#ifdef SYSTEM_POSIX
#include <algorithm>
#define CLAMP(x, min, max) std::clamp(x, min, max)
#endif

#ifdef ZHLT_NETVIS
#include "zlib.h"
#endif
#include <algorithm>
#include <string>
#include <algorithm>
#include <fstream>
#include <vector>
#include <iostream>
#include <cstdint>
#include <filesystem>
#ifndef SYSTEM_WIN32
#include <unistd.h>
#endif

/*

 NOTES

*/

int             g_numportals = 0;
unsigned        g_portalleafs = 0;

portal_t*       g_portals;
std::atomic<bool>* g_portaldone;
static portal_t** g_portalorder;                           // portals by flow rank

leaf_t*         g_leafs;
int				*g_leafstarts;
int				*g_leafcounts;
int				g_leafcount_all;

// AJM: MVD
//

static byte*    vismap;
static byte*    vismap_p;
static byte*    vismap_end;                                // past visfile
static int      originalvismapsize;

#ifndef ZHLT_NETVIS
static bool g_incremental_vis = false;
#endif

byte*           g_uncompressed;                            // [bitbytes*portalleafs]

unsigned        g_bitbytes;                                // (portalleafs+63)>>3
unsigned        g_bitlongs;

bool            g_fastvis = DEFAULT_FASTVIS;
bool            g_fullvis = DEFAULT_FULLVIS;
bool            g_nofixprt = DEFAULT_NOFIXPRT;                   //seedee
bool            g_estimate = DEFAULT_ESTIMATE;
bool            g_chart = DEFAULT_CHART;
bool            g_info = DEFAULT_INFO;

// AJM: MVD
unsigned int	g_maxdistance = DEFAULT_MAXDISTANCE_RANGE;
//bool			g_postcompile = DEFAULT_POST_COMPILE;
//
const int		g_overview_max = MAX_MAP_ENTITIES;
overview_t		g_overview[g_overview_max];
int				g_overview_count = 0;
leafinfo_t*		g_leafinfos = NULL;

const int       g_room_max = MAX_MAP_ENTITIES;
room_t          g_room[g_room_max];
int             g_room_count = 0;

static int      totalvis = 0;

#if ZHLT_ZONES
Zones*          g_Zones;
#endif

#ifdef ZHLT_NETVIS
// -- these are definitions and initializations of C/CPP common variables
volatile int    g_visportalindex = UNINITIALIZED_PORTAL_INDEX;  // a client's portal index : current portalindex being worked on


volatile int    g_visportals = 0;                          // the total portals in the map
volatile int    g_visleafs = 0;                            // the total portal leafs in the map
volatile int    g_vislocalportal = 0;                      // number of portals solved locally
volatile enum vis_states g_visstate = VIS_STARTUP;         // current step of execution
volatile enum vis_modes g_vismode = VIS_MODE_NULL;         // style of execution (client or server)
volatile int    g_visleafthread = 0;                       // control flag (are we ready to leafthread)
unsigned int    g_rate = DEFAULT_NETVIS_RATE;
volatile double g_starttime = 0;                           // Start time (from I_FloatTime())
volatile unsigned long g_idletime = 0;                     // Accumulated idle time in milliseconds (rolls over after 46.7 days, hopefully a vis client wont run that long)
volatile unsigned long g_serverindex = 0;                  // client only variable, server index for calculating percentage indicators on the client
short           g_port = DEFAULT_NETVIS_PORT;
const char*     g_server_addr = NULL;


volatile bool   g_bsp_downloaded = false;       // Client variable
volatile bool   g_prt_downloaded = false;       // Client variable
volatile bool   g_mightsee_downloaded = false;  // Client variable

char*           g_bsp_image = NULL;         // Client/Server variable : Server uses it for cache for connecting clients, clients download it to memory to not require filesystem usage 
char*           g_prt_image = NULL;         // Client/Server variable : Server uses it for cache for connecting clients, clients download it to memory to not require filesystem usage 
unsigned long   g_bsp_compressed_size = 0;  // Server variable
unsigned long   g_prt_compressed_size = 0;  // Server variable
unsigned long   g_bsp_size = 0;             // Server variable
unsigned long   g_prt_size = 0;             // Server variable
#endif

// AJM: addded in
// =====================================================================================
//  GetParamsFromEnt
//      this function is called from parseentity when it encounters the 
//      info_compile_parameters entity. each tool should have its own version of this
//      to handle its own specific settings.
// =====================================================================================
void            GetParamsFromEnt(entity_t* mapent)
{
    int iTmp;

    Log("\nCompile Settings detected from info_compile_parameters entity\n");

    // verbose(choices) : "Verbose compile messages" : 0 = [ 0 : "Off" 1 : "On" ]
    iTmp = IntForKey(mapent, "verbose");
    if (iTmp == 1)
    {
        g_verbose = true;
    }
    else if (iTmp == 0)
    {
        g_verbose = false;
    }
    Log("%30s [ %-9s ]\n", "Compile Option", "setting");
    Log("%30s [ %-9s ]\n", "Verbose Compile Messages", g_verbose ? "on" : "off");

    // estimate(choices) :"Estimate Compile Times?" : 0 = [ 0: "Yes" 1: "No" ]
    if (IntForKey(mapent, "estimate")) 
    {
        g_estimate = true;
    }
    else
    {
        g_estimate = false;
    }
    Log("%30s [ %-9s ]\n", "Estimate Compile Times", g_estimate ? "on" : "off");

	// priority(choices) : "Priority Level" : 0 = [	0 : "Normal" 1 : "High"	-1 : "Low" ]
	if (!strcmp(ValueForKey(mapent, "priority"), "1"))
    {
        g_threadpriority = eThreadPriorityHigh;
        Log("%30s [ %-9s ]\n", "Thread Priority", "high");
    }
    else if (!strcmp(ValueForKey(mapent, "priority"), "-1"))
    {
        g_threadpriority = eThreadPriorityLow;
        Log("%30s [ %-9s ]\n", "Thread Priority", "low");
    }

    /*
    hlvis(choices) : "HLVIS" : 2 = 
    [ 
        0 : "Off"
        1 : "Fast"
        2 : "Normal" 
        3 : "Full"
    ]
    */
    iTmp = IntForKey(mapent, "hlvis");
    if (iTmp == 0)
    {
        Fatal(assume_TOOL_CANCEL, 
            "%s flag was not checked in info_compile_parameters entity, execution of %s cancelled", g_Program, g_Program);
        CheckFatal();   
    }
    else if (iTmp == 1)
    {
        g_fastvis = true;
        g_fullvis = false;
    }
    else if (iTmp == 2)
    {
        g_fastvis = false;
        g_fullvis = false;
    }
    else if (iTmp == 3)
    {
        g_fullvis = true;
        g_fastvis = false;
    }
    Log("%30s [ %-9s ]\n", "Fast VIS", g_fastvis ? "on" : "off"); 
    Log("%30s [ %-9s ]\n", "Full VIS", g_fullvis ? "on" : "off" );

    ///////////////////
    Log("\n");
}

// =====================================================================================
//  PlaneFromWinding
// =====================================================================================
static void     PlaneFromWinding(winding_t* w, plane_t* plane)
{
    vec3_t          v1;
    vec3_t          v2;

    // calc plane
    VectorSubtract(w->points[2], w->points[1], v1);
    VectorSubtract(w->points[0], w->points[1], v2);
    CrossProduct(v2, v1, plane->normal);
    VectorNormalize(plane->normal);
    plane->dist = DotProduct(w->points[0], plane->normal);
}

// =====================================================================================
//  NewWinding
// =====================================================================================
static winding_t* NewWinding(const int points)
{
    winding_t*      w;
    int             size;

    if (points > MAX_POINTS_ON_WINDING)
    {
        Error("NewWinding: %i points > MAX_POINTS_ON_WINDING", points);
    }

    size = (int)(intptr_t)((winding_t*)0)->points[points];
    w = (winding_t*)calloc(1, size);

    return w;
}

//=============================================================================

/////////
// NETVIS
#ifdef ZHLT_NETVIS

// =====================================================================================
//  GetPortalPtr
//      converts a portal index to a pointer
// =====================================================================================
portal_t*       GetPortalPtr(const long index)
{
    if (index < (g_numportals * 2))
    {
        return g_portals + index;
    }
    else
    {
        return (NULL);
    }
}


// =====================================================================================
//  GetNextPortalIndex
//      This is called by ClientSockets
// =====================================================================================
int             GetNextPortalIndex()
{
    int             j;
    int             best = NO_PORTAL_INDEX;
    portal_t*       p;
    portal_t*       tp;
    int             min;

    ThreadLock();

    min = 99999;
    p = NULL;

    for (j = 0, tp = g_portals; j < g_numportals * 2; j++, tp++)
    {
        if (tp->nummightsee < min && tp->status == stat_none)
        {
            min = tp->nummightsee;
            p = tp;
            best = j;
        }
    }

    if (p)
    {
        p->status = stat_working;
    }
    else
    {
        best = NO_PORTAL_INDEX;                            // hack to return NO_PORTAL_INDEX to the queue'ing code
    }

    ThreadUnlock();

    return best;
}

// =====================================================================================
//  AllPortalsDone
//      returns true if all portals are done...
// =====================================================================================
static int      AllPortalsDone()
{
    const unsigned  numportals = g_numportals * 2;
    portal_t*       tp;

    unsigned        j;
    for (j = 0, tp = g_portals; j < numportals; j++, tp++)
    {
        if (tp->status != stat_done)
        {
            return 0;
        }
    }

    return 1;
}

#endif
// NETVIS
///////////

// =====================================================================================
//  GetNextPortal
//      Returns the next portal for a thread to work on
//      Returns the portals from the least complex, so the later ones can reuse the earlier information.
// =====================================================================================
static portal_t* GetNextPortal()
{
#ifndef ZHLT_NETVIS
    // SortPortals already put the portals in the order the old per-call scan
    // produced one at a time under the global lock.
    const int       work = GetThreadWork();
    portal_t*       p;

    if (work == -1)
    {
        return NULL;
    }
    p = g_portalorder[work];
    p->status = stat_working;
    return p;
#else
    int             j;
    portal_t*       p;
    portal_t*       tp;
    int             min;

    if (g_vismode == VIS_MODE_SERVER)
    {
        ThreadLock();

        min = 99999;
        p = NULL;

        for (j = 0, tp = g_portals; j < g_numportals * 2; j++, tp++)
        {
            if (tp->nummightsee < min && tp->status == stat_none)
            {
                min = tp->nummightsee;
                p = tp;
                g_visportalindex = j;
            }
        }

        if (p)
        {
            p->status = stat_working;
        }

        ThreadUnlock();

        return p;
    }
    else                                                   // AS CLIENT
    {
        while (getWorkFromClientQueue() == WAITING_FOR_PORTAL_INDEX)
        {
            unsigned        delay = 100;

            g_idletime += delay;                           // This is the only point where the portal work goes idle, so its easy to add up just how idle it is.
            if (!isConnectedToServer())
            {
                Error("Unexepected disconnect from server(1)
");
            }
            NetvisSleep(delay);
        }

        if (g_visportalindex == NO_PORTAL_INDEX)
        {
            g_visstate = VIS_CLIENT_DONE;
            Send_VIS_GOING_DOWN(g_ClientSession);
            return NULL;
        }

        // convert index to pointer
        tp = GetPortalPtr(g_visportalindex);

        if (tp)
        {
            tp->status = stat_working;
        }
        return (tp);
    }
#endif
}




// =====================================================================================
//  LeafThread
// =====================================================================================
#ifdef SYSTEM_WIN32
#pragma warning(push)
#pragma warning(disable: 4100)                             // unreferenced formal parameter
#endif

#ifndef ZHLT_NETVIS
static void     LeafThread(int unused)
{
    portal_t*       p;

    while (1)
    {
        // Queued subtrees belong to portals already in flight, which later
        // portals wait on, so they come before starting a new portal.
        if (RunQueuedFlowTask())
        {
            continue;
        }
        if (!(p = GetNextPortal()))
        {
            break;
        }

        PortalFlow(p);

        Verbose("portal:%4i  mightsee:%4i  cansee:%4i\n", (int)(p - g_portals), p->nummightsee, p->numcansee);
    }
    HelpUntilAllPortalsDone();
}
#endif //!ZHLT_NETVIS

#ifdef ZHLT_NETVIS

static void     LeafThread(int unused)
{
    if (g_vismode == VIS_MODE_CLIENT)
    {
        portal_t*       p;

        g_visstate = VIS_BASE_PORTAL_VIS_SERVER_WAIT;
        Send_VIS_LEAFTHREAD(g_visleafs, g_visportals, g_bitbytes);
        while (!g_visleafthread)
        {
            if (!isConnectedToServer())
            {
                Error("Unexepected disconnect from server(2)\n");
            }
            NetvisSleep(100);
        }
        g_visstate = VIS_PORTAL_FLOW;
        Send_VIS_WANT_FULL_SYNC();

        while (!g_NetvisAbort)
        {
            if (!(p = GetNextPortal()))
            {
                return;
            }

            PortalFlow(p);
            Send_VIS_DONE_PORTAL(g_visportalindex, p);
            g_vislocalportal++;
        }
    }
    else if (g_vismode == VIS_MODE_SERVER)
    {
#if 0
        // Server does zero work in ZHLT netvis
        g_visstate = VIS_WAIT_CLIENTS;
        while (!g_NetvisAbort)
        {
            NetvisSleep(1000);
            if (AllPortalsDone())
            {
                g_visstate = VIS_POST;
                return;
            }
        }
#else
        portal_t*       p;

        g_visstate = VIS_WAIT_CLIENTS;
        while (!g_NetvisAbort)
        {
            if (!(p = GetNextPortal()))
            {
                if (AllPortalsDone())
                {
                    g_visstate = VIS_POST;
                    return;
                }
                NetvisSleep(1000);                         // No need to churn while waiting on slow clients
                continue;
            }
            PortalFlow(p);
            g_vislocalportal++;
        }
#endif
    }
    else
    {
        hlassume(false, assume_VALID_NETVIS_STATE);
    }
}
#endif

#ifdef SYSTEM_WIN32
#pragma warning(pop)
#endif

std::unordered_map<int, bool> leaf_flow_add_exclude = {};

//Recursively collect the leaves within neighbor portal jumps of current
static void LeafFlowNeighborCollect(const int current, const int neighbor, std::vector<int> &cluster)
{
    cluster.push_back(current);
    leaf_flow_add_exclude[current] = true;

    if (neighbor == 0)
    {
        return;
    }
    auto leaf = &g_leafs[current];

    for (int i = 0; i < leaf->numportals; i++)
    {
        auto p = leaf->portals[i];

        if (leaf_flow_add_exclude[p->leaf])
        {
            continue;
        }
        LeafFlowNeighborCollect (p->leaf, neighbor - 1, cluster);
    }
}

//Links the leaf clusters grown around each end of every info_portal
static void ApplyRoomLinks()
{
    unsigned i;

    for (i = 0; i < g_portalleafs; i++)
    {
        for (roomlink_t &link : g_leafinfos[i].links)
        {
            std::vector<int> source;
            std::vector<int> target;
            LeafFlowNeighborCollect (i, link.neighbor, source);
            leaf_flow_add_exclude.clear();
            LeafFlowNeighborCollect (link.leaf, link.target_neighbor, target);
            leaf_flow_add_exclude.clear();
            Verbose("info_portal leaf %i links %i leaves to %i leaves at neighbor %i and %i\n", (int)i, (int)source.size(), (int)target.size(), link.neighbor, link.target_neighbor);

            if ((long long)source.size() * (long long)target.size() > 262144)
            {
                Warning("info_portal at leaf %i links too many leaves, lower the neighbor values", (int)i);
            }
            if (link.reverse)
            {
                for (int from : source)
                {
                    for (int to : target)
                    {
                        if (from != to)
                        {
                            g_leafinfos[from].removed_leaves.push_back(to);

                            if (!link.oneway)
                            {
                                g_leafinfos[to].removed_leaves.push_back(from);
                            }
                        }
                    }
                }
            }
            else
            {
                for (int from : source)
                {
                    for (int to : target)
                    {
                        g_uncompressed[from * g_bitbytes + (to >> 3)] |= (1 << (to & 7));

                        if (!link.oneway)
                        {
                            g_uncompressed[to * g_bitbytes + (from >> 3)] |= (1 << (from & 7));
                        }
                    }
                }
            }
        }
    }
}

// =====================================================================================
//  LeafFlow
//      Builds the entire visibility list for a leaf
// =====================================================================================
static std::vector<byte> g_skyboxMask;
static bool g_portalLeafsMatchDisk;
static void PrepareLeafFlow()
{
    g_skyboxMask.assign(g_bitbytes, 0);
    g_portalLeafsMatchDisk = true;
    for (int i = 0; i < g_portalleafs; ++i)
    {
        if (g_leafcounts[i] != 1 || g_leafstarts[i] != i)
            g_portalLeafsMatchDisk = false;
        if (g_leafinfos[i].isskyboxpoint)
            g_skyboxMask[i >> 3] |= 1u << (i & 7);
    }
}

static unsigned CountVisibleBits(const byte* data, unsigned bytes)
{
    constexpr byte bits[16] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4};
    unsigned count = 0;
    for (unsigned i = 0; i < bytes; ++i)
        count += bits[data[i] & 15] + bits[data[i] >> 4];
    return count;
}

static void     LeafFlow(const int leafnum)
{
    leaf_t*         leaf;
    byte*           outbuffer;
    byte            compressed[MAX_MAP_LEAFS / 8];
    unsigned        i;
    unsigned        j;
    int             k;
    int             tmp;
    int             numvis;
    byte*           dest;
    portal_t*       p;

    //
    // flow through all portals, collecting visible bits
    //
    memset(compressed, 0, sizeof(compressed));
    outbuffer = g_uncompressed + leafnum * g_bitbytes;
    leaf = &g_leafs[leafnum];
    tmp = 0;

    const unsigned offset = leafnum >> 3;
    const unsigned bit = (1 << (leafnum & 7));

    for (i = 0; i < leaf->numportals; i++)
    {
        p = leaf->portals[i];
        if (p->status != stat_done)
        {
            Error("portal not done (leaf %d)", leafnum);
        }

        {
            byte* dst = outbuffer;
            byte* src = p->visbits;
            for (j=0; j<g_bitbytes; j++, dst++, src++)
            {
                *dst |= *src;
            }
        }

        if ((tmp == 0) && (outbuffer[offset] & bit))
        {
            tmp = 1;
            Warning("Leaf portals saw into leaf");
            Log("    Problem at portal between leaves %i and %i:\n   ", leafnum, p->leaf);
            for (k = 0; k < p->winding->numpoints; k++)
            {
                Log("    (%4.3f %4.3f %4.3f)\n", p->winding->points[k][0], p->winding->points[k][1], p->winding->points[k][2]);
            }
            Log("\n");
        }
    }

    outbuffer[offset] |= bit;

	if (g_leafinfos[leafnum].isoverviewpoint)
	{
		for (i = 0; i < g_portalleafs; i++)
		{
			outbuffer[i >> 3] |= (1 << (i & 7));
		}
	}
    for (i = 0; i < g_bitbytes; ++i)
        outbuffer[i] |= g_skyboxMask[i];

	for (int r : g_leafinfos[leafnum].removed_leaves) //Reversed info_portal must clear bits after portal flow
	{
		if (r != leafnum)
		{
			outbuffer[r >> 3] &= ~(1 << (r & 7));
		}
	}

    const unsigned fullbytes = g_portalleafs >> 3;
    numvis = (int)CountVisibleBits(outbuffer, fullbytes);
    const unsigned tail = g_portalleafs & 7;
    if (tail)
    {
        const byte partial = outbuffer[fullbytes] & ((1u << tail) - 1);
        numvis += CountVisibleBits(&partial, 1);
    }

    //
    // compress the bit string
    //
    Verbose("leaf %4i : %4i visible\n", leafnum, numvis);
    totalvis += numvis;

	byte buffer2[MAX_MAP_LEAFS / 8];
	int diskbytes = (g_leafcount_all + 7) >> 3;
    if (g_portalLeafsMatchDisk)
    {
        // The common case needs no portal-to-disk bit expansion.
        memcpy(buffer2, outbuffer, diskbytes);
        if (tail)
            buffer2[diskbytes - 1] &= (1u << tail) - 1;
    }
    else
    {
        memset(buffer2, 0, diskbytes);
        for (i = 0; i < g_portalleafs; ++i)
        {
            if (!(outbuffer[i >> 3] & (1u << (i & 7))))
                continue;
            for (j = 0; j < g_leafcounts[i]; ++j)
            {
                const unsigned leafpos = g_leafstarts[i] + j;
                buffer2[leafpos >> 3] |= 1u << (leafpos & 7);
            }
        }
    }
	i = CompressVis (buffer2, diskbytes, compressed, sizeof (compressed));

    dest = vismap_p;
    vismap_p += i;

    if (vismap_p > vismap_end)
    {
        Error("Vismap expansion overflow");
    }

	for (j = 0; j < g_leafcounts[leafnum]; j++)
	{
		g_dleafs[g_leafstarts[leafnum] + j + 1].visofs = dest - vismap;
	}

    memcpy(dest, compressed, i);
}

// =====================================================================================
//  CalcPortalVis
// =====================================================================================
static void     CalcPortalVis()
{
#ifndef ZHLT_NETVIS
    // g_fastvis just uses mightsee for a very loose bound
    if (g_fastvis)
    {
        int             i;

        for (i = 0; i < g_numportals * 2; i++)
        {
            g_portals[i].visbits = g_portals[i].mightsee;
            g_portals[i].status = stat_done;
        }
        return;
    }
#endif

#ifdef ZHLT_NETVIS
    LeafThread(0);
#else
    InitPortalFlow(g_numportals * 2);
    NamedRunThreadsOn(g_numportals * 2, g_estimate, LeafThread);
#endif
}

//////////////
// ZHLT_NETVIS

#ifdef ZHLT_NETVIS
// =====================================================================================
//  CalcVis
// =====================================================================================
static void     CalcVis()
{
    unsigned        lastpercent = 0;
    int             x, size;

    if (g_vismode == VIS_MODE_SERVER)
    {
        g_visstate = VIS_BASE_PORTAL_VIS;
        Log("BasePortalVis: \n");
        
        for (x = 0, size = g_numportals * 2; x < size; x++)
        {
            unsigned        percent = (x * 100 / size);
            
            if (percent && (percent != lastpercent) && ((percent % 10) == 0))
            {
                lastpercent = percent;
				PrintConsole
					("%d%%....", percent);
            }
            BasePortalVis(x);
        }
		PrintConsole
			("\n");
    }
    else
    {
        Send_VIS_WANT_MIGHTSEE_DATA();
        while(!g_mightsee_downloaded)
        {
            if (!isConnectedToServer())
            {
                Error("Unexepected disconnect from server(3)\n");
            }
            NetvisSleep(100);
        }
    }

    g_visportals = g_numportals;
    g_visleafs = g_portalleafs;

    g_starttime = I_FloatTime();
    StartStatusDisplayThread(g_rate);
    CalcPortalVis();

    if (g_vismode == VIS_MODE_SERVER)
    {
        unsigned int    i;

        for (i = 0; i < g_portalleafs; i++)
        {
            LeafFlow(i);
        }

        Log("average leafs visible: %i\n", totalvis / g_portalleafs);
    }
}
#endif

#ifndef ZHLT_NETVIS

// =====================================================================================
//  SortPortals
//      Fixes the order portals are flowed in: fewest mightsee first, ties by index, which
//      is the order the old GetNextPortal scan picked them in. Later portals prune with
//      the visbits of earlier ones.
// =====================================================================================
static void     SortPortals()
{
    const int       numportals = g_numportals * 2;
    int             i;

    g_portalorder = (portal_t**)malloc(numportals * sizeof(portal_t*));
    hlassume(g_portalorder != NULL, assume_NoMemory);
    for (i = 0; i < numportals; i++)
    {
        g_portalorder[i] = &g_portals[i];
    }
    std::stable_sort(g_portalorder, g_portalorder + numportals,
        [](const portal_t* a, const portal_t* b) { return a->nummightsee < b->nummightsee; });
    for (i = 0; i < numportals; i++)
    {
        g_portalorder[i]->rank = i;
    }

    g_portaldone = new std::atomic<bool>[numportals];
    for (i = 0; i < numportals; i++)
    {
        g_portaldone[i].store(false, std::memory_order_relaxed);
    }
}

// AJM: MVD
// =====================================================================================
//  SaveVisData
// =====================================================================================
void		SaveVisData(const char *filename)
{
	int i;
	FILE *fp = fopen(filename, "wb");

	if(!fp)
		return;

	SafeWrite(fp, g_dvisdata, (vismap_p - g_dvisdata));

	// BUG BUG BUG!
	// Leaf offsets need to be saved too!!!!
	for(i = 0; i < g_numleafs; i++)
	{
		SafeWrite(fp, &g_dleafs[i].visofs, sizeof(int));
	}

	fclose(fp);
}




// AJM UNDONE HLVIS_MAXDIST THIS!!!!!!!!!!!!!

// AJM: MVD modified
// =====================================================================================
//  CalcVis
// =====================================================================================
static void     CalcVis()
{
    unsigned        i;
	char visdatafile[_MAX_PATH];

	safe_snprintf(visdatafile, _MAX_PATH, "%s.vdt", g_Mapname);

	// Remove this file
	unlink(visdatafile);

/*    if(g_postcompile)
	{
		if(!g_maxdistance)
		{
			Error("Must use -maxdistance parameter with -postcompile");
		}

		// Decompress everything so we can edit it
		DecompressAll();
		
		NamedRunThreadsOn(g_portalleafs, g_estimate, PostMaxDistVis);

		// Recompress it
		CompressAll();
	}
	else
	{*/
//		InitVisBlock();
//		SetupVisBlockLeafs();

        PrepareBasePortalVis();
		NamedRunThreadsOn(g_numportals * 2, g_estimate, BasePortalVis);
        FinishBasePortalVis();

		SortPortals();

//		if(g_numvisblockers)
//			NamedRunThreadsOn(g_numvisblockers, g_estimate, BlockVis);

		// First do a normal VIS, save to file, then redo MaxDistVis

		CalcPortalVis();

        ApplyRoomLinks(); //Seal or open leaf links requested by info_portals

		//
		// assemble the leaf vis lists by oring and compressing the portal lists
		//
		for (i = 0; i < g_portalleafs; i++)
		{
	        LeafFlow(i);
	    }

		Log("average leafs visible: %i\n", totalvis / g_portalleafs);

		if(g_maxdistance)
		{
			totalvis = 0;
			
			Log("saving visdata to %s...\n", visdatafile);
			SaveVisData(visdatafile);

			// We need to reset the uncompressed variable and portal visbits
			free(g_uncompressed);
			g_uncompressed = (byte*)calloc(g_portalleafs, g_bitbytes);

			//Reapply the links, the reset buffer lost them.
			ApplyRoomLinks();

			vismap_p = g_dvisdata;

			// We don't need to run BasePortalVis again			
			NamedRunThreadsOn(g_portalleafs, g_estimate, MaxDistVis);

			// No need to run this - MaxDistVis now writes directly to visbits after the initial VIS
			//CalcPortalVis();
		
			for (i = 0; i < g_portalleafs; i++)
			{
			    LeafFlow(i);
			}


			Log("average maxdistance leafs visible: %i\n", totalvis / g_portalleafs);
		}
//	}
}
#endif //!ZHLT_NETVIS

// ZHLT_NETVIS
//////////////

// =====================================================================================
//  CheckNullToken
// =====================================================================================
static INLINE void FASTCALL CheckNullToken(const char*const token)
{
    if (token == NULL) 
    {
        Error("LoadPortals: Damaged or invalid .prt file\n");
    }
}

// =====================================================================================
//  LoadPortals
// =====================================================================================
static void     LoadPortals(char* portal_image)
{
    int             i, j;
    portal_t*       p;
    leaf_t*         l;
    int             numpoints;
    winding_t*      w;
    int             leafnums[2];
    plane_t         plane;
    const char* const seperators = " ()\r\n\t";
    char*           token;

    token = strtok(portal_image, seperators);
    CheckNullToken(token);
    if (!sscanf(token, "%u", &g_portalleafs))
    {
        Error("LoadPortals: failed to read header: number of leafs");
    }

    token = strtok(NULL, seperators);
    CheckNullToken(token);
    if (!sscanf(token, "%i", &g_numportals))
    {
        Error("LoadPortals: failed to read header: number of portals");
    }
    
    Log("%4i portalleafs\n", g_portalleafs);
    Log("%4i numportals\n", g_numportals);

    g_bitbytes = ((g_portalleafs + 63) & ~63) >> 3;
    g_bitlongs = g_bitbytes / sizeof(long);

    // each file portal is split into two memory portals
    g_portals = (portal_t*)calloc(2 * g_numportals, sizeof(portal_t));
    g_leafs = (leaf_t*)calloc(g_portalleafs, sizeof(leaf_t));
	g_leafinfos = new leafinfo_t[g_portalleafs]();
	g_leafcounts = (int*)calloc(g_portalleafs, sizeof(int));
	g_leafstarts = (int*)calloc(g_portalleafs, sizeof(int));

    originalvismapsize = g_portalleafs * ((g_portalleafs + 7) / 8);

    vismap = vismap_p = g_dvisdata;
    vismap_end = vismap + MAX_MAP_VISIBILITY;

	if (g_portalleafs > MAX_MAP_LEAFS)
	{ // this may cause hlvis to overflow, because numportalleafs can be larger than g_numleafs in some special cases
		Error ("Too many portalleafs (g_portalleafs(%d) > MAX_MAP_LEAFS(%d)).", g_portalleafs, MAX_MAP_LEAFS);
	}
	g_leafcount_all = 0;
	for (i = 0; i < g_portalleafs; i++)
	{
		unsigned rval = 0;
		token = strtok(NULL, seperators);
		CheckNullToken(token);
		rval += sscanf(token, "%i", &g_leafcounts[i]);
		if (rval != 1)
		{
			Error("LoadPortals: read leaf %i failed", i);
		}
		g_leafstarts[i] = g_leafcount_all;
		g_leafcount_all += g_leafcounts[i];
	}
	if (g_leafcount_all != g_dmodels[0].visleafs)
	{
		// The usual way to get here is running VIS a second time: when it finishes it
		// rewrites the .prt in the plain format the editors load, without the leaf
		// counts read above, so the portal lines get parsed as counts.
		Error ("The .prt does not match the .bsp (%d leafs in the .prt, %d in the .bsp). "
			"VIS rewrites the .prt for the editor when it finishes, so it cannot run twice on the same BSP output: run BSP again, then VIS.",
			g_leafcount_all, g_dmodels[0].visleafs);
	}
	for (i = 0; i < g_portalleafs; i++)
	{
		for (j = 0; j < g_overview_count; j++)
		{
			int d = g_overview[j].visleafnum - g_leafstarts[i];
			if (0 <= d && d < g_leafcounts[i])
			{
				if (g_overview[j].reverse)
				{
					g_leafinfos[i].isskyboxpoint = true;
				}
				else
				{
					g_leafinfos[i].isoverviewpoint = true;
				}
			}
		}

        for (j = 0; j < g_room_count; j++)
        {
            int d1 = g_room[j].visleafnum - g_leafstarts[i];

            if (0 <= d1 && d1 < g_leafcounts[i])
            {
                int lastk = -1;

                for (int t = 0; t < (int)g_room[j].target_visleafnums.size(); t++)
                {
                    for (int k = 0; k < g_portalleafs; k++)
                    {
                        int d2 = g_room[j].target_visleafnums[t] - g_leafstarts[k];

                        if (0 <= d2 && d2 < g_leafcounts[k])
                        {
                            if (k != lastk)
                            {
                                roomlink_t link;
                                link.leaf = k;
                                link.neighbor = g_room[j].neighbor;
                                link.target_neighbor = g_room[j].targetneighbor;
                                link.reverse = g_room[j].reverse != 0;
                                link.oneway = g_room[j].oneway != 0;
                                g_leafinfos[i].links.push_back(link);
                                lastk = k;
                            }
                        }
                    }
                }
            }
        }
	}
    for (i = 0, p = g_portals; i < g_numportals; i++)
    {
        unsigned rval = 0;

        token = strtok(NULL, seperators);
        CheckNullToken(token);
        rval += sscanf(token, "%i", &numpoints);
        token = strtok(NULL, seperators);
        CheckNullToken(token);
        rval += sscanf(token, "%i", &leafnums[0]);
        token = strtok(NULL, seperators);
        CheckNullToken(token);
        rval += sscanf(token, "%i", &leafnums[1]);

        if (rval != 3)
        {
            Error("LoadPortals: reading portal %i", i);
        }
        if (numpoints > MAX_POINTS_ON_WINDING)
        {
            Error("LoadPortals: portal %i has too many points", i);
        }
        if (((unsigned)leafnums[0] > g_portalleafs) || ((unsigned)leafnums[1] > g_portalleafs))
        {
            Error("LoadPortals: reading portal %i", i);
        }

        w = p->winding = NewWinding(numpoints);
        w->original = true;
        w->numpoints = numpoints;

        for (j = 0; j < numpoints; j++)
        {
            int             k;
            double          v[3];
            unsigned        rval = 0;

            token = strtok(NULL, seperators);
            CheckNullToken(token);
            rval += sscanf(token, "%lf", &v[0]);
            token = strtok(NULL, seperators);
            CheckNullToken(token);
            rval += sscanf(token, "%lf", &v[1]);
            token = strtok(NULL, seperators);
            CheckNullToken(token);
            rval += sscanf(token, "%lf", &v[2]);

            // scanf into double, then assign to vec_t
            if (rval != 3)
            {
                Error("LoadPortals: reading portal %i", i);
            }
            for (k = 0; k < 3; k++)
            {
                w->points[j][k] = v[k];
            }
        }

        // calc plane
        PlaneFromWinding(w, &plane);

        // create forward portal
        l = &g_leafs[leafnums[0]];
        hlassume(l->numportals < MAX_PORTALS_ON_LEAF, assume_MAX_PORTALS_ON_LEAF);
        l->portals[l->numportals] = p;
        l->numportals++;

        p->winding = w;
        VectorSubtract(vec3_origin, plane.normal, p->plane.normal);
        p->plane.dist = -plane.dist;
        p->leaf = leafnums[1];
        p++;

        // create backwards portal
        l = &g_leafs[leafnums[1]];
        hlassume(l->numportals < MAX_PORTALS_ON_LEAF, assume_MAX_PORTALS_ON_LEAF);
        l->portals[l->numportals] = p;
        l->numportals++;

        p->winding = NewWinding(w->numpoints);
        p->winding->numpoints = w->numpoints;
        for (j = 0; j < w->numpoints; j++)
        {
            VectorCopy(w->points[w->numpoints - 1 - j], p->winding->points[j]);
        }

        p->plane = plane;
        p->leaf = leafnums[0];
        p++;

    }
}

// =====================================================================================
//  LoadPortalsByFilename
// =====================================================================================
static void     LoadPortalsByFilename(const char* const filename)
{
    char* file_image;

    if (!q_exists(filename))
    {
        Error("Portal file '%s' does not exist, cannot vis the map\n", filename);
    }
    LoadFile(filename, &file_image);
    LoadPortals(file_image);
    free(file_image);
}


#if ZHLT_ZONES
// =====================================================================================
//  AssignPortalsToZones
// =====================================================================================
static void     AssignPortalsToZones()
{
    hlassert(g_Zones != NULL);

    UINT32 count = 0;

    portal_t* p;
    UINT32 x;

    UINT32 tmp[20];
    memset(tmp, 0, sizeof(tmp));

    UINT32 numportals = g_numportals * 2;
    for (x=0, p=g_portals; x<numportals; x++, p++)
    {
        BoundingBox bounds;
        winding_t* w = p->winding;
        UINT32 numpoints = w->numpoints;

        UINT32 y;

        for (y=0; y<numpoints; y++)
        {
            bounds.add(w->points[y]);
        }

        p->zone = g_Zones->getZoneFromBounds(bounds);
        tmp[p->zone]++;
        if (p->zone)
        {
            count++;
        }
    }

    for (x=0; x<15; x++)
    {
        Log("Zone %2u : %u\n", x, tmp[x]);
    }
    Log("%u of %u portals were contained in func_vis zones\n", count, numportals);
}
#endif

// =====================================================================================
//  Usage
// =====================================================================================
static void     Usage()
{
    Banner();

    Log("\n-= %s Options =-\n\n", g_Program);
	Log("    -console #      : Set to 0 to turn off the pop-up console (default is 1)\n");
	Log("    -lang file      : localization file\n");
    Log("    -full           : Full vis\n");
    Log("    -fast           : Fast vis\n\n");
    Log("    -nofixprt       : Disables optimization of portal file for import to J.A.C.K. map editor\n\n"); //seedee
#ifndef ZHLT_NETVIS
    Log("    -incremental   : Reuse exact portal visibility on repeated compilations\n");
#endif
#ifdef ZHLT_NETVIS
    Log("    -connect address : Connect to netvis server at address as a client\n");
    Log("    -server          : Run as the netvis server\n");
    Log("    -port #          : Use a non-standard port for netvis\n");
    Log("    -rate #          : Alter the display update rate\n\n");
#endif
    Log("    -texdata #      : Alter maximum texture memory limit (in kb)\n");
    Log("    -lightdata #    : Alter maximum lighting memory limit (in kb)\n"); //lightdata //--vluzacn
    Log("    -chart          : display bsp statitics\n");
    Log("    -low | -high    : run program an altered priority level\n");
    Log("    -nolog          : don't generate the compile logfiles\n");
    Log("    -threads #      : manually specify the number of threads to run\n");
#ifdef SYSTEM_WIN32
    Log("    -estimate       : display estimated time during compile\n");
#endif
#ifdef SYSTEM_POSIX
    Log("    -noestimate     : do not display continuous compile time estimates\n");
#endif
	Log("    -maxdistance #  : Alter the maximum distance for visibility\n");
    Log("    -verbose        : compile with verbose messages\n");
    Log("    -noinfo         : Do not show tool configuration information\n");
    Log("    -dev #          : compile with developer message\n\n");
    Log("    mapfile         : The mapfile to compile\n\n");

#ifdef ZHLT_NETVIS
    Log("\n"
        "In netvis one computer must be the server and all the rest are the clients.\n"
        "The server should be started with      : netvis -server mapname\n"
        "And the clients should be started with : netvis -connect servername\n"
        "\n"
        "The default socket it uses is 21212 and can be changed with -port\n"
        "The default update rate is 60 seconds and can be changed with -rate\n");

#endif

    exit(1);
}

// =====================================================================================
//  Settings
// =====================================================================================
static void     Settings()
{
    char*           tmp;

    if (!g_info)
    {
        return; 
    }

    Log("\n-= Current %s Settings =-\n", g_Program);
    Log("Name               |  Setting  |  Default\n" "-------------------|-----------|-------------------------\n");

    // ZHLT Common Settings
    if (DEFAULT_NUMTHREADS == -1)
    {
        Log("threads             [ %7d ] [  Varies ]\n", g_numthreads);
    }
    else
    {
        Log("threads             [ %7d ] [ %7d ]\n", g_numthreads, DEFAULT_NUMTHREADS);
    }

    Log("verbose             [ %7s ] [ %7s ]\n", g_verbose ? "on" : "off", DEFAULT_VERBOSE ? "on" : "off");
    Log("log                 [ %7s ] [ %7s ]\n", g_log ? "on" : "off", DEFAULT_LOG ? "on" : "off");
    Log("developer           [ %7d ] [ %7d ]\n", g_developer, DEFAULT_DEVELOPER);
    Log("chart               [ %7s ] [ %7s ]\n", g_chart ? "on" : "off", DEFAULT_CHART ? "on" : "off");
    Log("estimate            [ %7s ] [ %7s ]\n", g_estimate ? "on" : "off", DEFAULT_ESTIMATE ? "on" : "off");
    Log("max texture memory  [ %7d ] [ %7d ]\n", g_max_map_miptex, DEFAULT_MAX_MAP_MIPTEX);

    Log("max vis distance    [ %7d ] [ %7d ]\n", g_maxdistance, DEFAULT_MAXDISTANCE_RANGE);
	//Log("max dist only       [ %7s ] [ %7s ]\n", g_postcompile ? "on" : "off", DEFAULT_POST_COMPILE ? "on" : "off");

    switch (g_threadpriority)
    {
    case eThreadPriorityNormal:
    default:
        tmp = "Normal";
        break;
    case eThreadPriorityLow:
        tmp = "Low";
        break;
    case eThreadPriorityHigh:
        tmp = "High";
        break;
    }
    Log("priority            [ %7s ] [ %7s ]\n", tmp, "Normal");
    Log("\n");

    // HLVIS Specific Settings
    Log("fast vis            [ %7s ] [ %7s ]\n", g_fastvis ? "on" : "off", DEFAULT_FASTVIS ? "on" : "off");
    Log("full vis            [ %7s ] [ %7s ]\n", g_fullvis ? "on" : "off", DEFAULT_FULLVIS ? "on" : "off");
    Log("nofixprt            [ %7s ] [ %7s ]\n", g_nofixprt ? "on" : "off", DEFAULT_NOFIXPRT ? "on" : "off");

#ifdef ZHLT_NETVIS
    if (g_vismode == VIS_MODE_SERVER)
    {
        Log("netvis mode         [  Server ]\n");
    }
    else if (g_vismode == VIS_MODE_CLIENT)
    {
        Log("netvis mode         [  Client, connected to %s ]\n", g_server_addr);
    }
    Log("netvis port         [ %7d ] [ %7d ]\n", g_port, DEFAULT_NETVIS_PORT);
    Log("netvis display rate [ %7d ] [ %7d ]\n", g_rate, DEFAULT_NETVIS_RATE);
#endif

    Log("\n\n");
}

int        VisLeafnumForPoint(const vec3_t point)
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
        dist = DotProduct(point, plane->normal) - plane->dist;
        if (dist >= 0.0)
        {
            nodenum = node->children[0];
        }
        else
        {
            nodenum = node->children[1];
        }
    }

    return -nodenum - 2;
}

// =====================================================================================
//  ModelLeafSet
//      Collects the empty visleaf indices touched by the faces of a brush model.
//      origin is the entity origin, brush model vertices are relative to it.
// =====================================================================================
static void ModelLeafSet (const int modelnum, const vec3_t origin, std::vector<int> &leaves)
{
    const dmodel_t* model = &g_dmodels[modelnum];

    for (int f = model->firstface; f < model->firstface + model->numfaces; f++)
    {
        const dface_t* face = &g_dfaces[f];
        const dplane_t* plane = &g_dplanes[face->planenum];
        vec3_t centroid = { 0.0, 0.0, 0.0 };

        if (face->numedges <= 0)
        {
            continue;
        }
        for (int e = 0; e < face->numedges; e++)
        {
            const int edge = g_dsurfedges[face->firstedge + e];
            const int vert = edge >= 0 ? g_dedges[edge].v[0] : g_dedges[-edge].v[1];
            vec3_t point;
            VectorAdd (g_dvertexes[vert].point, origin, point);

            for (int side = -1; side <= 1; side += 2)
            {
                vec3_t sample;
                VectorMA (point, side * 2.0, plane->normal, sample); //Sample both sides to leave solid leafs
                int leafnum = VisLeafnumForPoint (sample);

                if (leafnum >= 0 && leafnum + 1 < g_numleafs && g_dleafs[leafnum + 1].contents != CONTENTS_SOLID)
                {
                    leaves.push_back (leafnum);
                }
            }
            VectorAdd (centroid, point, centroid);
        }
        VectorScale (centroid, 1.0 / face->numedges, centroid);

        for (int side = -1; side <= 1; side += 2)
        {
            vec3_t sample;
            VectorMA (centroid, side * 2.0, plane->normal, sample);
            int leafnum = VisLeafnumForPoint (sample);

            if (leafnum >= 0 && leafnum + 1 < g_numleafs && g_dleafs[leafnum + 1].contents != CONTENTS_SOLID)
            {
                leaves.push_back (leafnum);
            }
        }
    }
}

// =====================================================================================
//  BoxLeafnums_r
//      Counts empty dleafs a bounding box overlaps
// =====================================================================================
static void BoxLeafnums_r (const int nodenum, const vec3_t mins, const vec3_t maxs, int &leafcount)
{
    if (nodenum < 0)
    {
        const dleaf_t* leaf = &g_dleafs[-nodenum - 1];

        if (leaf->contents != CONTENTS_SOLID)
        {
            leafcount++;
        }
        return;
    }
    const dnode_t* node = &g_dnodes[nodenum];
    const dplane_t* plane = &g_dplanes[node->planenum];
    const vec_t mindist = DotProduct (mins, plane->normal) - plane->dist;
    const vec_t maxdist = DotProduct (maxs, plane->normal) - plane->dist;

    if (mindist >= 0.0)
    {
        BoxLeafnums_r (node->children[0], mins, maxs, leafcount);
    }
    else if (maxdist < 0.0)
    {
        BoxLeafnums_r (node->children[1], mins, maxs, leafcount);
    }
    else
    {
        BoxLeafnums_r (node->children[0], mins, maxs, leafcount);
        BoxLeafnums_r (node->children[1], mins, maxs, leafcount);
    }
}

// =====================================================================================
//  FixPrt
//      Imports portal file to vector, erases vis cache lines, overwrites portal file
// =====================================================================================
void FixPrt(const char* portalfile)
{
    Log("\nReading portal file '%s'\n", portalfile);

    std::vector<std::string> prtVector;
    std::ifstream inputFileStream{ portalfile }; //Import from .prt file

    int portalFileLines;
    int optimizedPortalFileLines;

    if (!inputFileStream) //If import fails
    {
        Log("Failed reading portal file '%s', skipping optimization for J.A.C.K. map editor\n", portalfile);
        return;
    }

    std::string strInput;

    while (std::getline(inputFileStream, strInput)) //While there are still lines to read
    {
        if (strInput.size() > 0) //If line is not empty add to vector
            prtVector.push_back(strInput);
    }
    inputFileStream.close();

    portalFileLines = prtVector.size(); //Count lines before optimization

    auto itPortalCoords = std::find_if(
        prtVector.begin(),
        prtVector.end(),
        [](const std::string& s)
        {
            return s.find('(') != std::string::npos; //Point iterator to the first string that contains portal coordinates, which has a bracket
        });

    bool skipFix = false;

    if (prtVector[1] == "0") //If portal count on line 2 is 0
    {
        Log("Number of portals in file is 0\n");
        skipFix = true;
    }
    if (itPortalCoords == prtVector.end()) //If it didn't find any line containing an opening bracket (the portal coordinates)
    {
        Log("No portal coordinates detected in file\n");
        skipFix = true;
    }
    if (itPortalCoords == prtVector.begin()) //If the first line contains an opening bracket (possible portal coordinates)
    {
        Log("Unexpected possible portal coordinates at line 1\n");
        skipFix = true;
    }
    if (skipFix)
    {
        Log("Skipping optimization for J.A.C.K. map editor\n");
        return;
    }
    prtVector.erase( //Deletes from string 3 until string before portal coordinates
        prtVector.begin() + 2,
        itPortalCoords);

    optimizedPortalFileLines = prtVector.size(); //Count lines after optimization

    Log("Reduced %i lines to %i\n", portalFileLines, optimizedPortalFileLines);

    //Print contents of vector
    /*
    for (std::string& line : prtVector)
        Log("%s\n", line.c_str());
    */

    std::ofstream outputFileStream; //Output to .prt file

    outputFileStream.open(portalfile);

    if (outputFileStream.is_open())
    {
        for (int i = 0; i < prtVector.size(); ++i)
        {
            outputFileStream << prtVector[i] << "\n"; //Print each string as a new line
        }
        outputFileStream.close();

        Log("Optimization for J.A.C.K. map editor successful, writing portal file '%s'\n", portalfile);
    }
    else //If open fails
    {
        Log("Failed writing portal file '%s', skipping optimization for J.A.C.K. map editor\n", portalfile);
        return;
    }

    return;
}
#ifndef ZHLT_NETVIS
namespace
{
constexpr uint64_t vis_hash_seed = UINT64_C(14695981039346656037);

void HashVisBytes(uint64_t& hash, const void* input, size_t size)
{
    const auto* p = static_cast<const byte*>(input);
    while (size--)
        hash = (hash ^ *p++) * UINT64_C(1099511628211);
}

bool HashVisFile(uint64_t& hash, const char* path)
{
    FILE* file = fopen(path, "rb");
    if (!file)
        return false;
    byte data[32768];
    size_t size = 0;
    size_t n;
    while ((n = fread(data, 1, sizeof data, file)) > 0)
    {
        HashVisBytes(hash, data, n);
        size += n;
    }
    const bool ok = !ferror(file);
    fclose(file);
    HashVisBytes(hash, &size, sizeof size);
    return ok;
}

bool RestoreVis(const std::string& path, uint64_t key)
{
    FILE* file = fopen(path.c_str(), "rb");
    if (!file)
        return false;
    uint64_t header[4];
    bool ok = fread(header, sizeof header, 1, file) == 1 && header[0] == key &&
        header[1] == static_cast<uint64_t>(g_numleafs) &&
        header[2] > 0 && header[2] <= MAX_MAP_VISIBILITY;
    std::vector<int32_t> offsets;
    std::vector<byte> data;
    if (ok)
    {
        offsets.resize(g_numleafs);
        data.resize(static_cast<size_t>(header[2]));
        ok = fread(offsets.data(), sizeof offsets[0], offsets.size(), file) == offsets.size() &&
            fread(data.data(), 1, data.size(), file) == data.size() && fgetc(file) == EOF && !ferror(file);
    }
    fclose(file);
    if (!ok)
        return false;
    uint64_t checksum = vis_hash_seed;
    HashVisBytes(checksum, offsets.data(), offsets.size() * sizeof offsets[0]);
    HashVisBytes(checksum, data.data(), data.size());
    if (checksum != header[3] || std::any_of(offsets.begin(), offsets.end(), [&](int32_t offset) {
        return offset < -1 || (offset >= 0 && static_cast<size_t>(offset) >= data.size());
    }))
        return false;
    for (int leaf = 0; leaf < g_numleafs; ++leaf)
        g_dleafs[leaf].visofs = offsets[leaf];
    memcpy(vismap, data.data(), data.size());
    vismap_p = vismap + data.size();
    Log("VIS cache: reused portal visibility (%zu bytes)\n", data.size());
    return true;
}

void SaveVisCache(const std::string& path, uint64_t key)
{
    if (g_visdatasize <= 0)
        return;
    const std::filesystem::path destination(path);
    const auto dir = destination.has_parent_path() ? destination.parent_path() : std::filesystem::path(".");
    std::error_code ec;
    const auto disk = std::filesystem::space(dir, ec);
    // VIS may be followed by RAD, which still needs space for its BSP and
    // working files. Treat the cache update as optional.
    if (ec || disk.available < (UINT64_C(160) << 20) +
        static_cast<uint64_t>(g_visdatasize) + g_numleafs * sizeof(int32_t) + 32)
        return;
#ifdef SYSTEM_WIN32
    const auto pid = GetCurrentProcessId();
#else
    const auto pid = getpid();
#endif
    const std::string temp = path + "." + std::to_string(pid) + ".tmp";
    FILE* file = fopen(temp.c_str(), "wbx");
    if (!file)
        return;
    std::vector<int32_t> offsets(g_numleafs);
    for (int leaf = 0; leaf < g_numleafs; ++leaf)
        offsets[leaf] = g_dleafs[leaf].visofs;
    uint64_t checksum = vis_hash_seed;
    HashVisBytes(checksum, offsets.data(), offsets.size() * sizeof offsets[0]);
    HashVisBytes(checksum, g_dvisdata, g_visdatasize);
    const uint64_t header[] = {key, static_cast<uint64_t>(g_numleafs),
        static_cast<uint64_t>(g_visdatasize), checksum};
    bool ok = fwrite(header, sizeof header, 1, file) == 1 &&
        fwrite(offsets.data(), sizeof offsets[0], offsets.size(), file) == offsets.size() &&
        fwrite(g_dvisdata, 1, g_visdatasize, file) == static_cast<size_t>(g_visdatasize);
    ok = (fclose(file) == 0) && ok;
    if (ok)
    {
#ifdef SYSTEM_WIN32
        ok = MoveFileExA(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
        ok = rename(temp.c_str(), path.c_str()) == 0;
#endif
    }
    if (!ok)
        std::remove(temp.c_str());
}
}
#endif

// =====================================================================================
//  main
// =====================================================================================
int             main(const int argc, char** argv)
{
    char            portalfile[_MAX_PATH];
    char            source[_MAX_PATH];
    int             i;
    double          start, end;
    const char*     mapname_from_arg = NULL;

#ifdef ZHLT_NETVIS
    g_Program = "netvis";
#else
    g_Program = "sdHLVIS";
    if (const char* incremental = getenv("SDHLT_INCREMENTAL_GEOMETRY"))
        g_incremental_vis = !strcmp(incremental, "1");
#endif

	int argcold = argc;
	char ** argvold = argv;
	{
		int argc;
		char ** argv;
		ParseParamFile (argcold, argvold, argc, argv);
		{
	if (InitConsole (argc, argv) < 0)
		Usage();
    if (argc == 1)
    {
        Usage();
    }

    for (i = 1; i < argc; i++)
    {
        if (!strcasecmp(argv[i], "-threads"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_numthreads = atoi(argv[++i]);
                if (g_numthreads < 1)
                {
                    Log("Expected value of at least 1 for '-threads'\n");
                    Usage();
                }
            }
            else
            {
                Usage();
            }
        }

		else if (!strcasecmp(argv[i], "-console"))
		{
#ifndef SYSTEM_WIN32
			Warning("The option '-console #' is only valid for Windows.");
#endif
			if (i + 1 < argc)
				++i;
			else
				Usage();
		}
#ifdef SYSTEM_WIN32
        else if (!strcasecmp(argv[i], "-estimate"))
        {
            g_estimate = true;
        }
#endif
#ifdef SYSTEM_POSIX
        else if (!strcasecmp(argv[i], "-noestimate"))
        {
            g_estimate = false;
        }
#endif
#ifdef ZHLT_NETVIS
        else if (!strcasecmp(argv[i], "-server"))
        {
            g_vismode = VIS_MODE_SERVER;
        }
        else if (!strcasecmp(argv[i], "-connect"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_vismode = VIS_MODE_CLIENT;
                g_server_addr = argv[++i];
            }
            else
            {
                Usage();
            }
        }
        else if (!strcasecmp(argv[i], "-port"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_port = atoi(argv[++i]);
            }
            else
            {
                Usage();
            }
        }
        else if (!strcasecmp(argv[i], "-rate"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_rate = atoi(argv[++i]);
            }
            else
            {
                Usage();
            }
            if (g_rate < 5)
            {
                Log("Minimum -rate is 5, setting to 5 seconds\n");
                g_rate = 5;
            }
            if (g_rate > 900)
            {
                Log("Maximum -rate is 900, setting to 900 seconds\n");
                g_rate = 900;
            }
        }
#endif
#ifndef ZHLT_NETVIS
        else if (!strcasecmp(argv[i], "-fast"))
        {
            Log("g_fastvis = true\n");
            g_fastvis = true;
        }
#endif
        else if (!strcasecmp(argv[i], "-full"))
        {
            g_fullvis = true;
        }
        else if (!strcasecmp(argv[i], "-nofixprt"))
        {
            g_nofixprt = true;
        }
#ifndef ZHLT_NETVIS
        else if (!strcasecmp(argv[i], "-incremental"))
        {
            g_incremental_vis = true;
        }
#endif
        else if (!strcasecmp(argv[i], "-dev"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_developer = (developer_level_t)atoi(argv[++i]);
            }
            else
            {
                Usage();
            }
        }
        else if (!strcasecmp(argv[i], "-verbose"))
        {
            g_verbose = true;
        }

        else if (!strcasecmp(argv[i], "-noinfo"))
        {
            g_info = false;
        }
        else if (!strcasecmp(argv[i], "-chart"))
        {
            g_chart = true;
        }
        else if (!strcasecmp(argv[i], "-low"))
        {
            g_threadpriority = eThreadPriorityLow;
        }
        else if (!strcasecmp(argv[i], "-high"))
        {
            g_threadpriority = eThreadPriorityHigh;
        }
        else if (!strcasecmp(argv[i], "-nolog"))
        {
            g_log = false;
        }
        else if (!strcasecmp(argv[i], "-texdata"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                int             x = atoi(argv[++i]) * 1024;

                //if (x > g_max_map_miptex) //--vluzacn
                {
                    g_max_map_miptex = x;
                }
            }
            else
            {
                Usage();
            }
        }
        else if (!strcasecmp(argv[i], "-lightdata")) //lightdata
        {
            if (i + 1 < argc) //--vluzacn
            {
                int             x = atoi(argv[++i]) * 1024;

                //if (x > g_max_map_lightdata) //--vluzacn
                {
                    g_max_map_lightdata = x; //--vluzacn
                }
            }
            else
            {
                Usage();
            }
        }

        
        // AJM: MVD
		else if(!strcasecmp(argv[i], "-maxdistance"))
		{
			if(i + 1 < argc)	//added "1" .--vluzacn
			{
				g_maxdistance = abs(atoi(argv[++i]));
			}
			else
			{
				Usage();
			}
		}
/*		else if(!strcasecmp(argv[i], "-postcompile"))
		{
			g_postcompile = true;
		}*/
		else if (!strcasecmp (argv[i], "-lang"))
		{
			if (i + 1 < argc)
			{
				char tmp[_MAX_PATH];
#ifdef SYSTEM_WIN32
				GetModuleFileName (NULL, tmp, _MAX_PATH);
#else
				safe_strncpy (tmp, argv[0], _MAX_PATH);
#endif
				LoadLangFile (argv[++i], tmp);
			}
			else
			{
				Usage();
			}
		}

        else if (argv[i][0] == '-')
        {
            Log("Unknown option \"%s\"", argv[i]);
            Usage();
        }
        else if (!mapname_from_arg)
        {
            mapname_from_arg = argv[i];
        }
        else
        {
            Log("Unknown option \"%s\"\n", argv[i]);
            Usage();
        }
    }

#ifdef ZHLT_NETVIS
    threads_InitCrit();

    if (g_vismode == VIS_MODE_CLIENT)
    {
        ConnectToServer(g_server_addr, g_port);

        while (!isConnectedToServer())
        {
            NetvisSleep(100);
        }
        Send_VIS_LOGIN();
        while (!g_clientid)
        {
            if (!isConnectedToServer())
            {
                Error("Unexepected disconnect from server(4)\n");
            }
            NetvisSleep(100);
        }

        mapname_from_arg = "proxy";
    }
    else if (g_vismode == VIS_MODE_SERVER)
    {
        StartNetvisSocketServer(g_port);

        if (!mapname_from_arg)
        {
            Log("No mapfile specified\n");
            Usage();
        }
    }
    else
    {
        Log("Netvis must be run either as a server (-server)\n" "or as a client (-connect servername)\n\n");
        Usage();
    }

#else

    if (!mapname_from_arg)
    {
        Log("No mapfile specified\n");
        Usage();
    }
#endif

#ifdef ZHLT_NETVIS
    if (g_vismode == VIS_MODE_CLIENT)
    {
        g_log = false;
    }
#endif

    safe_strncpy(g_Mapname, mapname_from_arg, _MAX_PATH);
    FlipSlashes(g_Mapname);
    StripMapExtension(g_Mapname);
    OpenLog(g_clientid);
    atexit(CloseLog);
    ThreadSetDefault();
    ThreadSetPriority(g_threadpriority);
    LogStart(argcold, argvold);
	{
		int			 i;
		Log("Arguments: ");
		for (i = 1; i < argc; i++)
		{
			if (strchr(argv[i], ' '))
			{
				Log("\"%s\" ", argv[i]);
			}
			else
			{
				Log("%s ", argv[i]);
			}
		}
		Log("\n");
	}

#ifdef ZHLT_NETVIS
    if (g_vismode == VIS_MODE_CLIENT)
    {
        Log("ZHLT NETVIS Client #%d\n", g_clientid);
        g_log = false;
    }
    else
    {
        Log("ZHLT NETVIS Server\n");
    }
#endif

    CheckForErrorLog();
	
#ifdef PLATFORM_CAN_CALC_EXTENT
	hlassume (CalcFaceExtents_test (), assume_first);
#endif
    dtexdata_init();
    atexit(dtexdata_free);
    // END INIT

    // BEGIN VIS
    start = I_FloatTime();

    safe_strncpy(source, g_Mapname, _MAX_PATH);
    safe_strncat(source, ".bsp", _MAX_PATH);
    safe_strncpy(portalfile, g_Mapname, _MAX_PATH);
    safe_strncat(portalfile, ".prt", _MAX_PATH);

#ifdef ZHLT_NETVIS

    if (g_vismode == VIS_MODE_SERVER)
    {
        LoadBSPFile(source);
        LoadPortalsByFilename(portalfile);

        char* bsp_image;
        char* prt_image;

        g_bsp_size = LoadFile(source, &bsp_image);
        g_prt_size = LoadFile(portalfile, &prt_image);

        g_bsp_compressed_size = (g_bsp_size * 1.01) + 12; // Magic numbers come from zlib documentation
        g_prt_compressed_size = (g_prt_size * 1.01) + 12; // Magic numbers come from zlib documentation

        char* bsp_compressed_image = (char*)malloc(g_bsp_compressed_size);
        char* prt_compressed_image = (char*)malloc(g_prt_compressed_size);

        int rval;

        rval = compress2((byte*)bsp_compressed_image, &g_bsp_compressed_size, (byte*)bsp_image, g_bsp_size, 5);
        if (rval != Z_OK)
        {
            Error("zlib Compression error with bsp image\n");
        }

        rval =  compress2((byte*)prt_compressed_image, &g_prt_compressed_size, (byte*)prt_image, g_prt_size, 7);
        if (rval != Z_OK)
        {
            Error("zlib Compression error with prt image\n");
        }

        free(bsp_image);
        free(prt_image);

        g_bsp_image = bsp_compressed_image;
        g_prt_image = prt_compressed_image;
    }
    else if (g_vismode == VIS_MODE_CLIENT)
    {
        Send_VIS_WANT_BSP_DATA();
        while (!g_bsp_downloaded)
        {
            if (!isConnectedToServer())
            {
                Error("Unexepected disconnect from server(5)\n");
            }
            NetvisSleep(100);
        }
        Send_VIS_WANT_PRT_DATA();
        while (!g_prt_downloaded)
        {
            if (!isConnectedToServer())
            {
                Error("Unexepected disconnect from server(6)\n");
            }
            NetvisSleep(100);
        }
        LoadPortals(g_prt_image);
        free(g_prt_image);
    }

#else // NOT ZHLT_NETVIS

    LoadBSPFile(source);
    ParseEntities();
	{
		int i;
		for (i = 0; i < g_numentities; i++)
		{
            const char* current_entity_classname = ValueForKey (&g_entities[i], "classname");

            const char* entmodel = ValueForKey (&g_entities[i], "model");

            if (entmodel[0] == '*')
            {
                int modelnum = atoi (entmodel + 1);

                if (0 < modelnum && modelnum < g_nummodels)
                {
                    int leafcount = 0;
                    vec3_t entorigin, entmins, entmaxs;
                    GetVectorForKey (&g_entities[i], "origin", entorigin);
                    VectorAdd (g_dmodels[modelnum].mins, entorigin, entmins);
                    VectorAdd (g_dmodels[modelnum].maxs, entorigin, entmaxs);
                    BoxLeafnums_r (0, entmins, entmaxs, leafcount);

                    if (leafcount > MAX_ENT_LEAFS)
                    {
                        Warning("Entity %d (%s) bbox overlaps %d leaves (max %d), engine will use a simpler headnode vis check. Use a custom bounding box or split the entity.", i, current_entity_classname, leafcount, MAX_ENT_LEAFS);
                    }
                }
            }

			if (!strcmp (current_entity_classname, "info_overview_point")
                )
			{
				if (g_overview_count < g_overview_max)
				{
					vec3_t p;
					GetVectorForKey (&g_entities[i], "origin", p);
					VectorCopy (p, g_overview[g_overview_count].origin);
					g_overview[g_overview_count].visleafnum = VisLeafnumForPoint (p);
					g_overview[g_overview_count].reverse = IntForKey (&g_entities[i], "reverse");
					g_overview_count++;
				}
			}

            else if (!strcmp (current_entity_classname, "info_portal"))
            {
                if (g_room_count < g_room_max)
                {
                    vec3_t room_origin;

                    GetVectorForKey (&g_entities[i], "origin", room_origin);
                    g_room[g_room_count].visleafnum = VisLeafnumForPoint (room_origin);
                    int portalneighbor = IntForKey (&g_entities[i], "neighbor");
                    int portaltargetneighbor = IntForKey (&g_entities[i], "targetneighbor");

                    if (portalneighbor < 0 || portalneighbor > MAX_ROOM_NEIGHBOR)
                    {
                        Warning("Entity %d (info_portal) neighbor %d out of range (Min 0, Max %d), clamped to %d.", i, portalneighbor, MAX_ROOM_NEIGHBOR, CLAMP(portalneighbor, 0, MAX_ROOM_NEIGHBOR));
                    }
                    if (portaltargetneighbor < 0 || portaltargetneighbor > MAX_ROOM_NEIGHBOR)
                    {
                        Warning("Entity %d (info_portal) targetneighbor %d out of range (Min 0, Max %d), clamped to %d.", i, portaltargetneighbor, MAX_ROOM_NEIGHBOR, CLAMP(portaltargetneighbor, 0, MAX_ROOM_NEIGHBOR));
                    }
                    g_room[g_room_count].neighbor = CLAMP(portalneighbor, 0, MAX_ROOM_NEIGHBOR);
                    g_room[g_room_count].targetneighbor = CLAMP(portaltargetneighbor, 0, MAX_ROOM_NEIGHBOR);
                    g_room[g_room_count].reverse = IntForKey (&g_entities[i], "reverse");
                    g_room[g_room_count].oneway = IntForKey (&g_entities[i], "oneway");
                    g_room[g_room_count].target_visleafnums.clear();
                    const char* target = ValueForKey (&g_entities[i], "target");

                    if (strlen(target) == 0)
                    {
                        continue;
                    }
                    char targetbuffer[MAX_VAL];
                    safe_snprintf(targetbuffer, sizeof(targetbuffer), "%s", target);
                    char* name = strtok(targetbuffer, ";");

                    while (name != NULL)
                    {
                        while (*name == ' ' || *name == '\t')
                        {
                            name++;
                        }
                        char* nameend = name + strlen (name);

                        while (nameend > name && (nameend[-1] == ' ' || nameend[-1] == '\t'))
                        {
                            nameend--;
                        }
                        *nameend = '\0';
                        if (name[0] != '\0')
                        {
                            bool has_entity = false;

                            // Find the target entity.
                            // Rewalk yes, very sad.
                            for (int j = 0; j < g_numentities; j++)
                            {
                                const char* current_entity_classname_nested = ValueForKey (&g_entities[j], "classname");

                                if (!strcmp (current_entity_classname_nested, "worldspawn"))
                                {
                                    continue;
                                }
                                if (strcmp (ValueForKey (&g_entities[j], "targetname"), name))
                                {
                                    continue;
                                }
                                has_entity = true;
                                const char* targetmodel = ValueForKey (&g_entities[j], "model");
                                vec3_t room_target_origin;

                                GetVectorForKey (&g_entities[j], "origin", room_target_origin);

                                if (targetmodel[0] == '*')
                                {
                                    int modelnum = atoi (targetmodel + 1); //Contribute every leaf brush ent faces touch

                                    if (0 < modelnum && modelnum < g_nummodels)
                                    {
                                        ModelLeafSet (modelnum, room_target_origin, g_room[g_room_count].target_visleafnums);
                                    }
                                    else
                                    {
                                        Warning("Entity %d (info_portal) target '%s' has an invalid brush model.", i, name);
                                    }
                                }
                                else
                                {
                                    g_room[g_room_count].target_visleafnums.push_back (VisLeafnumForPoint (room_target_origin));
                                }
                                break; //Duplicated targetnames resolve to a single entity
                            }
                            if (!has_entity)
                            {
                                Warning("Entity %d (info_portal) target '%s' does not have a matching entity.", i, name);
                            }
                        }
                        name = strtok(NULL, ";");
                    }
                    if (g_room[g_room_count].target_visleafnums.empty())
                    {
                        continue;
                    }
                    //A brush entity contributes many leafs, keep the set unique
                    std::sort (g_room[g_room_count].target_visleafnums.begin(), g_room[g_room_count].target_visleafnums.end());
                    g_room[g_room_count].target_visleafnums.erase (std::unique (g_room[g_room_count].target_visleafnums.begin(), g_room[g_room_count].target_visleafnums.end()), g_room[g_room_count].target_visleafnums.end());
                    g_room_count++;
                }
            }
		}
	}
    LoadPortalsByFilename(portalfile);

#   if ZHLT_ZONES
        g_Zones = MakeZones();
        AssignPortalsToZones();
#   endif

#endif

    Settings();
#ifndef ZHLT_NETVIS
    const std::string cache_path = std::string(source) + ".viscache";
    uint64_t cache_key = vis_hash_seed;
    static constexpr char schema[] = "resdhlt-vis1:" SDHLT_VERSIONSTRING ":" __DATE__;
    HashVisBytes(cache_key, schema, sizeof schema);
    for (int i = 1; i < argc; ++i)
        HashVisBytes(cache_key, argv[i], strlen(argv[i]) + 1);
    const bool use_cache = g_incremental_vis && !g_maxdistance && !g_verbose &&
        g_numportals >= 96 && HashVisFile(cache_key, source) && HashVisFile(cache_key, portalfile);
    const bool cached = use_cache && RestoreVis(cache_path, cache_key);
    if (cached)
    {
        char visdatafile[_MAX_PATH];
        safe_snprintf(visdatafile, _MAX_PATH, "%s.vdt", g_Mapname);
        unlink(visdatafile);
    }
    else
#endif
    {
        g_uncompressed = (byte*)calloc(g_portalleafs, g_bitbytes);
        PrepareLeafFlow();
        CalcVis();
    }

#ifdef ZHLT_NETVIS

    if (g_vismode == VIS_MODE_SERVER)
    {
        g_visdatasize = vismap_p - g_dvisdata;
        Log("g_visdatasize:%i  compressed from %i\n", g_visdatasize, originalvismapsize);

        if (g_chart)
        {
            PrintBSPFileSizes();
        }

        WriteBSPFile(source);

        end = I_FloatTime();
        LogTimeElapsed(end - start);

        free(g_uncompressed);
        // END VIS

#ifndef SYSTEM_WIN32
        // Talk about cheese . . .
        StopNetvisSocketServer();
#endif

    }
    else if (g_vismode == VIS_MODE_CLIENT)
    {

#ifndef SYSTEM_WIN32
        // Dont ask  . . 
        DisconnectFromServer();
#endif

        end = I_FloatTime();
        LogTimeElapsed(end - start);

        free(g_uncompressed);
        // END VIS
    }
    threads_UninitCrit();

#else // NOT ZHLT_NETVIS

    g_visdatasize = vismap_p - g_dvisdata;
    Log("g_visdatasize:%i  compressed from %i\n", g_visdatasize, originalvismapsize);

    if (!g_nofixprt) //seedee
    {
        FixPrt(portalfile);
    }

    if (g_chart)
    {
        PrintBSPFileSizes();
    }

    WriteBSPFile(source);

    if (use_cache && !cached)
        SaveVisCache(cache_path, cache_key);

    end = I_FloatTime();
    LogTimeElapsed(end - start);

    free(g_uncompressed);
    // END VIS

#endif // ZHLT_NETVIS
		}
	}

    return 0;
}
