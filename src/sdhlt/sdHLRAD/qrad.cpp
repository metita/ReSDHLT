/*
 
    R A D I O S I T Y    -aka-    R A D 

    Code based on original code from Valve Software, 
    Modified by Sean "Zoner" Cavanaugh (seanc@gearboxsoftware.com) with permission.
    Modified by Tony "Merl" Moore (merlinis@bigpond.net.au) [AJM]
	Modified by amckern (amckern@yahoo.com)
	Modified by vluzacn (vluzacn@163.com)
	Modified by seedee (cdaniel9000@gmail.com)

*/

#ifdef SYSTEM_WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <vector>
#include <string>
#include <cmath>
#include <cstdint>
#include <algorithm>
#ifdef __AVX2__
#include <immintrin.h>
#endif

#include "qrad.h"
#include "profiling.h"
#include "raybench.h"
#include "gpu_gather.h"
#ifdef SDHLT_GPU
#include "gpu/gpu.h"
#endif


/*
 * NOTES
 * -----
 * every surface must be divided into at least two g_patches each axis
 */

bool            g_pre25update = DEFAULT_PRE25UPDATE;
bool			g_fastmode = DEFAULT_FASTMODE;
bool g_studioshadow = DEFAULT_STUDIOSHADOW;
bool g_studioshadowall = DEFAULT_STUDIOSHADOWALL;
bool g_studiolightspot = DEFAULT_STUDIOLIGHTSPOT;

typedef enum
{
    eMethodVismatrix,
    eMethodSparseVismatrix,
    eMethodNoVismatrix
}
eVisMethods;

eVisMethods		g_method = DEFAULT_METHOD;
bool			g_method_auto = false;                     // -vismatrix auto
#define VISMATRIX_AUTO_MAX_BYTES (512.0 * 1024.0 * 1024.0)
#define GPU_SPARSE_MIN_PATCHES 32768           // -vismatrix auto with -gpu: sparse from here on

int RadVisMatrixMethodId()
{
    return (int)g_method;
}

vec_t           g_fade = DEFAULT_FADE;

patch_t*        g_face_patches[MAX_MAP_FACES];
entity_t*       g_face_entity[MAX_MAP_FACES];
eModelLightmodes g_face_lightmode[MAX_MAP_FACES];
patch_t*		g_patches;
entity_t*		g_face_texlights[MAX_MAP_FACES];
unsigned        g_num_patches;

static vec3_t   (*emitlight)[MAXLIGHTMAPS]; //LRC
static vec3_t   (*addlight)[MAXLIGHTMAPS]; //LRC
static unsigned char (*newstyles)[MAXLIGHTMAPS];

// What GatherLight reads from an emitting patch, flattened once per bounce.
// patch_t is several hundred bytes and emitlight is a separate array, so the
// loop over the transfers paid two cache misses per transfer and re-derived
// the destination style of every light each time. Here each light the patch
// emits is one entry with its destination style already resolved, in the order
// the original loops visit them: directlight first, then the bounced light.
struct bounce_emitter_t
{
	vec3_t			reflectivity;
	unsigned char	count;
	unsigned char	firsttotal;							// entries from here on are bounced light
	unsigned char	style[2 * MAXLIGHTMAPS];			// 255: dropped by bouncestyle, never added
	vec3_t			light[2 * MAXLIGHTMAPS];
};
static bounce_emitter_t* g_bounce_emitters;

static void		PrepareBounceEmitters ()
{
	for (unsigned i = 0; i < g_num_patches; i++)
	{
		const patch_t *patch = &g_patches[i];
		bounce_emitter_t *e = &g_bounce_emitters[i];
		unsigned n = 0;
		VectorCopy (patch->bouncereflectivity, e->reflectivity);
		for (unsigned s = 0; s < MAXLIGHTMAPS && patch->directstyle[s] != 255; s++)
		{
			int addstyle = patch->directstyle[s];
			if (patch->bouncestyle != -1)
			{
				if (addstyle != 0 && addstyle != patch->bouncestyle)
				{
					continue;
				}
				addstyle = patch->bouncestyle;
			}
			e->style[n] = (unsigned char)addstyle;
			VectorCopy (patch->directlight[s], e->light[n]);
			n++;
		}
		e->firsttotal = (unsigned char)n;
		for (unsigned s = 0; s < MAXLIGHTMAPS && patch->totalstyle[s] != 255; s++)
		{
			int addstyle = patch->totalstyle[s];
			if (patch->bouncestyle != -1)
			{
				// kept so a non finite value is still reported
				addstyle = (addstyle != 0 && addstyle != patch->bouncestyle)? 255: patch->bouncestyle;
			}
			e->style[n] = (unsigned char)addstyle;
			VectorCopy (emitlight[i][s], e->light[n]);
			n++;
		}
		e->count = (unsigned char)n;
	}
}

vec3_t          g_face_offset[MAX_MAP_FACES];              // for rotating bmodels

vec_t           g_direct_scale = DEFAULT_DLIGHT_SCALE;

unsigned        g_numbounce = DEFAULT_BOUNCE;              // 3; /* Originally this was 8 */

static bool     g_dumppatches = DEFAULT_DUMPPATCHES;

vec3_t          g_ambient = { DEFAULT_AMBIENT_RED, DEFAULT_AMBIENT_GREEN, DEFAULT_AMBIENT_BLUE };
vec_t			g_limitthreshold = DEFAULT_LIMITTHRESHOLD;
bool			g_drawoverload = false;

float           g_lightscale = DEFAULT_LIGHTSCALE;
float           g_dlight_threshold = DEFAULT_DLIGHT_THRESHOLD;  // was DIRECT_LIGHT constant

char            g_source[_MAX_PATH] = "";

char            g_vismatfile[_MAX_PATH] = "";
bool            g_incremental = DEFAULT_INCREMENTAL;
float           g_indirect_sun = DEFAULT_INDIRECT_SUN;
bool            g_extra = DEFAULT_EXTRA;
float           g_extraadapt = 0.0f;
bool            g_texscale = DEFAULT_TEXSCALE;

float           g_smoothing_threshold;
float           g_smoothing_value = DEFAULT_SMOOTHING_VALUE;
float			g_smoothing_threshold_2;
float			g_smoothing_value_2 = DEFAULT_SMOOTHING2_VALUE;

bool            g_circus = DEFAULT_CIRCUS;
bool            g_allow_opaques = DEFAULT_ALLOW_OPAQUES;
bool			g_allow_spread = DEFAULT_ALLOW_SPREAD;

// --------------------------------------------------------------------------
// Changes by Adam Foster - afoster@compsoc.man.ac.uk
vec3_t		g_colour_qgamma = { DEFAULT_COLOUR_GAMMA_RED, DEFAULT_COLOUR_GAMMA_GREEN, DEFAULT_COLOUR_GAMMA_BLUE };
vec3_t		g_colour_lightscale = { DEFAULT_COLOUR_LIGHTSCALE_RED, DEFAULT_COLOUR_LIGHTSCALE_GREEN, DEFAULT_COLOUR_LIGHTSCALE_BLUE };
vec3_t		g_colour_jitter_hack = { DEFAULT_COLOUR_JITTER_HACK_RED, DEFAULT_COLOUR_JITTER_HACK_GREEN, DEFAULT_COLOUR_JITTER_HACK_BLUE };
vec3_t		g_jitter_hack = { DEFAULT_JITTER_HACK_RED, DEFAULT_JITTER_HACK_GREEN, DEFAULT_JITTER_HACK_BLUE };
// --------------------------------------------------------------------------

bool		g_customshadow_with_bouncelight = DEFAULT_CUSTOMSHADOW_WITH_BOUNCELIGHT;
bool		g_rgb_transfers = DEFAULT_RGB_TRANSFERS;

float		g_transtotal_hack = DEFAULT_TRANSTOTAL_HACK;
unsigned char g_minlight = DEFAULT_MINLIGHT;
float_type g_transfer_compress_type = DEFAULT_TRANSFER_COMPRESS_TYPE;
vector_type g_rgbtransfer_compress_type = DEFAULT_RGBTRANSFER_COMPRESS_TYPE;
bool g_softsky = DEFAULT_SOFTSKY;
int  g_skylevel = DEFAULT_SKYLEVEL;
int g_blockopaque = DEFAULT_BLOCKOPAQUE;
bool g_notextures = DEFAULT_NOTEXTURES;
vec_t g_texreflectgamma = DEFAULT_TEXREFLECTGAMMA;
vec_t g_texreflectscale = DEFAULT_TEXREFLECTSCALE;
bool g_bleedfix = DEFAULT_BLEEDFIX;
bool g_drawpatch = false;
bool g_noallocblockcheck = false;
bool g_drawsample = false;
vec3_t g_drawsample_origin = {0,0,0};
vec_t g_drawsample_radius = 0;
bool g_drawedge = false;
bool g_drawlerp = false;
bool g_drawnudge = false;

// Cosine of smoothing angle(in radians)
float           g_coring = DEFAULT_CORING;                 // Light threshold to force to blackness(minimizes lightmaps)
bool            g_chart = DEFAULT_CHART;
bool            g_estimate = DEFAULT_ESTIMATE;
bool            g_info = DEFAULT_INFO;


// Patch creation and subdivision criteria
bool            g_subdivide = DEFAULT_SUBDIVIDE;
vec_t           g_chop = DEFAULT_CHOP;
vec_t           g_texchop = DEFAULT_TEXCHOP;

// Opaque faces
opaqueList_t*   g_opaque_face_list = NULL;
unsigned        g_opaque_face_count = 0;
unsigned        g_max_opaque_face_count = 0;               // Current array maximum (used for reallocs)
bool*           g_face_occludes_ao = NULL;

// Ambient occlusion
bool            g_ao_enable = DEFAULT_AO_ENABLE;
vec_t           g_ao_scale = DEFAULT_AO_SCALE;
vec_t           g_ao_opacity = DEFAULT_AO_OPACITY;
vec_t           g_ao_gain = DEFAULT_AO_GAIN;
vec3_t          g_ao_color = { DEFAULT_AO_COLOR_RED, DEFAULT_AO_COLOR_GREEN, DEFAULT_AO_COLOR_BLUE };
vec3_t          g_ao_color_linear = { DEFAULT_AO_COLOR_RED, DEFAULT_AO_COLOR_GREEN, DEFAULT_AO_COLOR_BLUE };
int             g_ao_level = DEFAULT_AO_LEVEL;
vec_t           g_ao_minweight = DEFAULT_AO_MINWEIGHT;
bool            g_ao_all = false;
bool*           g_face_ao_skip = NULL;
vec_t           g_lightskip = DEFAULT_LIGHTSKIP;
int             g_pcf = DEFAULT_PCF;
vec_t           g_blurclamp_strength = DEFAULT_BLURCLAMP_STRENGTH;
vec_t			g_corings[ALLSTYLES];
vec3_t*			g_translucenttextures = NULL;
vec_t			g_translucentdepth = DEFAULT_TRANSLUCENTDEPTH;
vec_t			g_blur = DEFAULT_BLUR;
bool			g_noemitterrange = DEFAULT_NOEMITTERRANGE;
vec_t			g_texlightgap = DEFAULT_TEXLIGHTGAP;

// Misc
int             leafparents[MAX_MAP_LEAFS];
int             nodeparents[MAX_MAP_NODES];
int				stylewarningcount = 0;
int				stylewarningnext = 1;
vec_t g_maxdiscardedlight = 0;
vec3_t g_maxdiscardedpos = {0, 0, 0};

// ParseEntities() deliberately runs after the command line because the BSP has
// to be loaded first.  info_compile_parameters used to overwrite values the
// user explicitly supplied on the command line as a side effect.  Keep the
// small set of overlapping options here and re-apply only the explicit ones
// after entities have been parsed.  This also gives compound switches a single
// order-independent resolution point.
struct rad_cli_overrides_t
{
    bool extra;
    bool bounce;
    bool pre25;
    bool limiter;
    bool lightdata;
    bool verbose;
    bool estimate;
    bool priority;
    bool ambient;
    bool smooth;
    bool dscale;
    bool chop;
    bool texchop;
    bool vismatrix;
    bool circus;
    bool customshadowwithbounce;
    bool rgbtransfers;

    unsigned bounce_value;
    vec_t limiter_value;
    int lightdata_value;
    bool verbose_value;
    bool estimate_value;
    q_threadpriority priority_value;
    vec3_t ambient_value;
    vec_t smooth_value;
    vec_t dscale_value;
    vec_t chop_value;
    vec_t texchop_value;
    eVisMethods vismatrix_value;
};

static rad_cli_overrides_t g_cli_overrides = {};

static void CaptureCliOverrides()
{
    g_cli_overrides.bounce_value = g_numbounce;
    g_cli_overrides.limiter_value = g_limitthreshold;
    g_cli_overrides.lightdata_value = g_max_map_lightdata;
    g_cli_overrides.verbose_value = g_verbose;
    g_cli_overrides.estimate_value = g_estimate;
    g_cli_overrides.priority_value = g_threadpriority;
    VectorCopy(g_ambient, g_cli_overrides.ambient_value);
    g_cli_overrides.smooth_value = g_smoothing_value;
    g_cli_overrides.dscale_value = g_direct_scale;
    g_cli_overrides.chop_value = g_chop;
    g_cli_overrides.texchop_value = g_texchop;
    g_cli_overrides.vismatrix_value = g_method;
}

static void ApplyCliOverrides()
{
    if (g_cli_overrides.extra)
    {
        g_extra = true;
    }
    if (g_cli_overrides.bounce)
    {
        g_numbounce = g_cli_overrides.bounce_value;
    }
    else if (g_cli_overrides.extra && g_numbounce < 12)
    {
        // -extra's historical default is twelve bounces, but an explicit
        // -bounce always wins regardless of the arguments' order.
        g_numbounce = 12;
    }
    if (g_cli_overrides.pre25)
    {
        g_pre25update = true;
        if (!g_cli_overrides.limiter)
        {
            g_limitthreshold = 188.0;
        }
    }
    if (g_cli_overrides.limiter)
    {
        g_limitthreshold = g_cli_overrides.limiter_value;
    }
    if (g_cli_overrides.lightdata)
        g_max_map_lightdata = g_cli_overrides.lightdata_value;
    if (g_cli_overrides.verbose)
        g_verbose = g_cli_overrides.verbose_value;
    if (g_cli_overrides.estimate)
        g_estimate = g_cli_overrides.estimate_value;
    if (g_cli_overrides.priority)
        g_threadpriority = g_cli_overrides.priority_value;
    if (g_cli_overrides.ambient)
        VectorCopy(g_cli_overrides.ambient_value, g_ambient);
    if (g_cli_overrides.smooth)
        g_smoothing_value = g_cli_overrides.smooth_value;
    if (g_cli_overrides.dscale)
        g_direct_scale = g_cli_overrides.dscale_value;
    if (g_cli_overrides.chop)
        g_chop = g_cli_overrides.chop_value;
    if (g_cli_overrides.texchop)
        g_texchop = g_cli_overrides.texchop_value;
    if (g_cli_overrides.vismatrix)
        g_method = g_cli_overrides.vismatrix_value;
    if (g_cli_overrides.circus)
        g_circus = true;
    if (g_cli_overrides.customshadowwithbounce)
        g_customshadow_with_bouncelight = true;
    if (g_cli_overrides.rgbtransfers)
        g_rgb_transfers = true;

    g_smoothing_threshold = (float)cos(g_smoothing_value * (Q_PI / 180.0));
}

// =====================================================================================
//  GetParamsFromEnt
//      this function is called from parseentity when it encounters the 
//      info_compile_parameters entity. each tool should have its own version of this
//      to handle its own specific settings.
// =====================================================================================
void            GetParamsFromEnt(entity_t* mapent)
{
    int     iTmp;
    float   flTmp;
    char    szTmp[256]; //lightdata
    const char* pszTmp;

    Log("\nCompile Settings detected from info_compile_parameters entity\n");

    // lightdata(string) : "Lighting Data Memory" : "8192"
    iTmp = IntForKey(mapent, "lightdata") * 1024; //lightdata
    if (iTmp > g_max_map_lightdata) //--vluzacn
    {
        g_max_map_lightdata = iTmp;
        sprintf_s(szTmp, "%i", g_max_map_lightdata);
        Log("%30s [ %-9s ]\n", "Lighting Data Memory", szTmp);
    }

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

    // bounce(integer) : "Number of radiosity bounces" : 0 
    iTmp = IntForKey(mapent, "bounce");
    if (iTmp)
    {
        g_numbounce = abs(iTmp);
        Log("%30s [ %-9s ]\n", "Number of radiosity bounces", ValueForKey(mapent, "bounce"));
    }
    
    iTmp = IntForKey(mapent, "customshadowwithbounce");
    if (iTmp)
    {  
    	g_customshadow_with_bouncelight = true;
    	Log("%30s [ %-9s ]\n", "Custom Shadow with Bounce Light", ValueForKey(mapent, "customshadowwithbounce"));
    }
    iTmp = IntForKey(mapent, "rgbtransfers");
    if (iTmp)
    {  
    	g_rgb_transfers = true;
    	Log("%30s [ %-9s ]\n", "RGB Transfers", ValueForKey(mapent, "rgbtransfers"));
    }

    // ambient(string) : "Ambient world light (0.0 to 1.0, R G B)" : "0 0 0" 
    //vec3_t          g_ambient = { DEFAULT_AMBIENT_RED, DEFAULT_AMBIENT_GREEN, DEFAULT_AMBIENT_BLUE };
    pszTmp = ValueForKey(mapent, "ambient");
    if (pszTmp)
    {
        float red = 0, green = 0, blue = 0;
        if (sscanf(pszTmp, "%f %f %f", &red, &green, &blue) == 3)
        {
            if (red < 0 || red > 1 || green < 0 || green > 1 || blue < 0 || blue > 1)
            {
                Error("info_compile_parameters: Ambient World Light (ambient) all 3 values must be within the range of 0.0 to 1.0\n"
                      "Parsed values:\n"
                      "    red [ %1.3f ] %s\n"
                      "  green [ %1.3f ] %s\n"
                      "   blue [ %1.3f ] %s\n"
                      , red,    (red   < 0 || red   > 1) ? "OUT OF RANGE" : ""
                      , green,  (green < 0 || green > 1) ? "OUT OF RANGE" : ""
                      , blue,   (blue  < 0 || blue  > 1) ? "OUT OF RANGE" : "" );
            }

            if (red == 0 && green == 0 && blue == 0)
            {} // dont bother setting null values
            else
            {
                g_ambient[0] = red * 128;
                g_ambient[1] = green * 128;
                g_ambient[2] = blue * 128;
                Log("%30s [ %1.3f %1.3f %1.3f ]\n", "Ambient world light (R G B)", red, green, blue);
            }
        }
        else
        {
            Error("info_compile_parameters: Ambient World Light (ambient) has unrecognised value\n"
                  "This keyvalue accepts 3 numeric values from 0.000 to 1.000, use \"0 0 0\" if in doubt");
        }
    }

    // smooth(integer) : "Smoothing threshold (in degrees)" : 0 
    flTmp = FloatForKey(mapent, "smooth");
    if (flTmp)
    {
        g_smoothing_value = flTmp;
		g_smoothing_threshold = (float)cos(g_smoothing_value * (Q_PI / 180.0));
        Log("%30s [ %-9s ]\n", "Smoothing threshold", ValueForKey(mapent, "smooth"));
    }

    // dscale(integer) : "Direct Lighting Scale" : 1 
    flTmp = FloatForKey(mapent, "dscale");
    if (flTmp)
    {
        g_direct_scale = flTmp;
        Log("%30s [ %-9s ]\n", "Direct Lighting Scale", ValueForKey(mapent, "dscale"));
    }

    // chop(integer) : "Chop Size" : 64 
    iTmp = IntForKey(mapent, "chop");
    if (iTmp)
    {
        g_chop = iTmp;
        Log("%30s [ %-9s ]\n", "Chop Size", ValueForKey(mapent, "chop"));
    }

    // texchop(integer) : "Texture Light Chop Size" : 32 
    flTmp = FloatForKey(mapent, "texchop");
    if (flTmp)
    {
        g_texchop = flTmp;
        Log("%30s [ %-9s ]\n", "Texture Light Chop Size", ValueForKey(mapent, "texchop"));
    }

    /* 
    hlrad(choices) : "HLRAD" : 0 =
    [
        0 : "Off"
        1 : "Normal"
        2 : "Extra"
    ]
    */
    iTmp = IntForKey(mapent, "hlrad");
    if (iTmp == 0)
    {
        Fatal(assume_TOOL_CANCEL, 
            "%s flag was not checked in info_compile_parameters entity, execution of %s cancelled", g_Program, g_Program);
        CheckFatal();  
    }
    else if (iTmp == 1)
    {
        g_extra = false;
    }
    else if (iTmp == 2)
    {
        g_extra = true;
    }
    Log("%30s [ %-9s ]\n", "Extra RAD", g_extra ? "on" : "off");
 
    /*
    sparse(choices) : "Vismatrix Method" : 2 =
    [
        0 : "No Vismatrix"
        1 : "Sparse Vismatrix"
        2 : "Normal"
    ]
    */
    iTmp = IntForKey(mapent, "sparse");
    if (iTmp == 1)
    {
        g_method = eMethodSparseVismatrix;
    }
    else if (iTmp == 0)
    {
        g_method = eMethodNoVismatrix;
    }
    else if (iTmp == 2)
    {
        g_method = eMethodVismatrix;
    }
    Log("%30s [ %-9s ]\n", "Sparse Vismatrix",  g_method == eMethodSparseVismatrix ? "on" : "off");
    Log("%30s [ %-9s ]\n", "NoVismatrix",  g_method == eMethodNoVismatrix ? "on" : "off");

    /*
    circus(choices) : "Circus RAD lighting" : 0 =
    [
        0 : "Off"
        1 : "On"
    ]
    */
    iTmp = IntForKey(mapent, "circus");
    if (iTmp == 0)
    {
        g_circus = false;
    }
    else if (iTmp == 1)
    {
        g_circus = true;
    }

    Log("%30s [ %-9s ]\n", "Circus Lighting Mode", g_circus ? "on" : "off");

    ////////////////////
    Log("\n");
}

// =====================================================================================
//  MakeParents
//      blah
// =====================================================================================
static void     MakeParents(const int nodenum, const int parent)
{
    int             i;
    int             j;
    dnode_t*        node;

    nodeparents[nodenum] = parent;
    node = g_dnodes + nodenum;

    for (i = 0; i < 2; i++)
    {
        j = node->children[i];
        if (j < 0)
        {
            leafparents[-j - 1] = nodenum;
        }
        else
        {
            MakeParents(j, nodenum);
        }
    }
}

// =====================================================================================
//
//    TEXTURE LIGHT VALUES
//
// =====================================================================================

// misc
typedef struct
{
    std::string     name;
    vec3_t          value;
    const char*     filename; //either info_texlights or lights.rad filename
}
texlight_t;

static std::vector< texlight_t > s_texlights;
typedef std::vector< texlight_t >::iterator texlight_i;

std::vector<minlight_t> s_minlights;

// =====================================================================================
//  ReadLightFile
// =====================================================================================
static void     ReadLightFile(const char* const filename)
{
    FILE*           f;
    char            scan[MAXTOKEN];
    short           argCnt;
    unsigned int    file_texlights = 0;

    f = fopen(filename, "r");
    if (!f)
    {
        Warning("Could not open texlight file %s", filename);
        return;
    }
    else
    {
		Log("Reading texlights from '%s'\n", filename);
    }

    while (fgets(scan, sizeof(scan), f))
    {
        char*           comment;
        char            szTexlight[_MAX_PATH];
        vec_t           r, g, b, i = 1;

        comment = strstr(scan, "//");
        if (comment)
        {
            // Newline and Null terminate the string early if there is a c++ style single line comment
            comment[0] = '\n';
            comment[1] = 0;
        }

        argCnt = sscanf(scan, "%s %f %f %f %f", szTexlight, &r, &g, &b, &i);

        if (argCnt == 2)
        {
            // With 1+1 args, the R,G,B values are all equal to the first value
            g = b = r;
        }
        else if (argCnt == 5)
        {
            // With 1+4 args, the R,G,B values are "scaled" by the fourth numeric value i;
            r *= i / 255.0;
            g *= i / 255.0;
            b *= i / 255.0;
        }
        else if (argCnt != 4)
        {
            if (strlen(scan) > 4)
            {
                Warning("ignoring bad texlight '%s' in %s", scan, filename);
            }
            continue;
        }

        texlight_i it;
        for (it = s_texlights.begin(); it != s_texlights.end(); it++)
        {
            if (strcmp(it->name.c_str(), szTexlight) == 0)
            {
                if (strcmp(it->filename, filename) == 0)
                {
                    Warning("Duplication of texlight '%s' in file '%s'!", it->name.c_str(), it->filename);
                }
                else if (it->value[0] != r || it->value[1] != g || it->value[2] != b)
                {
                    Warning("Overriding '%s' from '%s' with '%s'!", it->name.c_str(), it->filename, filename);
                }
                else
                {
                    Warning("Redundant '%s' def in '%s' AND '%s'!", it->name.c_str(), it->filename, filename);
                }
                s_texlights.erase(it);
                break;
            }
        }

        texlight_t      texlight;
        texlight.name = szTexlight;
        texlight.value[0] = r;
        texlight.value[1] = g;
        texlight.value[2] = b;
        texlight.filename = filename;
        file_texlights++;
        s_texlights.push_back(texlight);
    }
	fclose (f); //--vluzacn
	Log("%u texlights parsed (%s)\n", file_texlights, filename); //readded //seedee
}

// =====================================================================================
//  LightForTexture
// =====================================================================================
static void     LightForTexture(const char* const name, vec3_t result)
{
    texlight_i it;
    for (it = s_texlights.begin(); it != s_texlights.end(); it++)
    {
        if (!strcasecmp(name, it->name.c_str()))
        {
            VectorCopy(it->value, result);
            return;
        }
    }
    VectorClear(result);
}


// =====================================================================================
//
//    MAKE FACES
//
// =====================================================================================

// =====================================================================================
//  BaseLightForFace
// =====================================================================================
static void     BaseLightForFace(const dface_t* const f, vec3_t light)
{
	int fn = f - g_dfaces;
	if (g_face_texlights[fn])
	{
		double r, g, b, scaler;
		switch (sscanf (ValueForKey (g_face_texlights[fn], "_light"), "%lf %lf %lf %lf", &r, &g, &b, &scaler))
		{
		case -1:
		case 0:
			r = 0.0;
		case 1:
			g = b = r;
		case 3:
			break;
		case 4:
			r *= scaler / 255.0;
			g *= scaler / 255.0;
			b *= scaler / 255.0;
			break;
		default:
			vec3_t origin;
			GetVectorForKey (g_face_texlights[fn], "origin", origin);
			Log("light at (%f,%f,%f) has bad or missing '_light' value : '%s'\n",
				origin[0], origin[1], origin[2], ValueForKey (g_face_texlights[fn], "_light"));
			r = g = b = 0;
			break;
		}
		light[0] = r > 0? r: 0;
		light[1] = g > 0? g: 0;
		light[2] = b > 0? b: 0;
		return;
	}
    texinfo_t*      tx;
    miptex_t*       mt;
    int             ofs;

    //
    // check for light emited by texture
    //
    tx = &g_texinfo[f->texinfo];

    ofs = ((dmiptexlump_t*)g_dtexdata)->dataofs[tx->miptex];
    mt = (miptex_t*)((byte*) g_dtexdata + ofs);

    LightForTexture(mt->name, light);
}

// =====================================================================================
//  IsSpecial
// =====================================================================================
static bool     IsSpecial(const dface_t* const f)
{
    return g_texinfo[f->texinfo].flags & TEX_SPECIAL;
}

// =====================================================================================
//  PlacePatchInside
// =====================================================================================
static bool     PlacePatchInside(patch_t* patch)
{
    const dplane_t* plane;
    const vec_t*    face_offset = g_face_offset[patch->faceNumber];

    plane = getPlaneFromFaceNumber(patch->faceNumber);

	vec_t pointsfound;
	vec_t pointstested;
	pointsfound = pointstested = 0;
	vec3_t center;
	bool found;
	vec3_t bestpoint;
	vec_t bestdist = -1.0;
	vec3_t point;
	vec_t dist;
	vec3_t v;

	patch->winding->getCenter (center);
	found = false;
	
	VectorMA (center, PATCH_HUNT_OFFSET, plane->normal, point);
	pointstested++;
    if (HuntForWorld (point, face_offset, plane, 4, 0.2, PATCH_HUNT_OFFSET) ||
		HuntForWorld (point, face_offset, plane, 4, 0.8, PATCH_HUNT_OFFSET))
	{
		pointsfound++;
		VectorSubtract (point, center, v);
		dist = VectorLength (v);
		if (!found || dist < bestdist)
		{
			found = true;
			VectorCopy (point, bestpoint);
			bestdist = dist;
		}
	}
	{
		for (int i = 0; i < patch->winding->m_NumPoints; i++)
		{
			const vec_t *p1;
			const vec_t *p2;
			p1 = patch->winding->m_Points[i];
			p2 = patch->winding->m_Points[(i+1)%patch->winding->m_NumPoints];
			VectorAdd (p1, p2, point);
			VectorAdd (point, center, point);
			VectorScale (point, 1.0/3.0, point);
			VectorMA (point, PATCH_HUNT_OFFSET, plane->normal, point);
			pointstested++;
			if (HuntForWorld (point, face_offset, plane, 4, 0.2, PATCH_HUNT_OFFSET) ||
				HuntForWorld (point, face_offset, plane, 4, 0.8, PATCH_HUNT_OFFSET))
			{
				pointsfound++;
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
	patch->exposure = pointsfound / pointstested;

	if (found)
	{
		VectorCopy (bestpoint, patch->origin);
		patch->flags = ePatchFlagNull;
		return true;
	}
	else
	{
		VectorMA (center, PATCH_HUNT_OFFSET, plane->normal, patch->origin);
		patch->flags = ePatchFlagOutside;
		Developer(DEVELOPER_LEVEL_FLUFF, "Patch @ (%4.3f %4.3f %4.3f) outside world\n",
				  patch->origin[0], patch->origin[1], patch->origin[2]);
		return false;
	}
}
static void		UpdateEmitterInfo (patch_t *patch)
{
#if ACCURATEBOUNCE_DEFAULT_SKYLEVEL + 3 > SKYLEVELMAX
#error "please raise SKYLEVELMAX"
#endif
	const vec_t *origin = patch->origin;
	const Winding *winding = patch->winding;
	vec_t radius = ON_EPSILON;
	for (int x = 0; x < winding->m_NumPoints; x++)
	{
		vec3_t delta;
		vec_t dist;
		VectorSubtract (winding->m_Points[x], origin, delta);
		dist = VectorLength (delta);
		if (dist > radius)
		{
			radius = dist;
		}
	}
	int skylevel = ACCURATEBOUNCE_DEFAULT_SKYLEVEL;
	vec_t area = winding->getArea ();
	vec_t size = 0.8f;
	if (area < size * radius * radius) // the shape is too thin
	{
		skylevel++;
		size *= 0.25f;
		if (area < size * radius * radius)
		{
			skylevel++;
			size *= 0.25f;
			if (area < size * radius * radius)
			{
				// stop here
				radius = sqrt (area / size);
				// just decrease the range to limit the use of the new method. because when the area is small, the new method becomes randomized and unstable.
			}
		}
	}
	patch->emitter_range = ACCURATEBOUNCE_THRESHOLD * radius;
	if (g_noemitterrange)
	{
		patch->emitter_range = 0.0;
	}
	patch->emitter_skylevel = skylevel;
}


// =====================================================================================
//
//    SUBDIVIDE PATCHES
//
// =====================================================================================

// misc
#define MAX_SUBDIVIDE 16384
static Winding* windingArray[MAX_SUBDIVIDE];
static unsigned g_numwindings = 0;

// =====================================================================================
//  cutWindingWithGrid
//      Caller must free this returned value at some point
// =====================================================================================
static void     cutWindingWithGrid (patch_t *patch, const dplane_t *plA, const dplane_t *plB)
	// This function has been rewritten because the original one is not totally correct and may fail to do what it claims.
{
	// patch->winding->m_NumPoints must > 0
	// plA->dist and plB->dist will not be used
	Winding *winding = NULL;
	vec_t chop;
	vec_t epsilon;
	const int max_gridsize = 64;
	vec_t gridstartA;
	vec_t gridstartB;
	int gridsizeA;
	int gridsizeB;
	vec_t gridchopA;
	vec_t gridchopB;
	int numstrips;
	
	winding = new Winding (*patch->winding); // perform all the operations on the copy
	chop = patch->chop;
	chop = qmax (1.0, chop);
	epsilon = 0.6;

	// optimize the grid
	{
		vec_t minA;
		vec_t maxA;
		vec_t minB;
		vec_t maxB;

		minA = minB = BOGUS_RANGE;
		maxA = maxB = -BOGUS_RANGE;
		for (int x = 0; x < winding->m_NumPoints; x++)
		{
			vec_t *point;
			vec_t dotA;
			vec_t dotB;
			point = winding->m_Points[x];
			dotA = DotProduct (point, plA->normal);
			minA = qmin (minA, dotA);
			maxA = qmax (maxA, dotA);
			dotB = DotProduct (point, plB->normal);
			minB = qmin (minB, dotB);
			maxB = qmax (maxB, dotB);
		}

		gridchopA = chop;
		gridsizeA = (int)ceil ((maxA - minA - 2 * epsilon) / gridchopA);
		gridsizeA = qmax (1, gridsizeA);
		if (gridsizeA > max_gridsize)
		{
			gridsizeA = max_gridsize;
			gridchopA = (maxA - minA) / (vec_t)gridsizeA;
		}
		gridstartA = (minA + maxA) / 2.0 - (gridsizeA / 2.0) * gridchopA;

		gridchopB = chop;
		gridsizeB = (int)ceil ((maxB - minB - 2 * epsilon) / gridchopB);
		gridsizeB = qmax (1, gridsizeB);
		if (gridsizeB > max_gridsize)
		{
			gridsizeB = max_gridsize;
			gridchopB = (maxB - minB) / (vec_t)gridsizeB;
		}
		gridstartB = (minB + maxB) / 2.0 - (gridsizeB / 2.0) * gridchopB;
	}
	
	// cut the winding by the direction of plane A and save into windingArray
	{
		g_numwindings = 0;
		for (int i = 1; i < gridsizeA; i++)
		{
			vec_t dist;
			Winding *front = NULL;
			Winding *back = NULL;

			dist = gridstartA + i * gridchopA;
			winding->Clip (plA->normal, dist, &front, &back);

			if (!front || front->WindingOnPlaneSide (plA->normal, dist, epsilon) == SIDE_ON) // ended
			{
				if (front)
				{
					delete front;
					front = NULL;
				}
				if (back)
				{
					delete back;
					back = NULL;
				}
				break;
			}
			if (!back || back->WindingOnPlaneSide (plA->normal, dist, epsilon) == SIDE_ON) // didn't begin
			{
				if (front)
				{
					delete front;
					front = NULL;
				}
				if (back)
				{
					delete back;
					back = NULL;
				}
				continue;
			}

			delete winding;
			winding = NULL;

			windingArray[g_numwindings] = back;
			g_numwindings++;
			back = NULL;

			winding = front;
			front = NULL;
		}

		windingArray[g_numwindings] = winding;
		g_numwindings++;
		winding = NULL;
	}
	
	// cut by the direction of plane B
	{
		numstrips = g_numwindings;
		for (int i = 0; i < numstrips; i++)
		{
			Winding *strip = windingArray[i];
			windingArray[i] = NULL;

			for (int j = 1; j < gridsizeB; j++)
			{
				vec_t dist;
				Winding *front = NULL;
				Winding *back = NULL;

				dist = gridstartB + j * gridchopB;
				strip->Clip (plB->normal, dist, &front, &back);
				
				if (!front || front->WindingOnPlaneSide (plB->normal, dist, epsilon) == SIDE_ON) // ended
				{
					if (front)
					{
						delete front;
						front = NULL;
					}
					if (back)
					{
						delete back;
						back = NULL;
					}
					break;
				}
				if (!back || back->WindingOnPlaneSide (plB->normal, dist, epsilon) == SIDE_ON) // didn't begin
				{
					if (front)
					{
						delete front;
						front = NULL;
					}
					if (back)
					{
						delete back;
						back = NULL;
					}
					continue;
				}

				delete strip;
				strip = NULL;

				windingArray[g_numwindings] = back;
				g_numwindings++;
				back = NULL;

				strip = front;
				front = NULL;
			}

			windingArray[g_numwindings] = strip;
			g_numwindings++;
			strip = NULL;
		}
	}

	delete patch->winding;
	patch->winding = NULL;
}

// =====================================================================================
//  getGridPlanes
//      From patch, determine perpindicular grid planes to subdivide with (returned in planeA and planeB)
//      assume S and T is perpindicular (they SHOULD be in worldcraft 3.3 but aren't always . . .)
// =====================================================================================
static void     getGridPlanes(const patch_t* const p, dplane_t* const pl)
{
    const patch_t*  patch = p;
    dplane_t*       planes = pl;
    const dface_t*  f = g_dfaces + patch->faceNumber;
    texinfo_t*      tx = &g_texinfo[f->texinfo];
    dplane_t*       plane = planes;
    const dplane_t* faceplane = getPlaneFromFaceNumber(patch->faceNumber);
    int             x;

    for (x = 0; x < 2; x++, plane++)
    {
		// cut the patch along texel grid planes
		vec_t			val;
		val = DotProduct (faceplane->normal, tx->vecs[!x]);
		VectorMA (tx->vecs[!x], -val, faceplane->normal, plane->normal);
        VectorNormalize(plane->normal);
        plane->dist = DotProduct(plane->normal, patch->origin);
    }
}

// =====================================================================================
//  SubdividePatch
// =====================================================================================
static void     SubdividePatch(patch_t* patch)
{
    dplane_t        planes[2];
    dplane_t*       plA = &planes[0];
    dplane_t*       plB = &planes[1];
    Winding**       winding;
    unsigned        x;
    patch_t*        new_patch;

    memset(windingArray, 0, sizeof(windingArray));
    g_numwindings = 0;

    getGridPlanes(patch, planes);
    cutWindingWithGrid(patch, plA, plB);

    x = 0;
    patch->next = NULL;
    winding = windingArray;
    while (*winding == NULL)
    {
        winding++;
        x++;
    }
    patch->winding = *winding;
    winding++;
    x++;
    patch->area = patch->winding->getArea();
    patch->winding->getCenter(patch->origin);
    PlacePatchInside(patch);
	UpdateEmitterInfo (patch);

    new_patch = g_patches + g_num_patches;
    for (; x < g_numwindings; x++, winding++)
    {
        if (*winding)
        {
            memcpy(new_patch, patch, sizeof(patch_t));

            new_patch->winding = *winding;
            new_patch->area = new_patch->winding->getArea();
            new_patch->winding->getCenter(new_patch->origin);
            PlacePatchInside(new_patch);
			UpdateEmitterInfo (new_patch);

            new_patch++;
            g_num_patches++;
            hlassume(g_num_patches < MAX_PATCHES, assume_MAX_PATCHES);
        }
    }

    // ATTENTION: We let SortPatches relink all the ->next correctly! instead of doing it here too which is somewhat complicated
}

// =====================================================================================
//  MakePatchForFace
static float    totalarea = 0;
// =====================================================================================

vec_t *chopscales; //[nummiptex]
void ReadCustomChopValue()
{
	int num;
	int i, k;
	entity_t *mapent;
	epair_t *ep;

	num = ((dmiptexlump_t *)g_dtexdata)->nummiptex;
	chopscales = (vec_t *)malloc (num * sizeof(vec_t));
	for (i = 0; i < num; i++)
	{
		chopscales[i] = 1.0;
	}
	for (k = 0; k < g_numentities; k++)
	{
		mapent = &g_entities[k];
		if (strcmp(ValueForKey(mapent, "classname"), "info_chopscale"))
			continue;
		Developer (DEVELOPER_LEVEL_MESSAGE, "info_chopscale entity detected.\n");
		for (i = 0; i < num; i++)
		{
			const char *texname = ((miptex_t*)(g_dtexdata+((dmiptexlump_t*)g_dtexdata)->dataofs[i]))->name;
			for (ep = mapent->epairs; ep; ep = ep->next)
			{
				if (strcasecmp (ep->key, texname))
					continue;
				if (!strcasecmp (ep->key, "origin"))
					continue;
				if (atof (ep->value) <= 0)
					continue;
				chopscales[i] = atof (ep->value);
				Developer (DEVELOPER_LEVEL_MESSAGE, "info_chopscale: %s = %f\n", texname, chopscales[i]);
			}
		}
	}
}
vec_t ChopScaleForTexture (int facenum)
{
    return chopscales[g_texinfo[g_dfaces[facenum].texinfo].miptex];
}
vec_t *g_smoothvalues; //[nummiptex]
void ReadCustomSmoothValue()
{
	int num;
	int i, k;
	entity_t *mapent;
	epair_t *ep;

	num = ((dmiptexlump_t *)g_dtexdata)->nummiptex;
	g_smoothvalues = (vec_t *)malloc (num * sizeof(vec_t));
	for (i = 0; i < num; i++)
	{
		g_smoothvalues[i] = g_smoothing_threshold;
	}
	for (k = 0; k < g_numentities; k++)
	{
		mapent = &g_entities[k];
		if (strcmp(ValueForKey(mapent, "classname"), "info_smoothvalue"))
			continue;
		Developer (DEVELOPER_LEVEL_MESSAGE, "info_smoothvalue entity detected.\n");
		for (i = 0; i < num; i++)
		{
			const char *texname = ((miptex_t*)(g_dtexdata+((dmiptexlump_t*)g_dtexdata)->dataofs[i]))->name;
			for (ep = mapent->epairs; ep; ep = ep->next)
			{
				if (strcasecmp (ep->key, texname))
					continue;
				if (!strcasecmp (ep->key, "origin"))
					continue;
				g_smoothvalues[i] = cos(atof (ep->value) * (Q_PI / 180.0));
				Developer (DEVELOPER_LEVEL_MESSAGE, "info_smoothvalue: %s = %f\n", texname, atof (ep->value));
			}
		}
	}
}
void ReadTranslucentTextures()
{
	int num;
	int i, k;
	entity_t *mapent;
	epair_t *ep;

	num = ((dmiptexlump_t *)g_dtexdata)->nummiptex;
	g_translucenttextures = (vec3_t *)malloc (num * sizeof(vec3_t));
	for (i = 0; i < num; i++)
	{
		VectorClear (g_translucenttextures[i]);
	}
	for (k = 0; k < g_numentities; k++)
	{
		mapent = &g_entities[k];
		if (strcmp(ValueForKey(mapent, "classname"), "info_translucent"))
			continue;
		Developer (DEVELOPER_LEVEL_MESSAGE, "info_translucent entity detected.\n");
		for (i = 0; i < num; i++)
		{
			const char *texname = ((miptex_t*)(g_dtexdata+((dmiptexlump_t*)g_dtexdata)->dataofs[i]))->name;
			for (ep = mapent->epairs; ep; ep = ep->next)
			{
				if (strcasecmp (ep->key, texname))
					continue;
				if (!strcasecmp (ep->key, "origin"))
					continue;
				double r, g, b;
				int count;
				count = sscanf (ep->value, "%lf %lf %lf", &r, &g, &b);
				if (count == 1)
				{
					g = b = r;
				}
				else if (count != 3)
				{
					Warning ("ignore bad translucent value '%s'", ep->value);
					continue;
				}
				if (r < 0.0 || r > 1.0 || g < 0.0 || g > 1.0 || b < 0.0 || b > 1.0)
				{
					Warning ("translucent value should be 0.0-1.0");
					continue;
				}
				g_translucenttextures[i][0] = r;
				g_translucenttextures[i][1] = g;
				g_translucenttextures[i][2] = b;
				Developer (DEVELOPER_LEVEL_MESSAGE, "info_translucent: %s = %f %f %f\n", texname, r, g, b);
			}
		}
	}
}
vec3_t *g_lightingconeinfo;//[nummiptex]
static vec_t DefaultScaleForPower (vec_t power)
{
	vec_t scale;
	// scale = Pi / Integrate [2 Pi * Sin [x] * Cos[x] ^ power, {x, 0, Pi / 2}]
	scale = (1 + power) / 2.0;
	return scale;
}
void ReadLightingCone ()
{
	int num;
	int i, k;
	entity_t *mapent;
	epair_t *ep;

	num = ((dmiptexlump_t *)g_dtexdata)->nummiptex;
	g_lightingconeinfo = (vec3_t *)malloc (num * sizeof(vec3_t));
	for (i = 0; i < num; i++)
	{
		g_lightingconeinfo[i][0] = 1.0; // default power
		g_lightingconeinfo[i][1] = 1.0; // default scale
	}
	for (k = 0; k < g_numentities; k++)
	{
		mapent = &g_entities[k];
		if (strcmp(ValueForKey(mapent, "classname"), "info_angularfade"))
			continue;
		Developer (DEVELOPER_LEVEL_MESSAGE, "info_angularfade entity detected.\n");
		for (i = 0; i < num; i++)
		{
			const char *texname = ((miptex_t*)(g_dtexdata+((dmiptexlump_t*)g_dtexdata)->dataofs[i]))->name;
			for (ep = mapent->epairs; ep; ep = ep->next)
			{
				if (strcasecmp (ep->key, texname))
					continue;
				if (!strcasecmp (ep->key, "origin"))
					continue;
				double power, scale;
				int count;
				count = sscanf (ep->value, "%lf %lf", &power, &scale);
				if (count == 1)
				{
					scale = 1.0;
				}
				else if (count != 2)
				{
					Warning ("ignore bad angular fade value '%s'", ep->value);
					continue;
				}
				if (power < 0.0 || scale < 0.0)
				{
					Warning ("ignore disallowed angular fade value '%s'", ep->value);
					continue;
				}
				scale *= DefaultScaleForPower (power);
				g_lightingconeinfo[i][0] = power;
				g_lightingconeinfo[i][1] = scale;
				Developer (DEVELOPER_LEVEL_MESSAGE, "info_angularfade: %s = %f %f\n", texname, power, scale);
			}
		}
	}
}

static vec_t    getScale(const patch_t* const patch)
{
    dface_t*        f = g_dfaces + patch->faceNumber;
    texinfo_t*      tx = &g_texinfo[f->texinfo];

    if (g_texscale)
    {
		const dplane_t*	faceplane = getPlaneFromFace (f);
		vec3_t			vecs_perpendicular[2];
		vec_t			scale[2];
		vec_t			dot;
		
		// snap texture "vecs" to faceplane without affecting texture alignment
		for (int x = 0; x < 2; x++)
		{
			dot = DotProduct (faceplane->normal, tx->vecs[x]);
			VectorMA (tx->vecs[x], -dot, faceplane->normal, vecs_perpendicular[x]);
		}
		
		scale[0] = 1 / qmax (NORMAL_EPSILON, VectorLength (vecs_perpendicular[0]));
		scale[1] = 1 / qmax (NORMAL_EPSILON, VectorLength (vecs_perpendicular[1]));

		// don't care about the angle between vecs[0] and vecs[1] (given the length of "vecs", smaller angle = larger texel area), because gridplanes will have the same angle (also smaller angle = larger patch area)

		return sqrt (scale[0] * scale[1]);
    }
    else
    {
        return 1.0;
    }
}

// =====================================================================================
//  getChop
// =====================================================================================
static bool		getEmitMode (const patch_t *patch)
{
	bool emitmode = false;
	vec_t value = 
		DotProduct (patch->baselight, patch->texturereflectivity) / 3
		;
	if (g_face_texlights[patch->faceNumber])
	{
		if (*ValueForKey (g_face_texlights[patch->faceNumber], "_scale"))
		{
			value *= FloatForKey (g_face_texlights[patch->faceNumber], "_scale");
		}
	}
	if (value > 0.0)
	{
		emitmode = true;
	}
	if (value < g_dlight_threshold)
	{
		emitmode = false;
	}
	if (g_face_texlights[patch->faceNumber])
	{
		switch (IntForKey (g_face_texlights[patch->faceNumber], "_fast"))
		{
		case 1:
			emitmode = false;
			break;
		case 2:
			emitmode = true;
			break;
		}
	}
	return emitmode;
}
static vec_t    getChop(const patch_t* const patch)
{
    vec_t           rval;

	if (g_face_texlights[patch->faceNumber])
	{
		if (*ValueForKey (g_face_texlights[patch->faceNumber], "_chop"))
		{
			rval = FloatForKey (g_face_texlights[patch->faceNumber], "_chop");
			if (rval < 1.0)
			{
				rval = 1.0;
			}
			return rval;
		}
	}
	if (!patch->emitmode)
    {
        rval = qmax(g_chop, (vec_t)128.0) * getScale(patch);
    }
    else
    {
        rval = g_texchop * getScale(patch);
		// we needn't do this now, so let's save our compile time.
    }

	rval *= ChopScaleForTexture (patch->faceNumber);
    return rval;
}

// =====================================================================================
//  MakePatchForFace
// =====================================================================================
static void     MakePatchForFace(const int fn, Winding* w, int style
	, int bouncestyle
	) //LRC
{
    const dface_t*  f = g_dfaces + fn;

    // No g_patches at all for the sky!
    if (!IsSpecial(f))
    {
		if (g_face_texlights[fn])
		{
			style = IntForKey (g_face_texlights[fn], "style");
			if (style < 0)
				style = -style;
			style = (unsigned char)style;
			if (style >= ALLSTYLES)
			{
				Error ("invalid light style: style (%d) >= ALLSTYLES (%d)", style, ALLSTYLES);
			}
		}
        patch_t*        patch;
        vec3_t          light;
        vec3_t          centroid = { 0, 0, 0 };

        int             numpoints = w->m_NumPoints;

        if (numpoints < 3)                                 // WTF! (Actually happens in real-world maps too)
        {
            Developer(DEVELOPER_LEVEL_WARNING, "Face %d only has %d points on winding\n", fn, numpoints);
            return;
        }
        if (numpoints > MAX_POINTS_ON_WINDING)
        {
            Error("numpoints %d > MAX_POINTS_ON_WINDING", numpoints);
            return;
        }

        patch = &g_patches[g_num_patches];
        hlassume(g_num_patches < MAX_PATCHES, assume_MAX_PATCHES);
        memset(patch, 0, sizeof(patch_t));

        patch->winding = w;

        patch->area = patch->winding->getArea();
        patch->winding->getCenter(patch->origin);
        patch->faceNumber = fn;

        totalarea += patch->area;


        BaseLightForFace(f, light);
        //LRC        VectorCopy(light, patch->totallight);
        VectorCopy(light, patch->baselight);

		patch->emitstyle = style;

		VectorCopy (g_textures[g_texinfo[f->texinfo].miptex].reflectivity, patch->texturereflectivity);
		if (g_face_texlights[fn] && *ValueForKey (g_face_texlights[fn], "_texcolor"))
		{
			vec3_t texturecolor;
			vec3_t texturereflectivity;
			GetVectorForKey (g_face_texlights[fn], "_texcolor", texturecolor);
			for (int k = 0; k < 3; k++)
			{
				texturecolor[k] = floor (texturecolor[k] + 0.001);
			}
			if (VectorMinimum (texturecolor) < -0.001 || VectorMaximum (texturecolor) > 255.001)
			{
				vec3_t origin;
				GetVectorForKey (g_face_texlights[fn], "origin", origin);
				Error ("light_surface entity at (%g,%g,%g): texture color (%g,%g,%g) must be numbers between 0 and 255.", origin[0], origin[1], origin[2], texturecolor[0], texturecolor[1], texturecolor[2]);
			}
			VectorScale (texturecolor, 1.0 / 255.0, texturereflectivity);
			for (int k = 0; k < 3; k++)
			{
				texturereflectivity[k] = pow (texturereflectivity[k], g_texreflectgamma);
			}
			VectorScale (texturereflectivity, g_texreflectscale, texturereflectivity);
			if (VectorMaximum (texturereflectivity) > 1.0 + NORMAL_EPSILON)
			{
				Warning ("Texture '%s': reflectivity (%f,%f,%f) greater than 1.0.", g_textures[g_texinfo[f->texinfo].miptex].name, texturereflectivity[0], texturereflectivity[1], texturereflectivity[2]);
			}
			VectorCopy (texturereflectivity, patch->texturereflectivity);
		}
		{
			vec_t opacity = 0.0;
			if (g_face_entity[fn] - g_entities == 0)
			{
				opacity = 1.0;
			}
			else
			{
				int x;
				for (x = 0; x < g_opaque_face_count; x++)
				{
					opaqueList_t *op = &g_opaque_face_list[x];
					if (op->entitynum == g_face_entity[fn] - g_entities)
					{
						opacity = 1.0;
						if (op->transparency)
						{
							opacity = 1.0 - VectorAvg (op->transparency_scale);
							opacity = opacity > 1.0? 1.0: opacity < 0.0? 0.0: opacity;
						}
						if (op->style != -1)
						{ // toggleable opaque entity
							if (bouncestyle == -1)
							{ // by default
								opacity = 0.0; // doesn't reflect light
							}
						}
						break;
					}
				}
				if (x == g_opaque_face_count)
				{ // not opaque
					if (bouncestyle != -1)
					{ // with light_bounce
						opacity = 1.0; // reflects light
					}
				}
			}
			VectorScale (patch->texturereflectivity, opacity, patch->bouncereflectivity);
		}
		patch->bouncestyle = bouncestyle;
		if (bouncestyle == 0)
		{ // there is an unnamed light_bounce
			patch->bouncestyle = -1; // reflects light normally
		}
		patch->emitmode = getEmitMode (patch);
        patch->scale = getScale(patch);
        patch->chop = getChop(patch);
		VectorCopy (g_translucenttextures[g_texinfo[f->texinfo].miptex], patch->translucent_v);
		patch->translucent_b = !VectorCompare (patch->translucent_v, vec3_origin);
        PlacePatchInside(patch);
		UpdateEmitterInfo (patch);

        g_face_patches[fn] = patch;
        g_num_patches++;

        // Per-face data
        {
            int             j;

            // Centroid of face for nudging samples in direct lighting pass
            for (j = 0; j < f->numedges; j++)
            {
                int             edge = g_dsurfedges[f->firstedge + j];

                if (edge > 0)
                {
                    VectorAdd(g_dvertexes[g_dedges[edge].v[0]].point, centroid, centroid);
                    VectorAdd(g_dvertexes[g_dedges[edge].v[1]].point, centroid, centroid);
                }
                else
                {
                    VectorAdd(g_dvertexes[g_dedges[-edge].v[1]].point, centroid, centroid);
                    VectorAdd(g_dvertexes[g_dedges[-edge].v[0]].point, centroid, centroid);
                }
            }

            // Fixup centroid for anything with an altered origin (rotating models/turrets mostly)
            // Save them for moving direct lighting points towards the face center
            VectorScale(centroid, 1.0 / (f->numedges * 2), centroid);
            VectorAdd(centroid, g_face_offset[fn], g_face_centroids[fn]);
        }

        {
            vec3_t          mins;
            vec3_t          maxs;

            patch->winding->getBounds(mins, maxs);

            if (g_subdivide)
            {
                vec_t           amt;
                vec_t           length;
                vec3_t          delta;

                VectorSubtract(maxs, mins, delta);
                length = VectorLength(delta);
				amt = patch->chop;

                if (length > amt)
                {
                    if (patch->area < 1.0)
                    {
                        Developer(DEVELOPER_LEVEL_WARNING,
                                  "Patch at (%4.3f %4.3f %4.3f) (face %d) tiny area (%4.3f) not subdividing \n",
                                  patch->origin[0], patch->origin[1], patch->origin[2], patch->faceNumber, patch->area);
                    }
                    else
                    {
                        SubdividePatch(patch);
                    }
                }
            }
        }
    }
}

// =====================================================================================
//  AddFaceToOpaqueList
// =====================================================================================
static void     AddFaceToOpaqueList(
									int entitynum, int modelnum, const vec3_t origin
									, const vec3_t &transparency_scale, const bool transparency
									, int style
									, bool block
									)
{
    if (g_opaque_face_count == g_max_opaque_face_count)
    {
        g_max_opaque_face_count += OPAQUE_ARRAY_GROWTH_SIZE;
        g_opaque_face_list = (opaqueList_t*)realloc(g_opaque_face_list, sizeof(opaqueList_t) * g_max_opaque_face_count);

		hlassume (g_opaque_face_list != NULL, assume_NoMemory);
    }

    {
        opaqueList_t*   opaque = &g_opaque_face_list[g_opaque_face_count];

        g_opaque_face_count++;

		if (transparency && style != -1)
		{
			Warning ("Dynamic shadow is not allowed in entity with custom shadow.\n");
			style = -1;
		}
        VectorCopy(transparency_scale, opaque->transparency_scale);
        opaque->transparency = transparency;
		opaque->entitynum = entitynum;
		opaque->modelnum = modelnum;
		VectorCopy (origin, opaque->origin);
		opaque->style = style;
		opaque->block = block;
    }
}

// =====================================================================================
//  FreeOpaqueFaceList
// =====================================================================================
static void     FreeOpaqueFaceList()
{
    unsigned        x;
    opaqueList_t*   opaque = g_opaque_face_list;

    for (x = 0; x < g_opaque_face_count; x++, opaque++)
    {
    }
    free(g_opaque_face_list);

    g_opaque_face_list = NULL;
    g_opaque_face_count = 0;
    g_max_opaque_face_count = 0;
}
static void		LoadOpaqueEntities()
{
	int modelnum, entnum;

	for (modelnum = 0; modelnum < g_nummodels; modelnum++) //Loop through brush models
	{
		dmodel_t *model = &g_dmodels[modelnum]; //Get current model
		char stringmodel[16];
		sprintf (stringmodel, "*%i", modelnum); //Model number to string

		for (entnum = 0; entnum < g_numentities; entnum++) //Loop through map ents
		{
			entity_t *ent = &g_entities[entnum]; //Get the current ent

			if (strcmp (ValueForKey (ent, "model"), stringmodel)) //Skip ents that don't match the current model
				continue;
			vec3_t origin;
			{
				GetVectorForKey (ent, "origin", origin); //Get origin vector of the ent

				if (*ValueForKey (ent, "light_origin") && *ValueForKey (ent, "model_center")) //If the entity has a light_origin and model_center, calculate a new origin
				{
					entity_t *ent2 = FindTargetEntity (ValueForKey (ent, "light_origin"));

					if (ent2)
					{
						vec3_t light_origin, model_center;
						GetVectorForKey (ent2, "origin", light_origin);
						GetVectorForKey (ent, "model_center", model_center);
						VectorSubtract (light_origin, model_center, origin); //New origin
					}
				}
			}
			bool opaque = false;
			{
				if (g_allow_opaques && (IntForKey (ent, "zhlt_lightflags") & eModelLightmodeOpaque)) //If -noopaque is off, and if the entity has opaque light flag
					opaque = true;
			}
			vec3_t d_transparency;
			VectorFill (d_transparency, 0.0); //Initialize transparency value to 0
			bool b_transparency = false;
			{
				const char *s;

				if (*(s = ValueForKey(ent, "zhlt_customshadow"))) //If the entity has a custom shadow (transparency) value
				{
        			double r1 = 1.0, g1 = 1.0, b1 = 1.0, tmp = 1.0;

					if (sscanf(s, "%lf %lf %lf", &r1, &g1, &b1) == 3) //Try to read RGB values
					{
						if(r1<0.0) r1 = 0.0; //Clamp values to min 0
						if(g1<0.0) g1 = 0.0;
						if(b1<0.0) b1 = 0.0;
						d_transparency[0] = r1;
						d_transparency[1] = g1;
						d_transparency[2] = b1;
					}
					else if (sscanf(s, "%lf", &tmp) == 1) //Greyscale version
					{
						if(tmp<0.0) tmp = 0.0;
						VectorFill(d_transparency, tmp); //Set transparency values to the same greyscale value
					}
				}
				if (!VectorCompare (d_transparency, vec3_origin)) //If transparency values are not the default, set the transparency flag
					b_transparency = true;
			}
			int opaquestyle = -1;
			{
				int j;

				for (j = 0; j < g_numentities; j++) //Loop to find a matching light_shadow entity
				{
					entity_t *lightent = &g_entities[j];

					if (!strcmp (ValueForKey (lightent, "classname"), "light_shadow") //If light_shadow targeting the current entity
						&& *ValueForKey (lightent, "target")
						&& !strcmp (ValueForKey (lightent, "target"), ValueForKey (ent, "targetname")))
					{
						opaquestyle = IntForKey (lightent, "style"); //Get the style number and validate it

						if (opaquestyle < 0)
							opaquestyle = -opaquestyle;
						opaquestyle = (unsigned char)opaquestyle;

						if (opaquestyle >= ALLSTYLES)
						{
							Error ("invalid light style: style (%d) >= ALLSTYLES (%d)", opaquestyle, ALLSTYLES);
						}
						break;
					}
				}
			}
			bool block = false;
			{
				if (g_blockopaque) //If opaque blocking is enabled
				{
					block = true;

					if (IntForKey (ent, "zhlt_lightflags") & eModelLightmodeNonsolid) //If entity non-solid or has transparency or a specific style, which would prevent it from blocking
						block = false;
					if (b_transparency)
						block = false;
					if (opaquestyle != -1)
						block = false;
				}
			}
			if (opaque) //If opaque add it to the opaque list with its properties
			{
				AddFaceToOpaqueList (entnum, modelnum, origin
					, d_transparency, b_transparency
					, opaquestyle
					, block
					);
			}
		}
	}
	{
		Log("%i opaque models\n", g_opaque_face_count);
		int i, facecount;

		for (facecount = 0, i = 0; i < g_opaque_face_count; i++)
		{
			facecount += CountOpaqueFaces (g_opaque_face_list[i].modelnum);
		}
		Log("%i opaque faces\n", facecount);
	}
	{
		// AO skips the light of texlights on these faces, since they are what occludes
		g_face_occludes_ao = (bool *)calloc (g_numfaces, sizeof (bool));
		hlassume (g_face_occludes_ao != NULL, assume_NoMemory);
		for (int i = 0; i < g_dmodels[0].numfaces; i++)
		{
			g_face_occludes_ao[g_dmodels[0].firstface + i] = true;
		}
		for (unsigned i = 0; i < g_opaque_face_count; i++)
		{
			if (g_opaque_face_list[i].transparency || g_opaque_face_list[i].style != -1)
			{
				continue;
			}
			const dmodel_t *m = &g_dmodels[g_opaque_face_list[i].modelnum];
			for (int j = 0; j < m->numfaces; j++)
			{
				g_face_occludes_ao[m->firstface + j] = true;
			}
		}

		// AO is baked where a face is when RAD runs. For an entity that moves
		// that is one position of many, so those faces get none; zhlt_noao 1
		// opts any other entity out.
		static const char* const movers[] = {
			"func_plat", "func_platrot", "func_door", "func_door_rotating", "momentary_door",
			"func_train", "func_tracktrain", "func_trackchange", "func_tracktrain",
			"func_rotating", "func_pendulum", "func_vehicle", "func_button", "func_rot_button",
			"momentary_rot_button", "func_pushable", "func_water", "func_guntarget",
		};
		g_face_ao_skip = (bool *)calloc (g_numfaces, sizeof (bool));
		hlassume (g_face_ao_skip != NULL, assume_NoMemory);
		int skipped = 0;
		for (int i = 0; i < g_numfaces; i++)
		{
			const entity_t *ent = g_face_entity[i];
			if (!ent || ent == &g_entities[0])
			{
				continue;
			}
			const char *classname = ValueForKey (ent, "classname");
			bool skip = IntForKey (ent, "zhlt_noao") != 0;
			for (size_t m = 0; !skip && m < sizeof (movers) / sizeof (movers[0]); m++)
			{
				skip = !strcmp (classname, movers[m]);
			}
			if (skip)
			{
				g_face_ao_skip[i] = true;
				skipped++;
			}
		}
		if (g_ao_enable && skipped)
		{
			Log("%i faces of moving entities get no ambient occlusion\n", skipped);
		}
	}
}

// =====================================================================================
//  MakePatches
// =====================================================================================
static entity_t *FindTexlightEntity (int facenum)
{
	dface_t *face = &g_dfaces[facenum];
	const dplane_t *dplane = getPlaneFromFace (face);
	const char *texname = GetTextureByNumber (face->texinfo);
	entity_t *faceent = g_face_entity[facenum];
	vec3_t centroid;
	Winding *w = new Winding (*face);
	w->getCenter (centroid);
	delete w;
	VectorAdd (centroid, g_face_offset[facenum], centroid);

	entity_t *found = NULL;
	vec_t bestdist = -1;
	for (int i = 0; i < g_numentities; i++)
	{
		entity_t *ent = &g_entities[i];
		if (strcmp (ValueForKey (ent, "classname"), "light_surface"))
			continue;
		if (strcasecmp (ValueForKey (ent, "_tex"), texname))
			continue;
		vec3_t delta;
		GetVectorForKey (ent, "origin", delta);
		VectorSubtract (delta, centroid, delta);
		vec_t dist = VectorLength (delta);
		if (*ValueForKey (ent, "_frange"))
		{
			if (dist > FloatForKey (ent, "_frange"))
				continue;
		}
		if (*ValueForKey (ent, "_fdist"))
		{
			if (fabs (DotProduct (delta, dplane->normal)) > FloatForKey (ent, "_fdist"))
				continue;
		}
		if (*ValueForKey (ent, "_fclass"))
		{
			if (strcmp (ValueForKey (faceent, "classname"), ValueForKey (ent, "_fclass")))
				continue;
		}
		if (*ValueForKey (ent, "_fname"))
		{
			if (strcmp (ValueForKey (faceent, "targetname"), ValueForKey (ent, "_fname")))
				continue;
		}
		if (bestdist >= 0 && dist > bestdist)
			continue;
		found = ent;
		bestdist = dist;
	}
	return found;
}
static void     MakePatches()
{
    int             i;
    int             j;
    unsigned int    k;
    dface_t*        f;
    int             fn;
    Winding*        w;
    dmodel_t*       mod;
    vec3_t          origin;
    entity_t*       ent;
    const char*     s;
    vec3_t          light_origin;
    vec3_t          model_center;
    bool            b_light_origin;
    bool            b_model_center;
    eModelLightmodes lightmode;

    int				style; //LRC


    Log("%i faces\n", g_numfaces);

    Log("Create Patches : ");
	g_patches = (patch_t *)AllocBlock (MAX_PATCHES * sizeof (patch_t));

    for (i = 0; i < g_nummodels; i++)
    {
        b_light_origin = false;
        b_model_center = false;
        lightmode = eModelLightmodeNull;


        mod = g_dmodels + i;
        ent = EntityForModel(i);
        VectorCopy(vec3_origin, origin);

        if (*(s = ValueForKey(ent, "zhlt_lightflags")))
        {
            lightmode = (eModelLightmodes)atoi(s);
        }

        // models with origin brushes need to be offset into their in-use position
        if (*(s = ValueForKey(ent, "origin")))
        {
            double          v1, v2, v3;

            if (sscanf(s, "%lf %lf %lf", &v1, &v2, &v3) == 3)
            {
                origin[0] = v1;
                origin[1] = v2;
                origin[2] = v3;
            }

        }

        // Allow models to be lit in an alternate location (pt1)
        if (*(s = ValueForKey(ent, "light_origin")))
        {
            entity_t*       e = FindTargetEntity(s);

            if (e)
            {
                if (*(s = ValueForKey(e, "origin")))
                {
                    double          v1, v2, v3;

                    if (sscanf(s, "%lf %lf %lf", &v1, &v2, &v3) == 3)
                    {
                        light_origin[0] = v1;
                        light_origin[1] = v2;
                        light_origin[2] = v3;

                        b_light_origin = true;
                    }
                }
            }
        }

        // Allow models to be lit in an alternate location (pt2)
        if (*(s = ValueForKey(ent, "model_center")))
        {
            double          v1, v2, v3;

            if (sscanf(s, "%lf %lf %lf", &v1, &v2, &v3) == 3)
            {
                model_center[0] = v1;
                model_center[1] = v2;
                model_center[2] = v3;

                b_model_center = true;
            }
        }

        // Allow models to be lit in an alternate location (pt3)
        if (b_light_origin && b_model_center)
        {
            VectorSubtract(light_origin, model_center, origin);
        }

		//LRC:
		if (*(s = ValueForKey(ent, "style")))
		{
			style = atoi(s);
			if (style < 0)
				style = -style;
		}
		else
		{
			style = 0;
		}
        //LRC (ends)
		style = (unsigned char)style;
		if (style >= ALLSTYLES)
		{
			Error ("invalid light style: style (%d) >= ALLSTYLES (%d)", style, ALLSTYLES);
		}
		int bouncestyle = -1;
		{
			int j;
			for (j = 0; j < g_numentities; j++)
			{
				entity_t *lightent = &g_entities[j];
				if (!strcmp (ValueForKey (lightent, "classname"), "light_bounce")
					&& *ValueForKey (lightent, "target")
					&& !strcmp (ValueForKey (lightent, "target"), ValueForKey (ent, "targetname")))
				{
					bouncestyle = IntForKey (lightent, "style");
					if (bouncestyle < 0)
						bouncestyle = -bouncestyle;
					bouncestyle = (unsigned char)bouncestyle;
					if (bouncestyle >= ALLSTYLES)
					{
						Error ("invalid light style: style (%d) >= ALLSTYLES (%d)", bouncestyle, ALLSTYLES);
					}
					break;
				}
			}
		}

        for (j = 0; j < mod->numfaces; j++)
        {
            fn = mod->firstface + j;
            g_face_entity[fn] = ent;
            VectorCopy(origin, g_face_offset[fn]);
			g_face_texlights[fn] = FindTexlightEntity (fn);
            g_face_lightmode[fn] = lightmode;
            f = g_dfaces + fn;
            w = new Winding(*f);
            for (k = 0; k < w->m_NumPoints; k++)
            {
                VectorAdd(w->m_Points[k], origin, w->m_Points[k]);
            }
            MakePatchForFace(fn, w, style
				, bouncestyle
				); //LRC
        }
    }

    Log("%i base patches\n", g_num_patches);
    Log("%i square feet [%.2f square inches]\n", (int)(totalarea / 144), totalarea);
}

// =====================================================================================
//  patch_sorter
// =====================================================================================
static int CDECL patch_sorter(const void* p1, const void* p2)
{
    patch_t*        patch1 = (patch_t*)p1;
    patch_t*        patch2 = (patch_t*)p2;

    if (patch1->faceNumber < patch2->faceNumber)
    {
        return -1;
    }
    else if (patch1->faceNumber > patch2->faceNumber)
    {
        return 1;
    }
    else
    {
        return 0;
    }
}

// =====================================================================================
//  patch_sorter
//      This sorts the patches by facenumber, which makes their runs compress even better
// =====================================================================================
static void     SortPatches()
{
	// SortPatches is the ideal place to do this, because the address of the patches are going to be invalidated.
	patch_t *old_patches = g_patches;
	g_patches = (patch_t *)AllocBlock ((g_num_patches + 1) * sizeof (patch_t)); // allocate one extra slot considering how terribly the code were written
	memcpy (g_patches, old_patches, g_num_patches * sizeof (patch_t));
	FreeBlock (old_patches);
    qsort((void*)g_patches, (size_t) g_num_patches, sizeof(patch_t), patch_sorter);

    // Fixup g_face_patches & Fixup patch->next
    memset(g_face_patches, 0, sizeof(g_face_patches));
    {
        unsigned        x;
        patch_t*        patch = g_patches + 1;
        patch_t*        prev = g_patches;

		g_face_patches[prev->faceNumber] = prev;

        for (x = 1; x < g_num_patches; x++, patch++)
        {
            if (patch->faceNumber != prev->faceNumber)
            {
                prev->next = NULL;
                g_face_patches[patch->faceNumber] = patch;
            }
            else
            {
                prev->next = patch;
            }
            prev = patch;
        }
    }
	for (unsigned x = 0; x < g_num_patches; x++)
	{
		patch_t *patch = &g_patches[x];
		patch->leafnum = PointInLeaf (patch->origin) - g_dleafs;
	}
}

// =====================================================================================
//  FreePatches
// =====================================================================================
static void     FreePatches()
{
    unsigned        x;
    patch_t*        patch = g_patches;

    // AJM EX
    //Log("patches: %i of %i (%2.2lf percent)\n", g_num_patches, MAX_PATCHES, (double)((double)g_num_patches / (double)MAX_PATCHES));

    for (x = 0; x < g_num_patches; x++, patch++)
    {
        delete patch->winding;
    }
    memset(g_patches, 0, sizeof(patch_t) * g_num_patches);
	FreeBlock (g_patches);
	g_patches = NULL;
}

//=====================================================================

// =====================================================================================
//  WriteWorld
// =====================================================================================
static void     WriteWorld(const char* const name)
{
    unsigned        i;
    unsigned        j;
    FILE*           out;
    patch_t*        patch;
    Winding*        w;

    out = fopen(name, "w");

    if (!out)
        Error("Couldn't open %s", name);

    for (j = 0, patch = g_patches; j < g_num_patches; j++, patch++)
    {
        w = patch->winding;
        Log("%i\n", w->m_NumPoints);
        for (i = 0; i < w->m_NumPoints; i++)
        {
            Log("%5.2f %5.2f %5.2f %5.3f %5.3f %5.3f\n",
                w->m_Points[i][0],
                w->m_Points[i][1],
                w->m_Points[i][2], patch->totallight[0][0] / 256, patch->totallight[0][1] / 256, patch->totallight[0][2] / 256); //LRC
        }
        Log("\n");
    }

    fclose(out);
}

// =====================================================================================
//  CollectLight
// =====================================================================================
static void     CollectLight()
{
    unsigned        j; //LRC
    unsigned        i;
    patch_t*        patch;

    for (i = 0, patch = g_patches; i < g_num_patches; i++, patch++)
    {
		vec3_t newtotallight[MAXLIGHTMAPS];
		for (j = 0; j < MAXLIGHTMAPS && newstyles[i][j] != 255; j++)
		{
			VectorClear (newtotallight[j]);
			int k;
			for (k = 0; k < MAXLIGHTMAPS && patch->totalstyle[k] != 255; k++)
			{
				if (patch->totalstyle[k] == newstyles[i][j])
				{
					VectorCopy (patch->totallight[k], newtotallight[j]);
					break;
				}
			}
		}
		for (j = 0; j < MAXLIGHTMAPS; j++)
		{
			if (newstyles[i][j] != 255)
			{
				patch->totalstyle[j] = newstyles[i][j];
				VectorCopy (newtotallight[j], patch->totallight[j]);
				VectorCopy (addlight[i][j], emitlight[i][j]);
			}
			else
			{
				patch->totalstyle[j] = 255;
			}
		}
    }
}

// =====================================================================================
//  GatherLight
//      Get light from other g_patches
//      Run multi-threaded
// =====================================================================================
#ifdef SYSTEM_WIN32
#pragma warning(push)
#pragma warning(disable: 4100)                             // unreferenced formal parameter
#endif
static void     GatherLight(int threadnum)
{
    int             j;
    patch_t*        patch;

    unsigned        k,m; //LRC
//LRC    vec3_t          sum;

    unsigned        iIndex;
    transfer_data_t* tData;
    transfer_index_t* tIndex;
	float f;
	vec3_t			adds[ALLSTYLES];
	int				style;
	unsigned int	fastfind_index = 0;

    while (1)
    {
        j = GetThreadWork();
        if (j == -1)
        {
            break;
        }
		memset (adds, 0, ALLSTYLES * sizeof(vec3_t));

        patch = &g_patches[j];

        tData = patch->tData;
        tIndex = patch->tIndex;
        iIndex = patch->iIndex;

		for (m = 0; m < MAXLIGHTMAPS && patch->totalstyle[m] != 255; m++)
		{
			VectorAdd (adds[patch->totalstyle[m]], patch->totallight[m], adds[patch->totalstyle[m]]);
		}

		const size_t	tsize = float_size[g_transfer_compress_type];
		const bool		anystyles = HasOpaqueStyles ();

        for (k = 0; k < iIndex; k++, tIndex++)
        {
            unsigned        l;
            unsigned        size = (tIndex->size + 1);
            unsigned        patchnum = tIndex->index;

            for (l = 0; l < size; l++, tData+=tsize, patchnum++)
            {
                vec3_t          v;
                 //LRC:
				unsigned		emitstyle;
				int				opaquestyle = -1;
				if (anystyles)
				{
					GetStyle (j, patchnum, opaquestyle, fastfind_index);
				}
				float_decompress (g_transfer_compress_type, tData, &f);

				const bounce_emitter_t &e = g_bounce_emitters[patchnum];
				if (opaquestyle == -1)
				{
					// Same operations in the same order as the loops below:
					// (light * f) * reflectivity, then the add.
					for (unsigned n = 0; n < e.count; n++)
					{
						VectorScale (e.light[n], f, v);
						VectorMultiply (v, e.reflectivity, v);
						if (isPointFinite (v))
						{
							if (e.style[n] != 255)
							{
								VectorAdd (adds[e.style[n]], v, adds[e.style[n]]);
							}
						}
						else if (n >= e.firsttotal)
						{
							Verbose("GatherLight, v (%4.3f %4.3f %4.3f)@(%4.3f %4.3f %4.3f)\n",
								v[0], v[1], v[2], patch->origin[0], patch->origin[1], patch->origin[2]);
						}
					}
					continue;
				}
				patch_t*		emitpatch = &g_patches[patchnum];

				// for each style on the emitting patch
				for (emitstyle = 0; emitstyle < MAXLIGHTMAPS && emitpatch->directstyle[emitstyle] != 255; emitstyle++)
				{
					VectorScale(emitpatch->directlight[emitstyle], f, v);
					VectorMultiply(v, emitpatch->bouncereflectivity, v);
					if (isPointFinite (v))
					{
						int addstyle = emitpatch->directstyle[emitstyle];
						if (emitpatch->bouncestyle != -1)
						{
							if (addstyle == 0 || addstyle == emitpatch->bouncestyle)
								addstyle = emitpatch->bouncestyle;
							else
								continue;
						}
						if (opaquestyle != -1)
						{
							if (addstyle == 0 || addstyle == opaquestyle)
								addstyle = opaquestyle;
							else
								continue;
						}
						VectorAdd(adds[addstyle], v, adds[addstyle]);
					}
				}
				for (emitstyle = 0; emitstyle < MAXLIGHTMAPS && emitpatch->totalstyle[emitstyle] != 255; emitstyle++)
				{
					VectorScale(emitlight[patchnum][emitstyle], f, v);
					VectorMultiply(v, emitpatch->bouncereflectivity, v);
					if (isPointFinite(v))
					{
						int addstyle = emitpatch->totalstyle[emitstyle];
						if (emitpatch->bouncestyle != -1)
						{
							if (addstyle == 0 || addstyle == emitpatch->bouncestyle)
								addstyle = emitpatch->bouncestyle;
							else
								continue;
						}
						if (opaquestyle != -1)
						{
							if (addstyle == 0 || addstyle == opaquestyle)
								addstyle = opaquestyle;
							else
								continue;
						}
						VectorAdd(adds[addstyle], v, adds[addstyle]);
					}
					else
					{
						Verbose("GatherLight, v (%4.3f %4.3f %4.3f)@(%4.3f %4.3f %4.3f)\n",
							v[0], v[1], v[2], patch->origin[0], patch->origin[1], patch->origin[2]);
					}
				}
                //LRC (ends)
            }
        }

		vec_t maxlights[ALLSTYLES];
		for (style = 0; style < ALLSTYLES; style++)
		{
			maxlights[style] = VectorMaximum (adds[style]);
		}
		for (m = 0; m < MAXLIGHTMAPS; m++)
		{
			unsigned char beststyle = 255;
			if (m == 0)
			{
				beststyle = 0;
			}
			else
			{
				vec_t bestmaxlight = 0;
				for (style = 1; style < ALLSTYLES; style++)
				{
					if (maxlights[style] > bestmaxlight + NORMAL_EPSILON)
					{
						bestmaxlight = maxlights[style];
						beststyle = style;
					}
				}
			}
			if (beststyle != 255)
			{
				maxlights[beststyle] = 0;
				newstyles[j][m] = beststyle;
				VectorCopy (adds[beststyle], addlight[j][m]);
			}
			else
			{
				newstyles[j][m] = 255;
			}
		}
		for (style = 1; style < ALLSTYLES; style++)
		{
			if (maxlights[style] > g_maxdiscardedlight + NORMAL_EPSILON)
			{
				ThreadLock ();
				if (maxlights[style] > g_maxdiscardedlight + NORMAL_EPSILON)
				{
					g_maxdiscardedlight = maxlights[style];
					VectorCopy (patch->origin, g_maxdiscardedpos);
				}
				ThreadUnlock ();
			}
		}
    }
}

// RGB Transfer version
static void     GatherRGBLight(int threadnum)
{
    int             j;
    patch_t*        patch;

    unsigned        k,m; //LRC
//LRC    vec3_t          sum;

    unsigned        iIndex;
    rgb_transfer_data_t* tRGBData;
    transfer_index_t* tIndex;
	float f[3];
	vec3_t			adds[ALLSTYLES];
	int				style;
	unsigned int	fastfind_index = 0;

    while (1)
    {
        j = GetThreadWork();
        if (j == -1)
        {
            break;
        }
		memset (adds, 0, ALLSTYLES * sizeof(vec3_t));

        patch = &g_patches[j];

        tRGBData = patch->tRGBData;
        tIndex = patch->tIndex;
        iIndex = patch->iIndex;

		for (m = 0; m < MAXLIGHTMAPS && patch->totalstyle[m] != 255; m++)
		{
			VectorAdd (adds[patch->totalstyle[m]], patch->totallight[m], adds[patch->totalstyle[m]]);
		}

        for (k = 0; k < iIndex; k++, tIndex++)
        {
            unsigned        l;
            unsigned        size = (tIndex->size + 1);
            unsigned        patchnum = tIndex->index;
            for (l = 0; l < size; l++, tRGBData+=vector_size[g_rgbtransfer_compress_type], patchnum++)
            {
                vec3_t          v;
                 //LRC:
				patch_t*		emitpatch = &g_patches[patchnum];
				unsigned		emitstyle;
				int				opaquestyle = -1;
				GetStyle (j, patchnum, opaquestyle, fastfind_index);
				vector_decompress (g_rgbtransfer_compress_type, tRGBData, &f[0], &f[1], &f[2]);

				// for each style on the emitting patch
				for (emitstyle = 0; emitstyle < MAXLIGHTMAPS && emitpatch->directstyle[emitstyle] != 255; emitstyle++)
				{
					VectorMultiply(emitpatch->directlight[emitstyle], f, v);
					VectorMultiply(v, emitpatch->bouncereflectivity, v);
					if (isPointFinite (v))
					{
						int addstyle = emitpatch->directstyle[emitstyle];
						if (emitpatch->bouncestyle != -1)
						{
							if (addstyle == 0 || addstyle == emitpatch->bouncestyle)
								addstyle = emitpatch->bouncestyle;
							else
								continue;
						}
						if (opaquestyle != -1)
						{
							if (addstyle == 0 || addstyle == opaquestyle)
								addstyle = opaquestyle;
							else
								continue;
						}
						VectorAdd(adds[addstyle], v, adds[addstyle]);
					}
				}
				for (emitstyle = 0; emitstyle < MAXLIGHTMAPS && emitpatch->totalstyle[emitstyle] != 255; emitstyle++)
				{
					VectorMultiply(emitlight[patchnum][emitstyle], f, v);
					VectorMultiply(v, emitpatch->bouncereflectivity, v);
					if (isPointFinite(v))
					{
						int addstyle = emitpatch->totalstyle[emitstyle];
						if (emitpatch->bouncestyle != -1)
						{
							if (addstyle == 0 || addstyle == emitpatch->bouncestyle)
								addstyle = emitpatch->bouncestyle;
							else
								continue;
						}
						if (opaquestyle != -1)
						{
							if (addstyle == 0 || addstyle == opaquestyle)
								addstyle = opaquestyle;
							else
								continue;
						}
						VectorAdd(adds[addstyle], v, adds[addstyle]);
					}
					else
					{
						Verbose("GatherLight, v (%4.3f %4.3f %4.3f)@(%4.3f %4.3f %4.3f)\n",
							v[0], v[1], v[2], patch->origin[0], patch->origin[1], patch->origin[2]);
					}
				}
                //LRC (ends)
            }
        }

		vec_t maxlights[ALLSTYLES];
		for (style = 0; style < ALLSTYLES; style++)
		{
			maxlights[style] = VectorMaximum (adds[style]);
		}
		for (m = 0; m < MAXLIGHTMAPS; m++)
		{
			unsigned char beststyle = 255;
			if (m == 0)
			{
				beststyle = 0;
			}
			else
			{
				vec_t bestmaxlight = 0;
				for (style = 1; style < ALLSTYLES; style++)
				{
					if (maxlights[style] > bestmaxlight + NORMAL_EPSILON)
					{
						bestmaxlight = maxlights[style];
						beststyle = style;
					}
				}
			}
			if (beststyle != 255)
			{
				maxlights[beststyle] = 0;
				newstyles[j][m] = beststyle;
				VectorCopy (adds[beststyle], addlight[j][m]);
			}
			else
			{
				newstyles[j][m] = 255;
			}
		}
		for (style = 1; style < ALLSTYLES; style++)
		{
			if (maxlights[style] > g_maxdiscardedlight + NORMAL_EPSILON)
			{
				ThreadLock ();
				if (maxlights[style] > g_maxdiscardedlight + NORMAL_EPSILON)
				{
					g_maxdiscardedlight = maxlights[style];
					VectorCopy (patch->origin, g_maxdiscardedpos);
				}
				ThreadUnlock ();
			}
		}
    }
}

#ifdef SYSTEM_WIN32
#pragma warning(pop)
#endif

// =====================================================================================
//  BounceLight
// =====================================================================================
#ifdef SDHLT_GPU
struct gpu_bounce_state_t
{
    std::vector<uint32_t> row_offsets;
    std::vector<uint32_t> emitters;
    std::vector<float> factors;
};

static bool PrepareGpuBounce(gpu_bounce_state_t& state)
{
    // A multi-bounce GPU result is numerically valid but can round a different
    // lightmap byte after the next iteration because Vulkan is float-only.
    // Keep the production/default multi-bounce output deterministic and use
    // this kernel only for the independently verifiable single-bounce case.
    if (g_numbounce != 1 || !g_gpu || !g_gpu_transfers || g_rgb_transfers
        || g_customshadow_with_bouncelight || g_opaque_face_count != 0)
        return false;

    state.row_offsets.assign((size_t)g_num_patches + 1, 0);
    state.emitters.clear();
    state.factors.clear();
    for (unsigned receiver = 0; receiver < g_num_patches; receiver++)
    {
        const patch_t& patch = g_patches[receiver];
        if (patch.translucent_b || patch.bouncestyle != -1)
            return false;
        if (patch.iIndex != 0 && (!patch.tIndex || !patch.tData))
            return false;
        for (unsigned style = 0; style < MAXLIGHTMAPS; style++)
        {
            if ((patch.directstyle[style] != 255 && patch.directstyle[style] != 0)
                || (patch.totalstyle[style] != 255 && patch.totalstyle[style] != 0))
                return false;
        }

        const transfer_data_t* data = patch.tData;
        for (unsigned index = 0; index < patch.iIndex; index++)
        {
            const transfer_index_t& row = patch.tIndex[index];
            if (row.index >= g_num_patches || row.size >= g_num_patches
                || row.size + 1 > g_num_patches - row.index)
                return false;
            unsigned emitter = row.index;
            const unsigned count = row.size + 1;
            for (unsigned offset = 0; offset < count; offset++, emitter++)
            {
                float factor = 0.0f;
                float_decompress(g_transfer_compress_type, data, &factor);
                data += float_size[g_transfer_compress_type];
                if (!std::isfinite(factor) || factor <= 0.0f)
                    continue;
                state.emitters.push_back(emitter);
                state.factors.push_back(factor);
            }
        }
        state.row_offsets[receiver + 1] = (uint32_t)state.emitters.size();
    }
    return state.emitters.size() <= UINT32_MAX;
}

static bool RunGpuBounce(const gpu_bounce_state_t& state)
{
    std::vector<rad::gpu::bounce_patch> patches(g_num_patches);
    for (unsigned i = 0; i < g_num_patches; i++)
    {
        rad::gpu::bounce_patch& out = patches[i];
        for (int component = 0; component < 3; component++)
        {
            out.direct[component] = (float)g_patches[i].directlight[0][component];
            out.total[component] = (float)emitlight[i][0][component];
            out.reflectivity[component] = (float)g_patches[i].bouncereflectivity[component];
        }
    }
    std::vector<rad::gpu::bounce_result> results;
    if (!rad::gpu::bounce_batch(patches, state.row_offsets, state.emitters,
                                state.factors, results)
        || results.size() != g_num_patches)
    {
        Warning("-gpu bounce: %s; using the CPU bounce path",
                rad::gpu::last_error().c_str());
        return false;
    }
    for (unsigned i = 0; i < g_num_patches; i++)
    {
        newstyles[i][0] = 0;
        VectorCopy(results[i].total, addlight[i][0]);
        for (unsigned style = 1; style < MAXLIGHTMAPS; style++)
        {
            newstyles[i][style] = 255;
            VectorClear(addlight[i][style]);
        }
    }
    CollectLight();
    return true;
}
#endif

static std::vector<float> s_fast_emit_r;
static std::vector<float> s_fast_emit_g;
static std::vector<float> s_fast_emit_b;

static bool CanUseFastBounce()
{
    if (g_rgb_transfers || HasOpaqueStyles())
        return false;
    if (g_transfer_compress_type != FLOAT16 && g_transfer_compress_type != FLOAT32)
        return false;
    for (unsigned i = 0; i < g_num_patches; i++)
    {
        const patch_t* p = &g_patches[i];
        if (p->bouncestyle != -1)
            return false;
        if (p->directstyle[0] != 255 && (p->directstyle[0] != 0 || p->directstyle[1] != 255))
            return false;
        if (p->totalstyle[0] != 255 && (p->totalstyle[0] != 0 || p->totalstyle[1] != 255))
            return false;
    }
    return true;
}

static void PrepareFastBounceEmit()
{
    const unsigned n = g_num_patches;
    s_fast_emit_r.resize(n + 8, 0.0f);
    s_fast_emit_g.resize(n + 8, 0.0f);
    s_fast_emit_b.resize(n + 8, 0.0f);
    for (unsigned i = 0; i < n; i++)
    {
        const patch_t* p = &g_patches[i];
        float r = 0.0f, g = 0.0f, b = 0.0f;
        if (p->directstyle[0] == 0)
        {
            vec3_t v;
            v[0] = p->directlight[0][0] * p->bouncereflectivity[0];
            v[1] = p->directlight[0][1] * p->bouncereflectivity[1];
            v[2] = p->directlight[0][2] * p->bouncereflectivity[2];
            if (isPointFinite(v))
            {
                r += v[0]; g += v[1]; b += v[2];
            }
        }
        if (p->totalstyle[0] == 0)
        {
            vec3_t v;
            v[0] = emitlight[i][0][0] * p->bouncereflectivity[0];
            v[1] = emitlight[i][0][1] * p->bouncereflectivity[1];
            v[2] = emitlight[i][0][2] * p->bouncereflectivity[2];
            if (isPointFinite(v))
            {
                r += v[0]; g += v[1]; b += v[2];
            }
        }
        s_fast_emit_r[i] = r;
        s_fast_emit_g[i] = g;
        s_fast_emit_b[i] = b;
    }
}

static void GatherLightFast(int threadnum)
{
    (void)threadnum;
    const float* __restrict er = s_fast_emit_r.data();
    const float* __restrict eg = s_fast_emit_g.data();
    const float* __restrict eb = s_fast_emit_b.data();
    const bool is_f16 = (g_transfer_compress_type == FLOAT16);

    while (1)
    {
        int j = GetThreadWork();
        if (j == -1)
            break;

        patch_t* patch = &g_patches[j];
        float sr = (patch->totalstyle[0] == 0) ? patch->totallight[0][0] : 0.0f;
        float sg = (patch->totalstyle[0] == 0) ? patch->totallight[0][1] : 0.0f;
        float sb = (patch->totalstyle[0] == 0) ? patch->totallight[0][2] : 0.0f;

        const transfer_index_t* tIndex = patch->tIndex;
        const unsigned iIndex = patch->iIndex;

        if (is_f16)
        {
            const uint16_t* tData16 = (const uint16_t*)patch->tData;
#ifdef __AVX2__
            __m256 acc_r = _mm256_setzero_ps();
            __m256 acc_g = _mm256_setzero_ps();
            __m256 acc_b = _mm256_setzero_ps();
            const __m256i vzero = _mm256_setzero_si256();
            const __m256i vbias = _mm256_set1_epi32(0x30000800);
#endif
            for (unsigned k = 0; k < iIndex; k++, tIndex++)
            {
                unsigned size = tIndex->size + 1;
                unsigned patchnum = tIndex->index;
                unsigned l = 0;
#ifdef __AVX2__
                for (; l + 8 <= size; l += 8, tData16 += 8, patchnum += 8)
                {
                    __m256i vraw = _mm256_cvtepu16_epi32(_mm_loadu_si128((const __m128i*)tData16));
                    __m256i vnz = _mm256_cmpgt_epi32(vraw, vzero);
                    __m256i vbits = _mm256_and_si256(vnz, _mm256_or_si256(_mm256_slli_epi32(vraw, 12), vbias));
                    __m256 vf = _mm256_castsi256_ps(vbits);
                    acc_r = _mm256_fmadd_ps(vf, _mm256_loadu_ps(er + patchnum), acc_r);
                    acc_g = _mm256_fmadd_ps(vf, _mm256_loadu_ps(eg + patchnum), acc_g);
                    acc_b = _mm256_fmadd_ps(vf, _mm256_loadu_ps(eb + patchnum), acc_b);
                }
#endif
                for (; l < size; l++, tData16++, patchnum++)
                {
                    uint16_t raw = *tData16;
                    if (raw)
                    {
                        uint32_t bits = 0x30000800u | ((uint32_t)raw << 12);
                        float f;
                        memcpy(&f, &bits, 4);
                        sr += f * er[patchnum];
                        sg += f * eg[patchnum];
                        sb += f * eb[patchnum];
                    }
                }
            }
#ifdef __AVX2__
            auto hsum = [](__m256 v) -> float {
                __m128 lo = _mm256_castps256_ps128(v);
                __m128 hi = _mm256_extractf128_ps(v, 1);
                __m128 s = _mm_add_ps(lo, hi);
                s = _mm_add_ps(s, _mm_movehl_ps(s, s));
                s = _mm_add_ss(s, _mm_shuffle_ps(s, s, 1));
                return _mm_cvtss_f32(s);
            };
            sr += hsum(acc_r);
            sg += hsum(acc_g);
            sb += hsum(acc_b);
#endif
        }
        else
        {
            const float* tData32 = (const float*)patch->tData;
#ifdef __AVX2__
            __m256 acc_r = _mm256_setzero_ps();
            __m256 acc_g = _mm256_setzero_ps();
            __m256 acc_b = _mm256_setzero_ps();
#endif
            for (unsigned k = 0; k < iIndex; k++, tIndex++)
            {
                unsigned size = tIndex->size + 1;
                unsigned patchnum = tIndex->index;
                unsigned l = 0;
#ifdef __AVX2__
                for (; l + 8 <= size; l += 8, tData32 += 8, patchnum += 8)
                {
                    __m256 vf = _mm256_loadu_ps(tData32);
                    acc_r = _mm256_fmadd_ps(vf, _mm256_loadu_ps(er + patchnum), acc_r);
                    acc_g = _mm256_fmadd_ps(vf, _mm256_loadu_ps(eg + patchnum), acc_g);
                    acc_b = _mm256_fmadd_ps(vf, _mm256_loadu_ps(eb + patchnum), acc_b);
                }
#endif
                for (; l < size; l++, tData32++, patchnum++)
                {
                    float f = *tData32;
                    sr += f * er[patchnum];
                    sg += f * eg[patchnum];
                    sb += f * eb[patchnum];
                }
            }
#ifdef __AVX2__
            auto hsum = [](__m256 v) -> float {
                __m128 lo = _mm256_castps256_ps128(v);
                __m128 hi = _mm256_extractf128_ps(v, 1);
                __m128 s = _mm_add_ps(lo, hi);
                s = _mm_add_ps(s, _mm_movehl_ps(s, s));
                s = _mm_add_ss(s, _mm_shuffle_ps(s, s, 1));
                return _mm_cvtss_f32(s);
            };
            sr += hsum(acc_r);
            sg += hsum(acc_g);
            sb += hsum(acc_b);
#endif
        }

        newstyles[j][0] = 0;
        addlight[j][0][0] = sr;
        addlight[j][0][1] = sg;
        addlight[j][0][2] = sb;
        for (unsigned m = 1; m < MAXLIGHTMAPS; m++)
            newstyles[j][m] = 255;
    }
}

struct rad_cluster_t
{
    vec3_t origin;
    vec3_t normal;
    float plane_dist;
    float area;
    float exposure;
    float lighting_power;
    float lighting_scale;
    bool lighting_diversify;
    bool translucent_b;
    float translucent_v[3];
    int leafnum;
    int facenum;
    float direct[3];
    float init_total[3];
    float reflect[3];
};

struct cluster_transfer_t
{
    uint32_t emitter;
    float fr, fg, fb;
};

static std::vector<rad_cluster_t> s_clusters;
static std::vector<int> s_patch_to_cluster;
static std::vector<std::vector<int>> s_leaf_clusters;
static std::vector<std::vector<cluster_transfer_t>> s_cluster_transfers;
static std::vector<float> s_cl_emit_r, s_cl_emit_g, s_cl_emit_b;
static std::vector<float> s_cl_total_r, s_cl_total_g, s_cl_total_b;
static std::vector<float> s_cl_next_r, s_cl_next_g, s_cl_next_b;

static void BuildClusterTransfersWorker(int threadnum)
{
    (void)threadnum;
    const int nclusters = (int)s_clusters.size();
    const int visleafs = g_dmodels[0].visleafs;
    byte pvs[(MAX_MAP_LEAFS + 7) / 8];
    const float inv_pi = 1.0f / (float)Q_PI;
    const float min_factor = 3e-4f;
    const bool has_opaque = (g_opaque_face_count > 0);
    const bool has_vis = (g_visdatasize > 0);

    while (1)
    {
        int ci = GetThreadWork();
        if (ci == -1)
            break;

        const rad_cluster_t& C1 = s_clusters[ci];
        if (C1.leafnum <= 0 || C1.leafnum > visleafs)
            continue;

        bool all_visible = !has_vis;
        if (has_vis)
        {
            const dleaf_t* srcleaf = &g_dleafs[C1.leafnum];
            if (srcleaf->visofs == -1)
                continue;
            DecompressVis(&g_dvisdata[srcleaf->visofs], pvs, sizeof(pvs));
        }

        auto& out = s_cluster_transfers[ci];
        out.clear();
        float sum_factor = 0.0f;

        auto test_emitter = [&](int cj)
        {
            if (cj == ci)
                return;
            const rad_cluster_t& C2 = s_clusters[cj];
            if (C2.facenum == C1.facenum)
                return;

            // Quick plane half-space culling
            float dx = C2.origin[0] - C1.origin[0] - PATCH_HUNT_OFFSET * C2.normal[0];
            float dy = C2.origin[1] - C1.origin[1] - PATCH_HUNT_OFFSET * C2.normal[1];
            float dz = C2.origin[2] - C1.origin[2] - PATCH_HUNT_OFFSET * C2.normal[2];
            float dist2 = dx * dx + dy * dy + dz * dz;
            if (dist2 < 1e-4f)
                return;

            float d1_raw = dx * C1.normal[0] + dy * C1.normal[1] + dz * C1.normal[2];
            bool back_translucent = false;
            if (d1_raw <= 0.0f)
            {
                if (!C1.translucent_b)
                    return;
                d1_raw = -d1_raw;
                back_translucent = true;
            }
            float d2_raw = -(dx * C2.normal[0] + dy * C2.normal[1] + dz * C2.normal[2]);
            if (d2_raw <= MINIMUM_PATCH_DISTANCE)
                return;

            float inv_dist = 1.0f / sqrtf(dist2);
            float dot1 = d1_raw * inv_dist;
            if (dot1 <= NORMAL_EPSILON)
                return;
            float dot2 = d2_raw * inv_dist;

            if (C1.lighting_diversify)
                dot1 = C1.lighting_scale * powf(dot1, C1.lighting_power);

            float trans = (dot1 * dot2) / dist2;
            float factor = trans * C2.exposure * C2.area * inv_pi;
            if (factor > 0.5f)
                factor = 0.5f;
            if (factor < min_factor)
                return;

            // Visibility ray test
            if (TestLine(C1.origin, C2.origin) != CONTENTS_EMPTY)
                return;

            float fr = factor, fg = factor, fb = factor;
            if (back_translucent)
            {
                fr *= C1.translucent_v[0];
                fg *= C1.translucent_v[1];
                fb *= C1.translucent_v[2];
                if (qmax(fr, qmax(fg, fb)) < min_factor)
                    return;
            }
            if (has_opaque)
            {
                vec3_t transparency = { 1.0f, 1.0f, 1.0f };
                int opaquestyle = -1;
                if (TestSegmentAgainstOpaqueList(C1.origin, C2.origin, transparency, opaquestyle))
                    return;
                if (g_rgb_transfers || g_customshadow_with_bouncelight)
                {
                    fr = factor * transparency[0];
                    fg = factor * transparency[1];
                    fb = factor * transparency[2];
                }
                else
                {
                    float tavg = VectorAvg(transparency);
                    fr = fg = fb = factor * tavg;
                }
                if (qmax(fr, qmax(fg, fb)) < min_factor)
                    return;
            }

            out.push_back({ (uint32_t)cj, fr, fg, fb });
            sum_factor += qmax(fr, qmax(fg, fb));
        };

        if (all_visible)
        {
            for (int cj = 0; cj < nclusters; cj++)
                test_emitter(cj);
        }
        else
        {
            for (int leaf = 1; leaf <= visleafs; leaf++)
            {
                if (pvs[(leaf - 1) >> 3] & (1 << ((leaf - 1) & 7)))
                {
                    const auto& lc = s_leaf_clusters[leaf];
                    for (int cj : lc)
                        test_emitter(cj);
                }
            }
        }

        if (sum_factor > 1.0f)
        {
            float scale = 1.0f / sum_factor;
            for (auto& t : out)
            {
                t.fr *= scale;
                t.fg *= scale;
                t.fb *= scale;
            }
        }
    }
}

static void BounceClustersWorker(int threadnum)
{
    (void)threadnum;
    const float* __restrict er = s_cl_emit_r.data();
    const float* __restrict eg = s_cl_emit_g.data();
    const float* __restrict eb = s_cl_emit_b.data();

    while (1)
    {
        int ci = GetThreadWork();
        if (ci == -1)
            break;

        const auto& tr = s_cluster_transfers[ci];
        float sr = s_cl_total_r[ci];
        float sg = s_cl_total_g[ci];
        float sb = s_cl_total_b[ci];
        const size_t n = tr.size();
        const cluster_transfer_t* p = tr.data();
        for (size_t k = 0; k < n; k++)
        {
            uint32_t e = p[k].emitter;
            sr += p[k].fr * er[e];
            sg += p[k].fg * eg[e];
            sb += p[k].fb * eb[e];
        }
        s_cl_next_r[ci] = sr;
        s_cl_next_g[ci] = sg;
        s_cl_next_b[ci] = sb;
    }
}

static bool RunClusteredRadiosity()
{
    if (HasOpaqueStyles() || g_dumppatches)
        return false;
    bool style_present[ALLSTYLES];
    memset(style_present, 0, sizeof(style_present));
    for (unsigned i = 0; i < g_num_patches; i++)
    {
        const patch_t* p = &g_patches[i];
        if (p->bouncestyle != -1)
            return false;
        for (int m = 0; m < MAXLIGHTMAPS && p->directstyle[m] != 255; m++)
            style_present[p->directstyle[m]] = true;
        for (int m = 0; m < MAXLIGHTMAPS && p->totalstyle[m] != 255; m++)
            style_present[p->totalstyle[m]] = true;
    }
    std::vector<unsigned char> active_styles;
    for (int st = 0; st < ALLSTYLES; st++)
    {
        if (style_present[st])
            active_styles.push_back((unsigned char)st);
    }
    if (active_styles.empty())
        active_styles.push_back(0);

    s_clusters.clear();
    s_patch_to_cluster.assign(g_num_patches, -1);

    const float cell_size = 192.0f;
    std::vector<int> face_patch_ids;

    for (int f = 0; f < g_numfaces; f++)
    {
        patch_t* head = g_face_patches[f];
        if (!head)
            continue;

        face_patch_ids.clear();
        for (patch_t* p = head; p; p = p->next)
        {
            if (p->flags != ePatchFlagOutside && p->leafnum > 0)
                face_patch_ids.push_back((int)(p - g_patches));
        }
        if (face_patch_ids.empty())
            continue;

        const dplane_t* plane = getPlaneFromFaceNumber(f);
        int miptex = g_texinfo[g_dfaces[f].texinfo].miptex;
        float lpow = g_lightingconeinfo[miptex][0];
        float lscale = g_lightingconeinfo[miptex][1];
        bool ldiv = (lpow != 1.0f || lscale != 1.0f);

        // Compute spatial cell key per patch on this face so large faces split into ~192u clusters
        struct keyed_patch { int key; int pid; };
        std::vector<keyed_patch> kp;
        kp.reserve(face_patch_ids.size());
        vec3_t fmin = { 1e9f, 1e9f, 1e9f };
        for (int pid : face_patch_ids)
        {
            const vec_t* o = g_patches[pid].origin;
            for (int a = 0; a < 3; a++)
                if (o[a] < fmin[a]) fmin[a] = o[a];
        }
        for (int pid : face_patch_ids)
        {
            const vec_t* o = g_patches[pid].origin;
            int gx = (int)((o[0] - fmin[0]) / cell_size);
            int gy = (int)((o[1] - fmin[1]) / cell_size);
            int gz = (int)((o[2] - fmin[2]) / cell_size);
            int key = (gx * 73856093) ^ (gy * 19349663) ^ (gz * 83492791);
            kp.push_back({ key, pid });
        }
        if (kp.size() > 1)
        {
            std::sort(kp.begin(), kp.end(), [](const keyed_patch& a, const keyed_patch& b) {
                return a.key < b.key;
            });
        }

        size_t start = 0;
        while (start < kp.size())
        {
            size_t end = start + 1;
            while (end < kp.size() && kp[end].key == kp[start].key)
                end++;

            rad_cluster_t C;
            memset(&C, 0, sizeof(C));
            VectorCopy(plane->normal, C.normal);
            C.facenum = f;
            C.lighting_power = lpow;
            C.lighting_scale = lscale;
            C.lighting_diversify = ldiv;

            double sum_area = 0.0;
            double cx = 0.0, cy = 0.0, cz = 0.0;
            double exp_sum = 0.0;
            double dr = 0.0, dg = 0.0, db = 0.0;
            double tr = 0.0, tg = 0.0, tb = 0.0;
            double rr = 0.0, rg = 0.0, rb = 0.0;

            int cid = (int)s_clusters.size();
            for (size_t k = start; k < end; k++)
            {
                int pid = kp[k].pid;
                const patch_t* p = &g_patches[pid];
                double a = (p->area > 0.0f) ? (double)p->area : 1.0;
                sum_area += a;
                cx += p->origin[0] * a;
                cy += p->origin[1] * a;
                cz += p->origin[2] * a;
                exp_sum += p->exposure * a;
                if (p->directstyle[0] == 0)
                {
                    dr += p->directlight[0][0] * a;
                    dg += p->directlight[0][1] * a;
                    db += p->directlight[0][2] * a;
                }
                if (p->totalstyle[0] == 0)
                {
                    tr += p->totallight[0][0] * a;
                    tg += p->totallight[0][1] * a;
                    tb += p->totallight[0][2] * a;
                }
                rr += p->bouncereflectivity[0] * a;
                rg += p->bouncereflectivity[1] * a;
                rb += p->bouncereflectivity[2] * a;
                s_patch_to_cluster[pid] = cid;
            }

            double inv_a = (sum_area > 0.0) ? (1.0 / sum_area) : 1.0;
            float mean_x = (float)(cx * inv_a);
            float mean_y = (float)(cy * inv_a);
            float mean_z = (float)(cz * inv_a);

            // Snap cluster origin to nearest member patch origin (guaranteed valid empty space)
            int best_pid = kp[start].pid;
            float best_d2 = 1e30f;
            for (size_t k = start; k < end; k++)
            {
                int pid = kp[k].pid;
                const vec_t* o = g_patches[pid].origin;
                float dx = o[0] - mean_x, dy = o[1] - mean_y, dz = o[2] - mean_z;
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 < best_d2)
                {
                    best_d2 = d2;
                    best_pid = pid;
                }
            }

            VectorCopy(g_patches[best_pid].origin, C.origin);
            C.leafnum = g_patches[best_pid].leafnum;
            C.translucent_b = g_patches[best_pid].translucent_b;
            VectorCopy(g_patches[best_pid].translucent_v, C.translucent_v);
            C.plane_dist = DotProduct(C.origin, C.normal);
            C.area = (float)sum_area;
            C.exposure = (float)(exp_sum * inv_a);
            C.direct[0] = (float)(dr * inv_a);
            C.direct[1] = (float)(dg * inv_a);
            C.direct[2] = (float)(db * inv_a);
            C.init_total[0] = (float)(tr * inv_a);
            C.init_total[1] = (float)(tg * inv_a);
            C.init_total[2] = (float)(tb * inv_a);
            C.reflect[0] = (float)(rr * inv_a);
            C.reflect[1] = (float)(rg * inv_a);
            C.reflect[2] = (float)(rb * inv_a);
            s_clusters.push_back(C);

            start = end;
        }
    }

    const int nclusters = (int)s_clusters.size();
    const int visleafs = g_dmodels[0].visleafs;
    s_leaf_clusters.assign(visleafs + 1, std::vector<int>());
    for (int ci = 0; ci < nclusters; ci++)
    {
        int ln = s_clusters[ci].leafnum;
        if (ln > 0 && ln <= visleafs)
            s_leaf_clusters[ln].push_back(ci);
    }

    s_cluster_transfers.assign(nclusters, std::vector<cluster_transfer_t>());
    NamedRunThreadsOn(nclusters, g_estimate, BuildClusterTransfersWorker);

    // Run bounces on clusters for each active light style (transfers are shared)
    s_cl_emit_r.resize(nclusters);
    s_cl_emit_g.resize(nclusters);
    s_cl_emit_b.resize(nclusters);
    s_cl_total_r.resize(nclusters);
    s_cl_total_g.resize(nclusters);
    s_cl_total_b.resize(nclusters);
    s_cl_next_r.resize(nclusters);
    s_cl_next_g.resize(nclusters);
    s_cl_next_b.resize(nclusters);

    std::vector<float> cl_dir_r(nclusters), cl_dir_g(nclusters), cl_dir_b(nclusters);
    std::vector<float> cl_init_r(nclusters), cl_init_g(nclusters), cl_init_b(nclusters);
    std::vector<float> prev_r(nclusters), prev_g(nclusters), prev_b(nclusters);
    std::vector<float> delta_r(nclusters), delta_g(nclusters), delta_b(nclusters);
    std::vector<float> smooth_r(nclusters), smooth_g(nclusters), smooth_b(nclusters);

    // Precompute coplanar neighbor list once for smoothing across all styles
    struct smooth_nbr_t { int cj; float w; };
    std::vector<std::vector<smooth_nbr_t>> smooth_nbrs(nclusters);
    const float smooth_r2 = 224.0f * 224.0f;
    for (int ci = 0; ci < nclusters; ci++)
    {
        const rad_cluster_t& C1 = s_clusters[ci];
        for (int cj = 0; cj < nclusters; cj++)
        {
            if (cj == ci) continue;
            const rad_cluster_t& C2 = s_clusters[cj];
            if (DotProduct(C1.normal, C2.normal) < 0.99f) continue;
            if (fabsf(C1.plane_dist - C2.plane_dist) > 2.0f) continue;
            float dx = C2.origin[0] - C1.origin[0];
            float dy = C2.origin[1] - C1.origin[1];
            float dz = C2.origin[2] - C1.origin[2];
            float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 >= smooth_r2) continue;
            if (TestLine(C1.origin, C2.origin) != CONTENTS_EMPTY) continue;
            smooth_nbrs[ci].push_back({ cj, (1.0f - sqrtf(d2) / 224.0f) * 0.65f });
        }
    }

    for (unsigned char st : active_styles)
    {
        if (st == 0)
        {
            for (int ci = 0; ci < nclusters; ci++)
            {
                cl_dir_r[ci] = s_clusters[ci].direct[0];
                cl_dir_g[ci] = s_clusters[ci].direct[1];
                cl_dir_b[ci] = s_clusters[ci].direct[2];
                cl_init_r[ci] = s_clusters[ci].init_total[0];
                cl_init_g[ci] = s_clusters[ci].init_total[1];
                cl_init_b[ci] = s_clusters[ci].init_total[2];
            }
        }
        else
        {
            std::vector<double> dr(nclusters, 0.0), dg(nclusters, 0.0), db(nclusters, 0.0);
            std::vector<double> tr(nclusters, 0.0), tg(nclusters, 0.0), tb(nclusters, 0.0);
            for (unsigned i = 0; i < g_num_patches; i++)
            {
                int cid = s_patch_to_cluster[i];
                if (cid < 0) continue;
                const patch_t* p = &g_patches[i];
                double a = (p->area > 0.0f) ? (double)p->area : 1.0;
                for (int m = 0; m < MAXLIGHTMAPS && p->directstyle[m] != 255; m++)
                {
                    if (p->directstyle[m] == st)
                    {
                        dr[cid] += p->directlight[m][0] * a;
                        dg[cid] += p->directlight[m][1] * a;
                        db[cid] += p->directlight[m][2] * a;
                        break;
                    }
                }
                for (int m = 0; m < MAXLIGHTMAPS && p->totalstyle[m] != 255; m++)
                {
                    if (p->totalstyle[m] == st)
                    {
                        tr[cid] += p->totallight[m][0] * a;
                        tg[cid] += p->totallight[m][1] * a;
                        tb[cid] += p->totallight[m][2] * a;
                        break;
                    }
                }
            }
            for (int ci = 0; ci < nclusters; ci++)
            {
                double inv_a = (s_clusters[ci].area > 0.0f) ? (1.0 / (double)s_clusters[ci].area) : 1.0;
                cl_dir_r[ci] = (float)(dr[ci] * inv_a);
                cl_dir_g[ci] = (float)(dg[ci] * inv_a);
                cl_dir_b[ci] = (float)(db[ci] * inv_a);
                cl_init_r[ci] = (float)(tr[ci] * inv_a);
                cl_init_g[ci] = (float)(tg[ci] * inv_a);
                cl_init_b[ci] = (float)(tb[ci] * inv_a);
            }
        }

        for (int ci = 0; ci < nclusters; ci++)
        {
            s_cl_total_r[ci] = cl_init_r[ci];
            s_cl_total_g[ci] = cl_init_g[ci];
            s_cl_total_b[ci] = cl_init_b[ci];
            prev_r[ci] = cl_init_r[ci];
            prev_g[ci] = cl_init_g[ci];
            prev_b[ci] = cl_init_b[ci];
        }

        for (unsigned b = 0; b < g_numbounce; b++)
        {
            for (int ci = 0; ci < nclusters; ci++)
            {
                const rad_cluster_t& C = s_clusters[ci];
                s_cl_emit_r[ci] = (cl_dir_r[ci] + prev_r[ci]) * C.reflect[0];
                s_cl_emit_g[ci] = (cl_dir_g[ci] + prev_g[ci]) * C.reflect[1];
                s_cl_emit_b[ci] = (cl_dir_b[ci] + prev_b[ci]) * C.reflect[2];
            }
            NamedRunThreadsOn(nclusters, g_estimate, BounceClustersWorker);
            prev_r.swap(s_cl_next_r);
            prev_g.swap(s_cl_next_g);
            prev_b.swap(s_cl_next_b);
        }

        for (int ci = 0; ci < nclusters; ci++)
        {
            delta_r[ci] = prev_r[ci] - cl_init_r[ci];
            delta_g[ci] = prev_g[ci] - cl_init_g[ci];
            delta_b[ci] = prev_b[ci] - cl_init_b[ci];
        }
        for (int ci = 0; ci < nclusters; ci++)
        {
            float wsum = 1.0f;
            float sr = delta_r[ci], sg = delta_g[ci], sb = delta_b[ci];
            for (const auto& nb : smooth_nbrs[ci])
            {
                wsum += nb.w;
                sr += nb.w * delta_r[nb.cj];
                sg += nb.w * delta_g[nb.cj];
                sb += nb.w * delta_b[nb.cj];
            }
            float inv_w = 1.0f / wsum;
            smooth_r[ci] = sr * inv_w;
            smooth_g[ci] = sg * inv_w;
            smooth_b[ci] = sb * inv_w;
        }

        for (unsigned i = 0; i < g_num_patches; i++)
        {
            int cid = s_patch_to_cluster[i];
            if (cid < 0)
                continue;
            float dr = smooth_r[cid];
            float dg = smooth_g[cid];
            float db = smooth_b[cid];
            if (dr < 1e-4f && dg < 1e-4f && db < 1e-4f)
                continue;
            patch_t* p = &g_patches[i];
            int slot = -1;
            for (int m = 0; m < MAXLIGHTMAPS; m++)
            {
                if (p->totalstyle[m] == st)
                {
                    slot = m;
                    break;
                }
                if (p->totalstyle[m] == 255)
                {
                    p->totalstyle[m] = st;
                    p->totallight[m][0] = 0.0f;
                    p->totallight[m][1] = 0.0f;
                    p->totallight[m][2] = 0.0f;
                    slot = m;
                    break;
                }
            }
            if (slot >= 0)
            {
                p->totallight[slot][0] += dr;
                p->totallight[slot][1] += dg;
                p->totallight[slot][2] += db;
            }
        }
    }

    std::vector<rad_cluster_t>().swap(s_clusters);
    std::vector<int>().swap(s_patch_to_cluster);
    std::vector<std::vector<int>>().swap(s_leaf_clusters);
    std::vector<std::vector<cluster_transfer_t>>().swap(s_cluster_transfers);
    return true;
}

static void     BounceLight()
{
    unsigned        i;
    char            name[64];

    unsigned        j; //LRC

    for (i = 0; i < g_num_patches; i++)
    {
		patch_t *patch = &g_patches[i];
		for (j = 0; j < MAXLIGHTMAPS && patch->totalstyle[j] != 255; j++)
		{
			VectorCopy (patch->totallight[j], emitlight[i][j]);
		}
    }

#ifdef SDHLT_GPU
    gpu_bounce_state_t gpu_bounce_state;
#endif
    bool gpu_bounces = false;
#ifdef SDHLT_GPU
    gpu_bounces = PrepareGpuBounce(gpu_bounce_state);
    if (gpu_bounces)
        Log("GPU bounces: style-0 accumulation enabled (%s)\n",
            rad::gpu::device_name().c_str());
    else if (g_gpu && g_gpu_transfers && g_numbounce > 1)
        Log("GPU bounces: CPU fallback for multi-bounce determinism\n");
#endif

    const bool fast_bounce = CanUseFastBounce();
    for (i = 0; i < g_numbounce; i++)
    {
        Log("Bounce %u ", i + 1);
#ifdef SDHLT_GPU
	if(gpu_bounces && RunGpuBounce(gpu_bounce_state))
	{
		// RunGpuBounce performed the style selection and CollectLight.
	}
	else
#endif
	{
		gpu_bounces = false;
	if(g_rgb_transfers)
	       	{NamedRunThreadsOn(g_num_patches, g_estimate, GatherRGBLight);}
        else if (fast_bounce)
        {
            PrepareFastBounceEmit();
            NamedRunThreadsOn(g_num_patches, g_estimate, GatherLightFast);
        }
        else
        	{
			PrepareBounceEmitters ();
			NamedRunThreadsOn(g_num_patches, g_estimate, GatherLight);
		}
        CollectLight();
	}

        if (g_dumppatches)
        {
            sprintf(name, "bounce%u.txt", i);
            WriteWorld(name);
        }
    }
	for (i = 0; i < g_num_patches; i++)
	{
		patch_t *patch = &g_patches[i];
		for (j = 0; j < MAXLIGHTMAPS && patch->totalstyle[j] != 255; j++)
		{
			VectorCopy (emitlight[i][j], patch->totallight[j]);
		}
	}
}

// =====================================================================================
//  CheckMaxPatches
// =====================================================================================
static void     CheckMaxPatches()
{
    // -vismatrix auto: the plain bit matrix answers each patch pair with one
    // bit test instead of a search, which cut MakeScales from 14 s to 3.4 s on
    // ze_elysium with the same output. It costs (n+1)^2/16 bytes, so it is only
    // taken when that stays small; past it, sparse, as before.
    if (g_method_auto)
    {
        const double bytes = ((double)g_num_patches + 1) * ((double)g_num_patches + 1) / 16.0;
        // The GPU only computes transfer factors for the sparse matrix. That
        // beat the plain matrix on the CPU on ze_elysium_b1 (43.376 patches, by
        // 3.2 s) and loses on smaller maps: fp_squidgame_thno (20.623) 3.5 s
        // against 1.2 s, guard (8.647) 2.1 s against 0.6 s. The plain matrix
        // stays the choice below GPU_SPARSE_MIN_PATCHES.
        const bool gpu_sparse = g_gpu && g_gpu_transfers && !g_rgb_transfers && g_num_patches >= GPU_SPARSE_MIN_PATCHES;
        const bool normal = !gpu_sparse && g_num_patches < MAX_VISMATRIX_PATCHES && bytes <= VISMATRIX_AUTO_MAX_BYTES;
        g_method = normal ? eMethodVismatrix : eMethodSparseVismatrix;
        Log("vismatrix auto: %d patches, plain matrix %.0f MB -> %s%s\n",
            g_num_patches, bytes / (1024.0 * 1024.0), normal ? "normal" : "sparse",
            gpu_sparse ? " (GPU transfers)" : "");
    }
    switch (g_method)
    {
    case eMethodVismatrix:
        hlassume(g_num_patches < MAX_VISMATRIX_PATCHES, assume_MAX_PATCHES); // should use "<=" instead. --vluzacn
        break;
    case eMethodSparseVismatrix:
        hlassume(g_num_patches < MAX_SPARSE_VISMATRIX_PATCHES, assume_MAX_PATCHES);
        break;
    case eMethodNoVismatrix:
        hlassume(g_num_patches < MAX_PATCHES, assume_MAX_PATCHES);
        break;
    }
}

// =====================================================================================
//  MakeScalesStub
// =====================================================================================
static void     MakeScalesStub()
{
    switch (g_method)
    {
    case eMethodVismatrix:
        MakeScalesVismatrix();
        break;
    case eMethodSparseVismatrix:
        MakeScalesSparseVismatrix();
        break;
    case eMethodNoVismatrix:
        MakeScalesNoVismatrix();
        break;
    }
}

// =====================================================================================
//  FreeTransfers
// =====================================================================================
static void     FreeTransfers()
{
    unsigned        x;
    patch_t*        patch = g_patches;

    for (x = 0; x < g_num_patches; x++, patch++)
    {
        if (patch->tData)
        {
            FreeBlock(patch->tData);
            patch->tData = NULL;
        }
        if (patch->tRGBData)
        {
            FreeBlock(patch->tRGBData);
            patch->tRGBData = NULL;
        }
        if (patch->tIndex)
        {
            FreeBlock(patch->tIndex);
            patch->tIndex = NULL;
        }
    }
}

static void ExtendLightmapBuffer ()
{
	int maxsize;
	int i;
	int j;
	int ofs;
	dface_t *f;

	maxsize = 0;
	for (i = 0; i < g_numfaces; i++)
	{
		f = &g_dfaces[i];
		if (f->lightofs >= 0)
		{
			ofs = f->lightofs;
			for (j = 0; j < MAXLIGHTMAPS && f->styles[j] != 255; j++)
			{
				ofs += (MAX_SURFACE_EXTENT + 1) * (MAX_SURFACE_EXTENT + 1) * 3;
			}
			if (ofs > maxsize)
			{
				maxsize = ofs;
			}
		}
	}
	if (maxsize >= g_lightdatasize)
	{
		hlassume (maxsize <= g_max_map_lightdata, assume_MAX_MAP_LIGHTING);
		memset (&g_dlightdata[g_lightdatasize], 0, maxsize - g_lightdatasize);
		g_lightdatasize = maxsize;
	}
}

// =====================================================================================
//  RadWorld
// =====================================================================================
static void     RadWorld()
{
    unsigned        i;
    unsigned        j;

	// Before anything expensive: a map that overflows the engine's lightmap
	// atlas will not load no matter how good the lighting is, and finding that
	// out after a 40 minute RAD helps nobody. Costs milliseconds.
	if (!g_noallocblockcheck)
	{
		int pages = 0;
		if (CheckAllocBlockBudget (&pages))
		{
			Error ("Lightmap atlas overflow: %d of %d pages used.\n"
				   "The engine would abort this map with \"AllocBlock: full\".\n"
				   "Fix the textures listed above, or pass -noallocblockcheck to compile anyway.",
				   pages, MAX_ALLOCBLOCK_PAGES);
		}
	}

    double pt0 = I_FloatTime();
    MakeBackplanes();
    MakeParents(0, -1);
    MakeTnodes(&g_dmodels[0]);
	CreateOpaqueNodes();
	LoadOpaqueEntities();
	BuildOpaqueBounds();
	BuildSkyLeafList();
    double pt1 = I_FloatTime();

    // turn each face into a single patch
    MakePatches();
    double pt2 = I_FloatTime();
	if (g_drawpatch)
	{
		char name[_MAX_PATH+20];
		sprintf (name, "%s_patch.pts", g_Mapname);
		Log ("Writing '%s' ...\n", name);
		FILE *f;
		f = fopen(name, "w");
		if (f)
		{
			const int pos_count = 15;
			const vec3_t pos[pos_count] = {{0,0,0},{1,0,0},{0,1,0},{-1,0,0},{0,-1,0},{1,0,0},{0,0,1},{-1,0,0},{0,0,-1},{0,-1,0},{0,0,1},{0,1,0},{0,0,-1},{1,0,0},{0,0,0}};
			int j, k;
			patch_t *patch;
			vec3_t v;
			for (j = 0, patch = g_patches; j < g_num_patches; j++, patch++)
			{
				if (patch->flags == ePatchFlagOutside)
					continue;
				VectorCopy (patch->origin, v);
				for (k = 0; k < pos_count; ++k)
					fprintf (f, "%g %g %g\n", v[0]+pos[k][0], v[1]+pos[k][1], v[2]+pos[k][2]);
			}
			fclose(f);
			Log ("OK.\n");
		}
		else
			Log ("Error.\n");
	}
    CheckMaxPatches();                                     // Check here for exceeding max patches, to prevent a lot of work from occuring before an error occurs
    SortPatches();                                         // Makes the runs in the Transfer Compression really good
    PairEdges();
    double pt3 = I_FloatTime();
	if (g_drawedge)
	{
		char name[_MAX_PATH+20];
		sprintf (name, "%s_edge.pts", g_Mapname);
		Log ("Writing '%s' ...\n", name);
		FILE *f;
		f = fopen(name, "w");
		if (f)
		{
			const int pos_count = 15;
			const vec3_t pos[pos_count] = {{0,0,0},{1,0,0},{0,1,0},{-1,0,0},{0,-1,0},{1,0,0},{0,0,1},{-1,0,0},{0,0,-1},{0,-1,0},{0,0,1},{0,1,0},{0,0,-1},{1,0,0},{0,0,0}};
			int j, k;
			edgeshare_t *es;
			vec3_t v;
			for (j = 0, es = g_edgeshare; j < MAX_MAP_EDGES; j++, es++)
			{
				if (es->smooth)
				{
					int v0 = g_dedges[j].v[0], v1 = g_dedges[j].v[1];
					VectorAdd (g_dvertexes[v0].point, g_dvertexes[v1].point, v);
					VectorScale (v, 0.5, v);
					VectorAdd (v, es->interface_normal, v);
					VectorAdd (v, g_face_offset[es->faces[0] - g_dfaces], v);
					for (k = 0; k < pos_count; ++k)
						fprintf (f, "%g %g %g\n", v[0]+pos[k][0], v[1]+pos[k][1], v[2]+pos[k][2]);
				}
			}
			fclose(f);
			Log ("OK.\n");
		}
		else
			Log ("Error.\n");
	}

	BuildDiffuseNormals ();
    // create directlights out of g_patches and lights
    CreateDirectLights();
	LoadStudioModels(); //seedee
    double pt4 = I_FloatTime();
    if (g_profile)
        Log("[PROF] Setup=%.3fs MakePatches=%.3fs Sort+PairEdges=%.3fs DirectLights=%.3fs\n",
            pt1 - pt0, pt2 - pt1, pt3 - pt2, pt4 - pt3);
    Log("\n");
	
	// generate a position map for each face
	NamedRunThreadsOnIndividual(g_numfaces, g_estimate, FindFacePositions);

    // build initial facelights
	//
	// -gpu drives the phase itself: it walks the faces in chunks, runs the
	// first half of BuildFacelights for a chunk (sample placement, phong
	// normals, PVS, and the gather calls recorded rather than traced),
	// dispatches that chunk's calls in one go, then runs the second half with
	// the answers in hand. No face's work happens twice. If anything about the
	// map is outside what the kernel implements it declines, and this is the
	// ordinary CPU pass.
    if (g_workbench)
    {
        WorkBenchInit(g_numfaces);
    }
	if (!(g_gpu && g_gpu_gather && GpuBuildFacelights()))
	{
		NamedRunThreadsOnIndividual(g_numfaces, g_estimate, BuildFacelights);
	}
    if (g_workbench)
    {
        WorkBenchReport("BuildFacelights");
    }

    // Here and not later: the sky rays have all been cast by now, and the
    // tnodes they need are still alive.
    if (g_raybench)
    {
        RayBenchRun();
    }

	FreePositionMaps ();

    // free up the direct lights now that we have facelights
    DeleteDirectLights();

    if (g_numbounce > 0)
    {
        if (!RunClusteredRadiosity())
        {
        // build transfer lists
        MakeScalesStub();

		// these arrays are only used in CollectLight, GatherLight and BounceLight
		emitlight = (vec3_t (*)[MAXLIGHTMAPS])AllocBlock ((g_num_patches + 1) * sizeof (vec3_t [MAXLIGHTMAPS]));
		addlight = (vec3_t (*)[MAXLIGHTMAPS])AllocBlock ((g_num_patches + 1) * sizeof (vec3_t [MAXLIGHTMAPS]));
		newstyles = (unsigned char (*)[MAXLIGHTMAPS])AllocBlock ((g_num_patches + 1) * sizeof (unsigned char [MAXLIGHTMAPS]));
		g_bounce_emitters = (bounce_emitter_t *)AllocBlock ((g_num_patches + 1) * sizeof (bounce_emitter_t));
        // spread light around
        BounceLight();

		FreeBlock (emitlight);
		emitlight = NULL;
		FreeBlock (addlight);
		addlight = NULL;
		FreeBlock (newstyles);
		newstyles = NULL;
		FreeBlock (g_bounce_emitters);
		g_bounce_emitters = NULL;
        }
    }

    FreeTransfers();
	FreeStyleArrays ();
	
	// Fast face-patch IDW in AddPatchLights does not need Delaunay triangulations.
	// NamedRunThreadsOnIndividual (g_numfaces, g_estimate, CreateTriangulations);

    // blend bounced light into direct light and save
    PrecompLightmapOffsets();


	ScaleDirectLights ();

	{

		CreateFacelightDependencyList ();

		if (g_workbench)
		{
			WorkBenchInit (g_numfaces);
		}
		NamedRunThreadsOnIndividual (g_numfaces, g_estimate, AddPatchLights);
		if (g_workbench)
		{
			WorkBenchReport ("AddPatchLights");
		}

		FreeFacelightDependencyList ();
	}

	// FreeTriangulations ();

    NamedRunThreadsOnIndividual(g_numfaces, g_estimate, FinalLightFace);
	if (g_maxdiscardedlight > 0.01)
	{
		Verbose ("Maximum brightness loss (too many light styles on a face) = %f @(%f, %f, %f)\n", g_maxdiscardedlight, g_maxdiscardedpos[0], g_maxdiscardedpos[1], g_maxdiscardedpos[2]);
	}
    double pt5 = I_FloatTime();
	MdlLightHack ();
	ReduceLightmap();
    double pt6 = I_FloatTime();
    if (g_profile)
        Log("[PROF] ReduceLightmap=%.3fs\n", pt6 - pt5);
	if (g_lightdatasize == 0)
	{
		g_lightdatasize = 1;
		g_dlightdata[0] = 0;
	}
	ExtendLightmapBuffer (); // expand the size of lightdata array (for a few KB) to ensure that game engine reads within its valid range
}

// =====================================================================================
//  Usage
// =====================================================================================
// =====================================================================================
//  FinalizeAOColor
//      FinalLightFace scales and gamma corrects the samples CalcLightmap blends the AO
//      color into; pre-invert that so -aocolor is the color that ends up in the map.
// =====================================================================================
static void     FinalizeAOColor()
{
	for (int x = 0; x < 3; x++)
	{
		vec_t gamma = g_colour_qgamma[x];
		vec_t scale = g_colour_lightscale[x] * g_direct_scale; // direct light is scaled by dscale before the gamma
		if (gamma > 0.0 && scale > 0.0)
		{
			g_ao_color_linear[x] = (vec_t)(256.0 * pow (qmin (g_ao_color[x], 255.0f) / 256.0, 1.0 / gamma) / scale);
		}
		else
		{
			g_ao_color_linear[x] = g_ao_color[x];
		}
	}
	if (g_limitthreshold >= 0.0 && g_limitthreshold < 255.0)
	{
		for (int x = 0; x < 3; x++)
		{
			if (g_ao_color[x] > g_limitthreshold)
			{
				Warning ("ao color %g %g %g exceeds light limit threshold %g and will be capped.",
					(double)g_ao_color[0], (double)g_ao_color[1], (double)g_ao_color[2], (double)g_limitthreshold);
				break;
			}
		}
	}
	if (g_minlight > 0)
	{
		for (int x = 0; x < 3; x++)
		{
			if (g_ao_color[x] > 0.0 && g_ao_color[x] < g_minlight)
			{
				Warning ("ao color %g %g %g is below minimum final light %d and will be raised.",
					(double)g_ao_color[0], (double)g_ao_color[1], (double)g_ao_color[2], (int)g_minlight);
				break;
			}
		}
	}
}

static void     Usage()
{
    Banner();

    Log("\n-= %s Options =-\n\n", g_Program);
	Log("    -console #      : Set to 0 to turn off the pop-up console (default is 1)\n");
	Log("    -lang file      : localization file\n");
	Log("    -waddir folder  : Search this folder for wad files.\n");
	Log("    -fast           : Fast rad\n");
	Log("    -vismatrix value: Set vismatrix method to normal, sparse, off, or auto\n");
	Log("                       (auto: normal when it needs at most 512 MB, else sparse).\n");
	Log("    -pre25          : Optimize compile for pre-Half-Life 25th anniversary update.\n");
    Log("    -extra          : Improve lighting quality by doing 9 point oversampling\n");
    Log("    -bounce #       : Set number of radiosity bounces\n");
    Log("    -ambient r g b  : Set ambient world light (0.0 to 1.0, r g b)\n");
    Log("    -limiter #      : Set light clipping threshold (-1=None)\n");
    Log("    -circus         : Enable 'circus' mode for locating unlit lightmaps\n");
	Log("    -nospread       : Disable sunlight spread angles for this compile\n");
    Log("    -nopaque        : Disable the opaque zhlt_lightflags for this compile\n\n");
	Log("    -nostudioshadow : Disable opaque studiomodels, ignore zhlt_studioshadow for this compile\n");
	Log("    -studioshadowall : Every point entity with a .mdl casts shadows (zhlt_studioshadow 0 opts out)\n");
	Log("    -nostudiolightspot : Let a model shadow the lightmap texel the game lights it from\n");
	Log("    -moddir folder  : Game mod folder (e.g. Half-Life/cstrike) to read .mdl files from\n\n");
	Log("    -pcf #          : Shadow taps per axis for soft shadow edges (1 = off, up to %d; cost grows with #^2)\n", MAX_PCF);
	Log("    -blurclamp #    : Keep blurred light from bleeding into thin shadows (0 = off, up to 1)\n");
	Log("    -ao             : Enable ray-traced ambient occlusion\n");
	Log("    -aoscale #      : AO trace distance in units (%.0f to %.0f, default %.0f)\n", (double)MIN_AO_SCALE, (double)MAX_AO_SCALE, (double)DEFAULT_AO_SCALE);
	Log("    -aogain #       : AO falloff exponent (%.3f to %.0f, default 1)\n", (double)MIN_AO_GAIN, (double)MAX_AO_GAIN);
	Log("    -aolevel #      : AO rays per sample: 1 = 6, 2 = 18, 3 = 66, 4 = 258, 5 = 1026 (default %d)\n", DEFAULT_AO_LEVEL);
	Log("    -aominweight #  : Skip AO rays below this fraction of the mean weight (0 to 0.1)\n");
	Log("    -aoopacity #    : AO strength (0 to 1)\n");
	Log("    -aocolor r g b  : AO tint color (0 to 255, r g b)\n");
	Log("    -aoall          : AO darkens all light, texlights and bounces included (implies -ao)\n");
	Log("    -lightskip #    : Skip the shadow ray of a light adding less than # (default %g; 0 = trace all)\n\n", (double)DEFAULT_LIGHTSKIP);
	Log("    -noallocblockcheck: Compile even when the map overflows the engine's lightmap atlas\n");
	Log("    -gpu            : Force compatible gather and transfer work onto Vulkan\n");
	Log("    -gpuauto        : Use Vulkan only when the phase workload is large enough\n");
	Log("    -gpu-gather     : Enable only the direct-light gather GPU phase\n");
	Log("    -gpu-transfers  : Enable only the Sparse form-factor GPU phase\n");
	Log("    -nogpu-gather   : Disable gather when combined with -gpu or -gpuauto\n");
	Log("    -nogpu-transfers: Disable transfers when combined with -gpu or -gpuauto\n");
	Log("    -gpuadapter #   : Pick the Vulkan device by index instead of automatically\n");
    Log("    -smooth #       : Set smoothing threshold for blending (in degrees)\n");
	Log("    -smooth2 #      : Set smoothing threshold between different textures\n");
    Log("    -chop #         : Set radiosity patch size for normal textures\n");
    Log("    -texchop #      : Set radiosity patch size for texture light faces\n\n");
    Log("    -notexscale     : Do not scale radiosity patches with texture scale\n");
    Log("    -coring #       : Set lighting threshold before blackness\n");
    Log("    -dlight #       : Set direct lighting threshold\n");
    Log("    -nolerp         : Disable radiosity interpolation, nearest point instead\n\n");
    Log("    -fade #         : Set global fade (larger values = shorter lights)\n");
	Log("    -texlightgap #  : Set global gap distance for texlights\n");
    Log("    -scale #        : Set global light scaling value\n");
    Log("    -gamma #        : Set global gamma value\n\n");
    Log("    -sky #          : Set ambient sunlight contribution in the shade outside\n");
    Log("    -lights file    : Manually specify a lights.rad file to use\n");
    Log("    -noskyfix       : Disable light_environment being global\n");
    Log("    -incremental    : Use or create an incremental transfer list file\n\n");
    Log("    -dump           : Dumps light patches to a file for hlrad debugging info\n\n");
    Log("    -texdata #      : Alter maximum texture memory limit (in kb)\n");
    Log("    -lightdata #    : Alter maximum lighting memory limit (in kb)\n"); //lightdata
    Log("    -chart          : display bsp statitics\n");
    Log("    -profile         : report where RAD spends its time\n");
    Log("    -low | -high    : run program an altered priority level\n");
    Log("    -nolog          : Do not generate the compile logfiles\n");
    Log("    -threads #      : manually specify the number of threads to run\n");
#ifdef SYSTEM_WIN32
    Log("    -estimate       : display estimated time during compile\n");
#endif
#ifdef SYSTEM_POSIX
    Log("    -noestimate     : Do not display continuous compile time estimates\n");
#endif
    Log("    -verbose        : compile with verbose messages\n");
    Log("    -noinfo         : Do not show tool configuration information\n");
    Log("    -dev #          : compile with developer message\n\n");

    // ------------------------------------------------------------------------
    // Changes by Adam Foster - afoster@compsoc.man.ac.uk

    // AJM: we dont need this extra crap
    //Log("-= Unofficial features added by Adam Foster (afoster@compsoc.man.ac.uk) =-\n\n");
    Log("   -colourgamma r g b  : Sets different gamma values for r, g, b\n" );
    Log("   -colourscale r g b  : Sets different lightscale values for r, g ,b\n" );
    Log("   -colourjitter r g b : Adds noise, independent colours, for dithering\n");
    Log("   -jitter r g b       : Adds noise, monochromatic, for dithering\n");
    //Log("-= End of unofficial features! =-\n\n" );

    // ------------------------------------------------------------------------  
    
    Log("   -customshadowwithbounce : Enables custom shadows with bounce light\n");
    Log("   -rgbtransfers           : Enables RGB Transfers (for custom shadows)\n\n");

	Log("   -minlight #    : Minimum final light (integer from 0 to 255)\n");
	{
		int i;
	Log("   -compress #    : compress tranfer (");
		for (i=0; i<float_type_count; i++)
			Log (" %d=%s", i, float_type_string[i]);
		Log(" )\n");
	Log("   -rgbcompress # : compress rgbtranfer (");
		for (i=0; i<vector_type_count; i++)
			Log (" %d=%s", i, vector_type_string[i]);
		Log(" )\n");
	}
	Log("   -softsky #     : Smooth skylight.(0=off 1=on)\n");
    Log("   -skylevel #    : Skylight sampling level, 4-8. Higher is smoother and much slower\n");
	Log("   -depth #       : Thickness of translucent objects.\n");
	Log("   -blockopaque # : Remove the black areas around opaque entities.(0=off 1=on)\n");
	Log("   -notextures    : Don't load textures.\n");
	Log("   -texreflectgamma # : Gamma that relates reflectivity to texture color bits.\n");
	Log("   -texreflectscale # : Reflectivity for 255-white texture.\n");
	Log("   -blur #        : Enlarge lightmap sample to blur the lightmap.\n");
	Log("   -noemitterrange: Don't fix pointy texlights.\n");
	Log("   -nobleedfix    : Don't fix wall bleeding problem for large blur value.\n");
	Log("   -drawpatch     : Export light patch positions to file 'mapname_patch.pts'.\n");
	Log("   -drawsample x y z r    : Export light sample positions in an area to file 'mapname_sample.pts'.\n");
	Log("   -drawedge      : Export smooth edge positions to file 'mapname_edge.pts'.\n");
	Log("   -drawlerp      : Show bounce light triangulation status.\n");
	Log("   -drawnudge     : Show nudged samples.\n");
	Log("   -drawoverload  : Highlight fullbright spots\n");

    Log("    mapfile       : The mapfile to compile\n\n");

    exit(1);
}

// =====================================================================================
//  Settings
// =====================================================================================
// clamps once: qmin/qmax are macros and would read the option twice
static double AOClamp(const double value, const double lo, const double hi)
{
	return value < lo? lo: (value > hi? hi: value);
}

// value after an AO option, or the usage text if there is none
static const char* AOArg(int& i, const int argc, char** argv)
{
	if (i + 1 >= argc)
	{
		Usage ();
	}
	return argv[++i];
}

static void     Settings()
{
    char*           tmp;
    char            buf1[1024];
    char            buf2[1024];

    if (!g_info)
    {
        return;
    }

    Log("\n-= Current %s Settings =-\n", g_Program);
    Log("Name                | Setting             | Default\n"
        "--------------------|---------------------|-------------------------\n");

    // ZHLT Common Settings
    if (DEFAULT_NUMTHREADS == -1)
    {
        Log("threads              [ %17d ] [            Varies ]\n", g_numthreads);
    }
    else
    {
        Log("threads              [ %17d ] [ %17d ]\n", g_numthreads, DEFAULT_NUMTHREADS);
    }

    Log("verbose              [ %17s ] [ %17s ]\n", g_verbose ? "on" : "off", DEFAULT_VERBOSE ? "on" : "off");
    Log("log                  [ %17s ] [ %17s ]\n", g_log ? "on" : "off", DEFAULT_LOG ? "on" : "off");
    Log("developer            [ %17d ] [ %17d ]\n", g_developer, DEFAULT_DEVELOPER);
    Log("chart                [ %17s ] [ %17s ]\n", g_chart ? "on" : "off", DEFAULT_CHART ? "on" : "off");
    Log("estimate             [ %17s ] [ %17s ]\n", g_estimate ? "on" : "off", DEFAULT_ESTIMATE ? "on" : "off");
    Log("max texture memory   [ %17d ] [ %17d ]\n", g_max_map_miptex, DEFAULT_MAX_MAP_MIPTEX);
		Log("max lighting memory  [ %17d ] [ %17d ]\n", g_max_map_lightdata, DEFAULT_MAX_MAP_LIGHTDATA); //lightdata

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
    Log("priority             [ %17s ] [ %17s ]\n", tmp, "Normal");
    Log("\n");

	Log("fast rad             [ %17s ] [ %17s ]\n", g_fastmode? "on": "off", DEFAULT_FASTMODE? "on": "off");
	Log("pcf taps per axis    [ %17d ] [ %17d ]\n", g_pcf, DEFAULT_PCF);
	Log("blur bleed clamp     [ %17.3f ] [ %17.3f ]\n", (double)g_blurclamp_strength, (double)DEFAULT_BLURCLAMP_STRENGTH);
	Log("light skip below     [ %17.4f ] [ %17.4f ]\n", (double)g_lightskip, (double)DEFAULT_LIGHTSKIP);
	Log("ambient occlusion    [ %17s ] [ %17s ]\n", g_ao_enable? "on": "off", DEFAULT_AO_ENABLE? "on": "off");
	if (g_ao_enable)
	{
		Log("ao scale             [ %17.3f ] [ %17.3f ]\n", (double)g_ao_scale, (double)DEFAULT_AO_SCALE);
		Log("ao gain              [ %17.3f ] [ %17.3f ]\n", (double)g_ao_gain, (double)DEFAULT_AO_GAIN);
		Log("ao level             [ %17d ] [ %17d ]\n", g_ao_level, DEFAULT_AO_LEVEL);
		Log("ao min weight        [ %17.3f ] [ %17.3f ]\n", (double)g_ao_minweight, (double)DEFAULT_AO_MINWEIGHT);
		Log("ao opacity           [ %17.3f ] [ %17.3f ]\n", (double)g_ao_opacity, (double)DEFAULT_AO_OPACITY);
		Log("ao on all light      [ %17s ] [ %17s ]\n", g_ao_all? "on": "off", "off");
		Log("ao color             [ %5.1f %5.1f %5.1f ] [ %5.1f %5.1f %5.1f ]\n", (double)g_ao_color[0], (double)g_ao_color[1], (double)g_ao_color[2],
			(double)DEFAULT_AO_COLOR_RED, (double)DEFAULT_AO_COLOR_GREEN, (double)DEFAULT_AO_COLOR_BLUE);
	}
	if (g_gpu)
	{
		Log("gpu policy           [ %17s ] [ %17s ]\n", g_gpu_auto? "automatic": "forced", "off");
		Log("gpu gather           [ %17s ] [ %17s ]\n", g_gpu_gather? "on": "off", "off");
		Log("gpu transfers        [ %17s ] [ %17s ]\n", g_gpu_transfers? "on": "off", "off");
		Log("gpu device           [ %17s ] [ %17s ]\n",
            g_gpu_auto? "selected on demand": GpuDeviceDescription (), "CPU");
	}
	Log("vismatrix algorithm  [ %17s ] [ %17s ]\n",
		g_method == eMethodVismatrix? "Original": g_method == eMethodSparseVismatrix? "Sparse": g_method == eMethodNoVismatrix? "NoMatrix": "Unknown",
		DEFAULT_METHOD == eMethodVismatrix? "Original": DEFAULT_METHOD == eMethodSparseVismatrix? "Sparse": DEFAULT_METHOD == eMethodNoVismatrix? "NoMatrix": "Unknown"
		);
	Log("pre-25th anniversary [ %17s ] [ %17s ]\n", g_pre25update ? "on" : "off", DEFAULT_PRE25UPDATE ? "on" : "off");
    Log("oversampling (-extra)[ %17s ] [ %17s ]\n", g_extra ? "on" : "off", DEFAULT_EXTRA ? "on" : "off");
    Log("bounces              [ %17d ] [ %17d ]\n", g_numbounce, DEFAULT_BOUNCE);

    safe_snprintf(buf1, sizeof(buf1), "%1.3f %1.3f %1.3f", g_ambient[0], g_ambient[1], g_ambient[2]);
    safe_snprintf(buf2, sizeof(buf2), "%1.3f %1.3f %1.3f", DEFAULT_AMBIENT_RED, DEFAULT_AMBIENT_GREEN, DEFAULT_AMBIENT_BLUE);
    Log("ambient light        [ %17s ] [ %17s ]\n", buf1, buf2);
    safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_limitthreshold);
    safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_LIMITTHRESHOLD);
    Log("light limit threshold[ %17s ] [ %17s ]\n", g_limitthreshold >= 0 ? buf1 : "None", buf2);
    Log("circus mode          [ %17s ] [ %17s ]\n", g_circus ? "on" : "off", DEFAULT_CIRCUS ? "on" : "off");

    Log("\n");

    safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_smoothing_value);
    safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_SMOOTHING_VALUE);
    Log("smoothing threshold  [ %17s ] [ %17s ]\n", buf1, buf2);
	safe_snprintf(buf1, sizeof(buf1), g_smoothing_value_2<0? "no change": "%3.3f", g_smoothing_value_2);
#if DEFAULT_SMOOTHING2_VALUE
	safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_SMOOTHING2_VALUE);
#else
	safe_snprintf(buf2, sizeof(buf2), "no change");
#endif
    Log("smoothing threshold 2[ %17s ] [ %17s ]\n", buf1, buf2);
    safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_dlight_threshold);
    safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_DLIGHT_THRESHOLD);
    Log("direct threshold     [ %17s ] [ %17s ]\n", buf1, buf2);
    safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_direct_scale);
    safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_DLIGHT_SCALE);
    Log("direct light scale   [ %17s ] [ %17s ]\n", buf1, buf2);
    safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_coring);
    safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_CORING);
    Log("coring threshold     [ %17s ] [ %17s ]\n", buf1, buf2);
    Log("patch interpolation  [ %17s ] [ %17s ]\n", g_lerp_enabled ? "on" : "off", DEFAULT_LERP_ENABLED ? "on" : "off");

    Log("\n");

    Log("texscale             [ %17s ] [ %17s ]\n", g_texscale ? "on" : "off", DEFAULT_TEXSCALE ? "on" : "off");
    Log("patch subdividing    [ %17s ] [ %17s ]\n", g_subdivide ? "on" : "off", DEFAULT_SUBDIVIDE ? "on" : "off");
    safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_chop);
    safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_CHOP);
    Log("chop value           [ %17s ] [ %17s ]\n", buf1, buf2);
    safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_texchop);
    safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_TEXCHOP);
    Log("texchop value        [ %17s ] [ %17s ]\n", buf1, buf2);
    Log("\n");

    safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_fade);
    safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_FADE);
    Log("global fade          [ %17s ] [ %17s ]\n", buf1, buf2);
    safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_texlightgap);
    safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_TEXLIGHTGAP);
    Log("global texlight gap  [ %17s ] [ %17s ]\n", buf1, buf2);
    
    // ------------------------------------------------------------------------
    // Changes by Adam Foster - afoster@compsoc.man.ac.uk
    // replaces the old stuff for displaying current values for gamma and lightscale
    safe_snprintf(buf1, sizeof(buf1), "%1.3f %1.3f %1.3f", g_colour_lightscale[0], g_colour_lightscale[1], g_colour_lightscale[2]);
    safe_snprintf(buf2, sizeof(buf2), "%1.3f %1.3f %1.3f", DEFAULT_COLOUR_LIGHTSCALE_RED, DEFAULT_COLOUR_LIGHTSCALE_GREEN, DEFAULT_COLOUR_LIGHTSCALE_BLUE);
    Log("global light scale   [ %17s ] [ %17s ]\n", buf1, buf2);

    safe_snprintf(buf1, sizeof(buf1), "%1.3f %1.3f %1.3f", g_colour_qgamma[0], g_colour_qgamma[1], g_colour_qgamma[2]);
    safe_snprintf(buf2, sizeof(buf2), "%1.3f %1.3f %1.3f", DEFAULT_COLOUR_GAMMA_RED, DEFAULT_COLOUR_GAMMA_GREEN, DEFAULT_COLOUR_GAMMA_BLUE);
    Log("global gamma         [ %17s ] [ %17s ]\n", buf1, buf2);
    // ------------------------------------------------------------------------

    safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_lightscale);
    safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_LIGHTSCALE);
    Log("global light scale   [ %17s ] [ %17s ]\n", buf1, buf2);


    safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_indirect_sun);
    safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_INDIRECT_SUN);
    Log("global sky diffusion [ %17s ] [ %17s ]\n", buf1, buf2);

    Log("\n");
	Log("spread angles        [ %17s ] [ %17s ]\n", g_allow_spread ? "on" : "off", DEFAULT_ALLOW_SPREAD ? "on" : "off");
    Log("opaque brush models  [ %17s ] [ %17s ]\n", g_allow_opaques ? "on" : "off", DEFAULT_ALLOW_OPAQUES ? "on" : "off");
	Log("opaque studio models [ %17s ] [ %17s ]\n", g_studioshadow ? "on" : "off", DEFAULT_STUDIOSHADOW ? "on" : "off");
	Log("all studio models    [ %17s ] [ %17s ]\n", g_studioshadowall ? "on" : "off", DEFAULT_STUDIOSHADOWALL ? "on" : "off");
	Log("studio light spot    [ %17s ] [ %17s ]\n", g_studiolightspot ? "on" : "off", DEFAULT_STUDIOLIGHTSPOT ? "on" : "off");
	Log("model folder         [ %17s ] [ %17s ]\n", *g_moddir ? "set" : "auto", "auto");
    Log("sky lighting fix     [ %17s ] [ %17s ]\n", g_sky_lighting_fix ? "on" : "off", DEFAULT_SKY_LIGHTING_FIX ? "on" : "off");
    Log("incremental          [ %17s ] [ %17s ]\n", g_incremental ? "on" : "off", DEFAULT_INCREMENTAL ? "on" : "off");
    Log("dump                 [ %17s ] [ %17s ]\n", g_dumppatches ? "on" : "off", DEFAULT_DUMPPATCHES ? "on" : "off");

    // ------------------------------------------------------------------------
    // Changes by Adam Foster - afoster@compsoc.man.ac.uk
    // displays information on all the brand-new features :)

    Log("\n");
    safe_snprintf(buf1, sizeof(buf1), "%3.1f %3.1f %3.1f", g_colour_jitter_hack[0], g_colour_jitter_hack[1], g_colour_jitter_hack[2]);
    safe_snprintf(buf2, sizeof(buf2), "%3.1f %3.1f %3.1f", DEFAULT_COLOUR_JITTER_HACK_RED, DEFAULT_COLOUR_JITTER_HACK_GREEN, DEFAULT_COLOUR_JITTER_HACK_BLUE);
    Log("colour jitter        [ %17s ] [ %17s ]\n", buf1, buf2);
    safe_snprintf(buf1, sizeof(buf1), "%3.1f %3.1f %3.1f", g_jitter_hack[0], g_jitter_hack[1], g_jitter_hack[2]);
    safe_snprintf(buf2, sizeof(buf2), "%3.1f %3.1f %3.1f", DEFAULT_JITTER_HACK_RED, DEFAULT_JITTER_HACK_GREEN, DEFAULT_JITTER_HACK_BLUE);
    Log("monochromatic jitter [ %17s ] [ %17s ]\n", buf1, buf2);



    // ------------------------------------------------------------------------

    Log("\n");
    Log("custom shadows with bounce light\n"
        "                     [ %17s ] [ %17s ]\n", g_customshadow_with_bouncelight ? "on" : "off", DEFAULT_CUSTOMSHADOW_WITH_BOUNCELIGHT ? "on" : "off");
    Log("rgb transfers        [ %17s ] [ %17s ]\n", g_rgb_transfers ? "on" : "off", DEFAULT_RGB_TRANSFERS ? "on" : "off"); 

	Log("minimum final light  [ %17d ] [ %17d ]\n", (int)g_minlight, (int)DEFAULT_MINLIGHT);
	sprintf (buf1, "%d (%s)", g_transfer_compress_type, float_type_string[g_transfer_compress_type]);
	sprintf (buf2, "%d (%s)", DEFAULT_TRANSFER_COMPRESS_TYPE, float_type_string[DEFAULT_TRANSFER_COMPRESS_TYPE]);
	Log("size of transfer     [ %17s ] [ %17s ]\n", buf1, buf2);
	sprintf (buf1, "%d (%s)", g_rgbtransfer_compress_type, vector_type_string[g_rgbtransfer_compress_type]);
	sprintf (buf2, "%d (%s)", DEFAULT_RGBTRANSFER_COMPRESS_TYPE, vector_type_string[DEFAULT_RGBTRANSFER_COMPRESS_TYPE]);
	Log("size of rgbtransfer  [ %17s ] [ %17s ]\n", buf1, buf2);
	Log("soft sky             [ %17s ] [ %17s ]\n", g_softsky ? "on" : "off", DEFAULT_SOFTSKY ? "on" : "off");
	Log("sky level            [ %17d ] [ %17d ] (%d sky rays per sample)\n",
		g_skylevel, DEFAULT_SKYLEVEL, g_numskynormals[g_softsky ? g_skylevel : SKYLEVEL_SOFTSKYOFF]);
	safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_translucentdepth);
	safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_TRANSLUCENTDEPTH);
	Log("translucent depth    [ %17s ] [ %17s ]\n", buf1, buf2);
	Log("block opaque         [ %17s ] [ %17s ]\n", g_blockopaque ? "on" : "off", DEFAULT_BLOCKOPAQUE ? "on" : "off");
	Log("ignore textures      [ %17s ] [ %17s ]\n", g_notextures ? "on" : "off", DEFAULT_NOTEXTURES ? "on" : "off");
	safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_texreflectgamma);
	safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_TEXREFLECTGAMMA);
	Log("reflectivity gamma   [ %17s ] [ %17s ]\n", buf1, buf2);
	safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_texreflectscale);
	safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_TEXREFLECTSCALE);
	Log("reflectivity scale   [ %17s ] [ %17s ]\n", buf1, buf2);
	safe_snprintf(buf1, sizeof(buf1), "%3.3f", g_blur);
	safe_snprintf(buf2, sizeof(buf2), "%3.3f", DEFAULT_BLUR);
	Log("blur size            [ %17s ] [ %17s ]\n", buf1, buf2);
	Log("no emitter range     [ %17s ] [ %17s ]\n", g_noemitterrange ? "on" : "off", DEFAULT_NOEMITTERRANGE ? "on" : "off");
	Log("wall bleeding fix    [ %17s ] [ %17s ]\n", g_bleedfix ? "on" : "off", DEFAULT_BLEEDFIX ? "on" : "off");

    Log("\n\n");
}

// AJM: added in
// add minlights entity //seedee
// =====================================================================================
//  ReadInfoTexAndMinlights
//      try and parse texlight info from the info_texlights entity 
// =====================================================================================
void            ReadInfoTexAndMinlights()
{
    int         k;
    int         values;
    float       r, g, b, i, min;
    entity_t*   mapent;
    epair_t*    ep;
    texlight_t  texlight;
	minlight_t minlight;

    for (k = 0; k < g_numentities; k++)
    {
        mapent = &g_entities[k];
		bool foundMinlights = false;
		bool foundTexlights = false;

		if (!strcmp(ValueForKey(mapent, "classname"), "info_minlights")) {
			Log("Reading per-tex minlights from info_minlights map entity\n");

			for (ep = mapent->epairs; ep; ep = ep->next)
			{
				if (!strcmp(ep->key, "classname")
					|| !strcmp(ep->key, "origin")
					)
					continue; // we dont care about these keyvalues
				if (sscanf(ep->value, "%f", &min) != 1)
				{
					Warning("Ignoring bad minlight '%s' in info_minlights entity", ep->key);
					continue;
				}
				minlight.name = ep->key;
				minlight.value = min;
				s_minlights.push_back(minlight);
			}
			
		}
		else if (!strcmp(ValueForKey(mapent, "classname"), "info_texlights")) {
			Log("Reading texlights from info_texlights map entity\n");

			for (ep = mapent->epairs; ep; ep = ep->next)
			{
				if (!strcmp(ep->key, "classname")
					|| !strcmp(ep->key, "origin")
					)
					continue; // we dont care about these keyvalues

				values = sscanf(ep->value, "%f %f %f %f", &r, &g, &b, &i);

				if (values == 1)
				{
					g = b = r;
				}
				else if (values == 4) // use brightness value.
				{
					r *= i / 255.0;
					g *= i / 255.0;
					b *= i / 255.0;
				}
				else if (values != 3)
				{
					Warning("Ignoring bad texlight '%s' in info_texlights entity", ep->key);
					continue;
				}

				texlight.name = ep->key;
				texlight.value[0] = r;
				texlight.value[1] = g;
				texlight.value[2] = b;
				texlight.filename = "info_texlights";
				s_texlights.push_back(texlight);
			}
			foundTexlights = true;
		}
		if (foundMinlights && foundTexlights)
		{
			break;
		}
    }
}

const char* lights_rad = "lights.rad";
const char* ext_rad = ".rad";
// =====================================================================================
//  LoadRadFiles
// =====================================================================================
void            LoadRadFiles(const char* const mapname, const char* const user_rad, const char* argv0)
{
    char global_lights[_MAX_PATH];
    char mapname_lights[_MAX_PATH];

    char mapfile[_MAX_PATH];
    char mapdir[_MAX_PATH];
    char appdir[_MAX_PATH];

    // Get application directory (only an approximation on posix systems)
    // try looking in the directory we were run from
    {
        char tmp[_MAX_PATH];
        memset(tmp, 0, sizeof(tmp));
#ifdef SYSTEM_WIN32
        GetModuleFileName(NULL, tmp, _MAX_PATH);
#else
        safe_strncpy(tmp, argv0, _MAX_PATH);
#endif
        ExtractFilePath(tmp, appdir);
    }

    // Get map directory
    ExtractFilePath(mapname, mapdir);
	ExtractFile(mapname, mapfile);

    // Look for lights.rad in mapdir
    safe_strncpy(global_lights, mapdir, _MAX_PATH);
    safe_strncat(global_lights, lights_rad, _MAX_PATH);
    if (q_exists(global_lights))
    {
        ReadLightFile(global_lights);
    }
    else
    {
        // Look for lights.rad in appdir
        safe_strncpy(global_lights, appdir, _MAX_PATH);
        safe_strncat(global_lights, lights_rad, _MAX_PATH);
        if (q_exists(global_lights))
        {
            ReadLightFile(global_lights);
        }
        else
        {
            // Look for lights.rad in current working directory
            safe_strncpy(global_lights, lights_rad, _MAX_PATH);
            if (q_exists(global_lights))
            {
                ReadLightFile(global_lights);
            }
        }
    }
   
    // Look for mapname.rad in mapdir
    safe_strncpy(mapname_lights, mapdir, _MAX_PATH);
    safe_strncat(mapname_lights, mapfile, _MAX_PATH);
	safe_strncat(mapname_lights, ext_rad, _MAX_PATH);
    if (q_exists(mapname_lights))
    {
        ReadLightFile(mapname_lights);
    }


    if (user_rad)
    {
        char user_lights[_MAX_PATH];
        char userfile[_MAX_PATH];

        ExtractFile(user_rad, userfile);

        // Look for user.rad from command line (raw)
        safe_strncpy(user_lights, user_rad, _MAX_PATH);
        if (q_exists(user_lights))
        {
            ReadLightFile(user_lights);
        }
        else
        {
            // Try again with .rad enforced as extension
            DefaultExtension(user_lights, ext_rad);
            if (q_exists(user_lights))
            {
                ReadLightFile(user_lights);
            }
            else
            {
                // Look for user.rad in mapdir
                safe_strncpy(user_lights, mapdir, _MAX_PATH);
                safe_strncat(user_lights, userfile, _MAX_PATH);
                DefaultExtension(user_lights, ext_rad);
                if (q_exists(user_lights))
                {
                    ReadLightFile(user_lights);
                }
                else
                {
                    // Look for user.rad in appdir
                    safe_strncpy(user_lights, appdir, _MAX_PATH);
                    safe_strncat(user_lights, userfile, _MAX_PATH);
                    DefaultExtension(user_lights, ext_rad);
                    if (q_exists(user_lights))
                    {
                        ReadLightFile(user_lights);
                    }
                    else
                    {
                        // Look for user.rad in current working directory
                        safe_strncpy(user_lights, userfile, _MAX_PATH);
                        DefaultExtension(user_lights, ext_rad);
                        if (q_exists(user_lights))
                        {
                            ReadLightFile(user_lights);
                        }
                    }
                }
            }
        }
    }
	ReadInfoTexAndMinlights(); // AJM + seedee
}

// =====================================================================================
//  main
// =====================================================================================
int             main(const int argc, char** argv)
{
    int             i;
    double          start, end;
    const char*     mapname_from_arg = NULL;
    const char*     user_lights = NULL;
	char temp[_MAX_PATH]; //seedee
    bool gpu_all_requested = false;
    bool gpu_auto_requested = false;
    bool gpu_force_requested = false;
    bool gpu_gather_requested = false;
    bool gpu_transfers_requested = false;
    bool gpu_gather_disabled = false;
    bool gpu_transfers_disabled = false;

    g_Program = "sdHLRAD";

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
        Usage();

    for (i = 1; i < argc; i++)
    {
        if (!strcasecmp(argv[i], "-dump"))
        {
            g_dumppatches = true;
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
		else if (!strcasecmp(argv[i], "-extra"))
        {
            g_extra = true;
            g_cli_overrides.extra = true;
        }
		else if (!strcasecmp(argv[i], "-extraadapt"))
        {
            g_extra = true;
            g_cli_overrides.extra = true;
            g_extraadapt = 3.0f;
            if (i + 1 < argc && (argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9' || argv[i + 1][0] == '.'))
            {
                g_extraadapt = (float)atof(argv[++i]);
                if (g_extraadapt < 0.0f) g_extraadapt = 0.0f;
            }
        }
        else if (!strcasecmp(argv[i], "-bounce"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_numbounce = atoi(argv[++i]);
                g_cli_overrides.bounce = true;

                if (g_numbounce > 1000)
                {
                    Log("Unexpectedly large value (>1000) for '-bounce'\n");
                    Usage();
                }
            }
            else
            {
                Usage();
            }
        }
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
            g_cli_overrides.verbose = true;
        }
        else if (!strcasecmp(argv[i], "-noinfo"))
        {
            g_info = false;
        }
        else if (!strcasecmp(argv[i], "-threads"))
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
#ifdef SYSTEM_WIN32
        else if (!strcasecmp(argv[i], "-estimate"))
        {
            g_estimate = true;
            g_cli_overrides.estimate = true;
        }
#endif
#ifdef SYSTEM_POSIX
        else if (!strcasecmp(argv[i], "-noestimate"))
        {
            g_estimate = false;
            g_cli_overrides.estimate = true;
        }
#endif
#ifdef ZHLT_NETVIS
        else if (!strcasecmp(argv[i], "-client"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_clientid = atoi(argv[++i]);
            }
            else
            {
                Usage();
            }
        }
#endif
		else if (!strcasecmp (argv[i], "-fast"))
		{
			g_fastmode = true;
		}
        else if (!strcasecmp(argv[i], "-nolerp"))
        {
             g_lerp_enabled  = false;
        }
        else if (!strcasecmp(argv[i], "-chop"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_chop = atof(argv[++i]);
                g_cli_overrides.chop = true;
                if (g_chop < 1)
                {
                    Log("expected value greater than 1 for '-chop'\n");
                    Usage();
                }
                if (g_chop < 32)
                {
                    Log("Warning: Chop values below 32 are not recommended.");
                }
            }
            else
            {
                Usage();
            }
        }
        else if (!strcasecmp(argv[i], "-texchop"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_texchop = atof(argv[++i]);
                g_cli_overrides.texchop = true;
                if (g_texchop < 1)
                {
                    Log("expected value greater than 1 for '-texchop'\n");
                    Usage();
                }
                if (g_texchop < 16)
                {
                    Log("Warning: texchop values below 16 are not recommended.\n");
                }
            }
            else
            {
                Usage();
            }
        }
        else if (!strcasecmp(argv[i], "-notexscale"))
        {
            g_texscale = false;
        }
        else if (!strcasecmp(argv[i], "-nosubdivide"))
        {
            if (i < argc)
            {
                g_subdivide = false;
            }
            else
            {
                Usage();
            }
        }
        else if (!strcasecmp(argv[i], "-scale"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
             	// ------------------------------------------------------------------------
		        // Changes by Adam Foster - afoster@compsoc.man.ac.uk
		        // Munge monochrome lightscale into colour one
	    	    i++;
                g_colour_lightscale[0] = (float)atof(argv[i]);
		        g_colour_lightscale[1] = (float)atof(argv[i]);
		        g_colour_lightscale[2] = (float)atof(argv[i]);
		        // ------------------------------------------------------------------------
            }
            else
            {
                Usage();
            }
        }
        else if (!strcasecmp(argv[i], "-fade"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_fade = (float)atof(argv[++i]);
                if (g_fade < 0.0)
                {
                    Log("-fade must be a positive number\n");
                    Usage();
                }
            }
            else
            {
                Usage();
            }
        }
        else if (!strcasecmp(argv[i], "-ambient"))
        {
            if (i + 3 < argc)
            {
                g_ambient[0] = (float)atof(argv[++i]) * 128;
                g_ambient[1] = (float)atof(argv[++i]) * 128;
                g_ambient[2] = (float)atof(argv[++i]) * 128;
                g_cli_overrides.ambient = true;
            }
            else
            {
                Error("expected three color values after '-ambient'\n");
            }
        }
        else if (!strcasecmp(argv[i], "-limiter"))
        {
            if (i + 1 < argc)	//"1" was added to check if there is another argument afterwards (expected value) //seedee
            {
                g_limitthreshold = atof(argv[++i]);
                g_cli_overrides.limiter = true;
            }
            else
            {
                Usage();
            }
        }
		else if (!strcasecmp(argv[i], "-drawoverload"))
		{
			g_drawoverload = true;
		}
        else if (!strcasecmp(argv[i], "-lights"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                user_lights = argv[++i];
            }
            else
            {
                Usage();
            }
        }
        else if (!strcasecmp(argv[i], "-circus"))
        {
            g_circus = true;
            g_cli_overrides.circus = true;
        }
        else if (!strcasecmp(argv[i], "-noskyfix"))
        {
            g_sky_lighting_fix = false;
        }
        else if (!strcasecmp(argv[i], "-incremental"))
        {
            g_incremental = true;
        }
        else if (!strcasecmp(argv[i], "-profile"))
        {
            g_profile = true;
        }
        else if (!strcasecmp(argv[i], "-raybench"))
        {
            g_raybench = true;
            RayBenchInit();
        }
        else if (!strcasecmp(argv[i], "-workbench"))
        {
            g_workbench = true;
        }
        else if (!strcasecmp(argv[i], "-chart"))
        {
            g_chart = true;
        }
        else if (!strcasecmp(argv[i], "-low"))
        {
            g_threadpriority = eThreadPriorityLow;
            g_cli_overrides.priority = true;
        }
        else if (!strcasecmp(argv[i], "-high"))
        {
            g_threadpriority = eThreadPriorityHigh;
            g_cli_overrides.priority = true;
        }
        else if (!strcasecmp(argv[i], "-nolog"))
        {
            g_log = false;
        }
        else if (!strcasecmp(argv[i], "-gamma"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
            	// ------------------------------------------------------------------------
		        // Changes by Adam Foster - afoster@compsoc.man.ac.uk
		        // Munge values from original, monochrome gamma into colour gamma
	    	    i++;
                g_colour_qgamma[0] = (float)atof(argv[i]);
		        g_colour_qgamma[1] = (float)atof(argv[i]);
		        g_colour_qgamma[2] = (float)atof(argv[i]);
		        // ------------------------------------------------------------------------
            }
            else
            {
                Usage();
            }
        }
        else if (!strcasecmp(argv[i], "-dlight"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_dlight_threshold = (float)atof(argv[++i]);
            }
            else
            {
                Usage();
            }
        }
        else if (!strcasecmp(argv[i], "-sky"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_indirect_sun = (float)atof(argv[++i]);
            }
            else
            {
                Usage();
            }
        }
        else if (!strcasecmp(argv[i], "-smooth"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_smoothing_value = atof(argv[++i]);
                g_cli_overrides.smooth = true;
            }
            else
            {
                Usage();
            }
        }
		else if (!strcasecmp(argv[i], "-smooth2"))
		{
			if (i + 1 < argc)
			{
				g_smoothing_value_2 = atof(argv[++i]);
			}
			else
			{
				Usage();
			}
		}
        else if (!strcasecmp(argv[i], "-coring"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_coring = (float)atof(argv[++i]);
            }
            else
            {
                Usage();
            }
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
                    g_max_map_lightdata = x;
                    g_cli_overrides.lightdata = true;
                }
            }
            else
            {
                Usage();
            }
        }
		else if (!strcasecmp (argv[i], "-vismatrix"))
		{
            if (i + 1 < argc)
			{
				const char *value = argv[++i];
				if (!strcasecmp (value, "normal"))
				{
					g_method = eMethodVismatrix;
					g_cli_overrides.vismatrix = true;
				}
				else if (!strcasecmp (value, "sparse"))
				{
					g_method = eMethodSparseVismatrix;
					g_cli_overrides.vismatrix = true;
				}
				else if (!strcasecmp (value, "off"))
				{
					g_method = eMethodNoVismatrix;
					g_cli_overrides.vismatrix = true;
				}
				else if (!strcasecmp (value, "auto"))
				{
					// resolved in CheckMaxPatches, once the patch count is known
					g_method = eMethodSparseVismatrix;
					g_method_auto = true;
					g_cli_overrides.vismatrix = true;
				}
				else
				{
					Error ("Unknown vismatrix type: '%s'", value);
				}
			}
			else
			{
				Usage ();
			}
		}
		else if (!strcasecmp (argv[i], "-nospread"))
		{
			g_allow_spread = false;
		}
        else if (!strcasecmp(argv[i], "-nopaque")
			|| !strcasecmp(argv[i], "-noopaque")) //--vluzacn
        {
            g_allow_opaques = false;
        }
        else if (!strcasecmp(argv[i], "-dscale"))
        {
            if (i + 1 < argc)	//added "1" .--vluzacn
            {
                g_direct_scale = (float)atof(argv[++i]);
                g_cli_overrides.dscale = true;
            }
            else
            {
                Usage();
            }
        }

        // ------------------------------------------------------------------------
	    // Changes by Adam Foster - afoster@compsoc.man.ac.uk
        else if (!strcasecmp(argv[i], "-colourgamma"))
        {
        	if (i + 3 < argc)
			{
				g_colour_qgamma[0] = (float)atof(argv[++i]);
				g_colour_qgamma[1] = (float)atof(argv[++i]);
				g_colour_qgamma[2] = (float)atof(argv[++i]);
			}
			else
			{
				Error("expected three color values after '-colourgamma'\n");
			}
        }
        else if (!strcasecmp(argv[i], "-colourscale"))
        {
        	if (i + 3 < argc)
			{
				g_colour_lightscale[0] = (float)atof(argv[++i]);
				g_colour_lightscale[1] = (float)atof(argv[++i]);
				g_colour_lightscale[2] = (float)atof(argv[++i]);
			}
			else
			{
				Error("expected three color values after '-colourscale'\n");
			}
        }

        else if (!strcasecmp(argv[i], "-colourjitter"))
        {
        	if (i + 3 < argc)
			{
				g_colour_jitter_hack[0] = (float)atof(argv[++i]);
				g_colour_jitter_hack[1] = (float)atof(argv[++i]);
				g_colour_jitter_hack[2] = (float)atof(argv[++i]);
			}
			else
			{
				Error("expected three color values after '-colourjitter'\n");
			}
        }
		else if (!strcasecmp(argv[i], "-jitter"))
        {
        	if (i + 3 < argc)
			{
				g_jitter_hack[0] = (float)atof(argv[++i]);
				g_jitter_hack[1] = (float)atof(argv[++i]);
				g_jitter_hack[2] = (float)atof(argv[++i]);
			}
			else
			{
				Error("expected three color values after '-jitter'\n");
			}
        }

        // ------------------------------------------------------------------------

        else if (!strcasecmp(argv[i], "-customshadowwithbounce"))
        {
        	g_customshadow_with_bouncelight = true;
            g_cli_overrides.customshadowwithbounce = true;
        }
        else if (!strcasecmp(argv[i], "-rgbtransfers"))
        {
        	g_rgb_transfers = true;
            g_cli_overrides.rgbtransfers = true;
        }


		else if (!strcasecmp(argv[i], "-bscale"))
		{
			Error ("'-bscale' is obsolete.");
            if (i + 1 < argc)
            {
                g_transtotal_hack = (float)atof(argv[++i]);
            }
            else
            {
                Usage();
            }
		}

		else if (!strcasecmp(argv[i], "-minlight"))
		{
			if (i + 1 < argc)
			{
				int v = atoi(argv[++i]);
				v = qmax (0, qmin (v, 255));
				g_minlight = (unsigned char)v;
			}
			else
			{
				Usage();
			}
		}
		else if (!strcasecmp(argv[i], "-skylevel"))
		{
			if (i + 1 < argc)
			{
				g_skylevel = atoi(argv[++i]);
				if (g_skylevel < SKYLEVEL_SOFTSKYOFF)
				{
					Warning("Minimum value for '-skylevel' is %d, using %d",
						SKYLEVEL_SOFTSKYOFF, SKYLEVEL_SOFTSKYOFF);
					g_skylevel = SKYLEVEL_SOFTSKYOFF;
				}
				else if (g_skylevel > SKYLEVELMAX)
				{
					Warning("Maximum value for '-skylevel' is %d, using %d",
						SKYLEVELMAX, SKYLEVELMAX);
					g_skylevel = SKYLEVELMAX;
				}
			}
			else
			{
				Usage();
			}
		}

		else if (!strcasecmp(argv[i], "-softsky"))
		{
			if (i + 1 < argc)
			{
				g_softsky = (bool)atoi(argv[++i]);
			}
			else
			{
				Usage();
			}
		}
		else if (!strcasecmp(argv[i], "-nostudioshadow"))
		{
			g_studioshadow = false;
		}
		else if (!strcasecmp(argv[i], "-studioshadowall"))
		{
			g_studioshadowall = true;
		}
		else if (!strcasecmp(argv[i], "-nostudiolightspot"))
		{
			g_studiolightspot = false;
		}
		else if (!strcasecmp(argv[i], "-moddir"))
		{
			if (i + 1 < argc)
			{
				safe_strncpy(g_moddir, argv[++i], _MAX_PATH);
			}
			else
			{
				Usage();
			}
		}
		else if (!strcasecmp(argv[i], "-ao"))
		{
			g_ao_enable = true;
		}
		else if (!strcasecmp(argv[i], "-pcf"))
		{
			g_pcf = (int)AOClamp (atoi (AOArg (i, argc, argv)), 1, MAX_PCF);
		}
		else if (!strcasecmp(argv[i], "-blurclamp"))
		{
			g_blurclamp_strength = (vec_t)AOClamp (atof (AOArg (i, argc, argv)), MIN_BLURCLAMP_STRENGTH, MAX_BLURCLAMP_STRENGTH);
		}
		else if (!strcasecmp(argv[i], "-lightskip"))
		{
			g_lightskip = (vec_t)AOClamp (atof (AOArg (i, argc, argv)), 0.0, 1.0);
		}
		else if (!strcasecmp(argv[i], "-aoall"))
		{
			g_ao_enable = true;
			g_ao_all = true;
		}
		else if (!strcasecmp(argv[i], "-aoscale"))
		{
			g_ao_scale = (vec_t)AOClamp (atof (AOArg (i, argc, argv)), MIN_AO_SCALE, MAX_AO_SCALE);
		}
		else if (!strcasecmp(argv[i], "-aogain") || !strcasecmp(argv[i], "-aofalloff"))
		{
			g_ao_gain = (vec_t)AOClamp (atof (AOArg (i, argc, argv)), MIN_AO_GAIN, MAX_AO_GAIN);
		}
		else if (!strcasecmp(argv[i], "-aolevel") || !strcasecmp(argv[i], "-aosampling") || !strcasecmp(argv[i], "-aodensity"))
		{
			g_ao_level = (int)AOClamp (atoi (AOArg (i, argc, argv)), MIN_AO_LEVEL, MAX_AO_LEVEL);
		}
		else if (!strcasecmp(argv[i], "-aominweight"))
		{
			g_ao_minweight = (vec_t)AOClamp (atof (AOArg (i, argc, argv)), MIN_AO_MINWEIGHT, MAX_AO_MINWEIGHT);
		}
		else if (!strcasecmp(argv[i], "-aoopacity") || !strcasecmp(argv[i], "-aopacity"))
		{
			g_ao_opacity = (vec_t)AOClamp (atof (AOArg (i, argc, argv)), MIN_AO_OPACITY, MAX_AO_OPACITY);
		}
		else if (!strcasecmp(argv[i], "-aocolor"))
		{
			if (i + 3 >= argc)
			{
				Error ("expected three color values after '-aocolor'\n");
			}
			for (int x = 0; x < 3; x++)
			{
				const float value = (float)atof (argv[++i]);
				g_ao_color[x] = value < 0.0f? 0.0f: value;
			}
		}
		else if (!strcasecmp(argv[i], "-drawpatch"))
		{
			g_drawpatch = true;
		}
		else if (!strcasecmp(argv[i], "-noallocblockcheck"))
		{
			g_noallocblockcheck = true;
		}
		else if (!strcasecmp(argv[i], "-gpu"))
		{
			gpu_all_requested = true;
            gpu_force_requested = true;
		}
		else if (!strcasecmp(argv[i], "-gpuauto"))
		{
			gpu_all_requested = true;
            gpu_auto_requested = true;
		}
		else if (!strcasecmp(argv[i], "-gpu-gather"))
		{
            gpu_gather_requested = true;
		}
		else if (!strcasecmp(argv[i], "-gpu-transfers"))
		{
            gpu_transfers_requested = true;
		}
		else if (!strcasecmp(argv[i], "-nogpu-gather"))
		{
            gpu_gather_disabled = true;
		}
		else if (!strcasecmp(argv[i], "-nogpu-transfers"))
		{
            gpu_transfers_disabled = true;
		}
		else if (!strcasecmp(argv[i], "-gpuadapter"))
		{
			if (i + 1 < argc)
			{
				g_gpu_adapter = atoi (argv[++i]);
			}
			else
			{
				Usage ();
			}
		}
		else if (!strcasecmp(argv[i], "-drawsample"))
		{
			g_drawsample = true;
			if (i + 4 < argc)
			{
				g_drawsample_origin[0] = atof(argv[++i]);
				g_drawsample_origin[1] = atof(argv[++i]);
				g_drawsample_origin[2] = atof(argv[++i]);
				g_drawsample_radius = atof(argv[++i]);
			}
			else
			{
				Usage();
			}
		}
		else if (!strcasecmp(argv[i], "-drawedge"))
		{
			g_drawedge = true;
		}
		else if (!strcasecmp(argv[i], "-drawlerp"))
		{
			g_drawlerp = true;
		}
		else if (!strcasecmp(argv[i], "-drawnudge"))
		{
			g_drawnudge = true;
		}

		else if (!strcasecmp(argv[i], "-compress"))
		{
			if (i + 1 < argc)
			{
				g_transfer_compress_type = (float_type)atoi(argv[++i]);
				if (g_transfer_compress_type < 0 || g_transfer_compress_type >= float_type_count)
					Usage();
			}
			else
			{
				Usage();
			}
		}
		else if (!strcasecmp(argv[i], "-rgbcompress"))
		{
			if (i + 1 < argc)
			{
				g_rgbtransfer_compress_type = (vector_type)atoi(argv[++i]);
				if (g_rgbtransfer_compress_type < 0 || g_rgbtransfer_compress_type >= vector_type_count)
					Usage();
			}
			else
			{
				Usage();
			}
		}
		else if (!strcasecmp (argv[i], "-depth"))
		{
			if (i + 1 < argc)
			{
				g_translucentdepth = atof(argv[++i]);
			}
			else
			{
				Usage ();
			}
		}
		else if (!strcasecmp (argv[i], "-blockopaque"))
		{
			if (i + 1 < argc)
			{
				g_blockopaque = atoi(argv[++i]);
			}
			else
			{
				Usage ();
			}
		}
		else if (!strcasecmp (argv[i], "-waddir"))
		{
			if (i + 1 < argc)
			{
				AddWadFolder (argv[++i]);
			}
			else
			{
				Usage ();
			}
		}
		else if (!strcasecmp (argv[i], "-notextures"))
		{
			g_notextures = true;
		}
		else if (!strcasecmp (argv[i], "-texreflectgamma"))
		{
			if (i + 1 < argc)
			{
				g_texreflectgamma = atof (argv[++i]);
			}
			else
			{
				Usage ();
			}
		}
		else if (!strcasecmp (argv[i], "-texreflectscale"))
		{
			if (i + 1 < argc)
			{
				g_texreflectscale = atof (argv[++i]);
			}
			else
			{
				Usage ();
			}
		}
		else if (!strcasecmp (argv[i], "-blur"))
		{
			if (i + 1 < argc)
			{
				g_blur = atof (argv[++i]);
			}
			else
			{
				Usage ();
			}
		}
		else if (!strcasecmp (argv[i], "-noemitterrange"))
		{
			g_noemitterrange = true;
		}
		else if (!strcasecmp (argv[i], "-nobleedfix"))
		{
			g_bleedfix = false;
		}
		else if (!strcasecmp (argv[i], "-texlightgap"))
		{
			if (i + 1 < argc)
			{
				g_texlightgap = atof (argv[++i]);
			}
			else
			{
				Usage ();
			}
		}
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
		else if (!strcasecmp(argv[i], "-pre25"))
		{
			g_pre25update = true;
            g_cli_overrides.pre25 = true;
		}
        else if (argv[i][0] == '-')
        {
            Log("Unknown option \"%s\"\n", argv[i]);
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

    // Resolve compound switches once, after all arguments have been seen.
    // Explicit scalar values win over preset defaults in either order.
    g_gpu_gather = (gpu_all_requested || gpu_gather_requested)
        && !gpu_gather_disabled;
    g_gpu_transfers = (gpu_all_requested || gpu_transfers_requested)
        && !gpu_transfers_disabled;
    if (g_ao_enable && !g_ao_all && g_gpu_gather)
    {
        // -ao (direct only) needs the gather to keep texlight light apart, which the kernel does not
        Log("-ao: the direct-light gather runs on the CPU; -gpu still covers transfers\n");
        g_gpu_gather = false;
    }
    if (g_pcf > 1 && g_gpu_gather)
    {
        // the kernel traces one shadow ray per light; the PCF taps are CPU only
        Log("-pcf: the direct-light gather runs on the CPU; -gpu still covers transfers\n");
        g_gpu_gather = false;
    }
    g_gpu = g_gpu_gather || g_gpu_transfers;
    g_gpu_auto = g_gpu && gpu_auto_requested && !gpu_force_requested;
    if (g_cli_overrides.pre25 && !g_cli_overrides.limiter)
    {
        g_limitthreshold = 188.0;
    }
    if (g_cli_overrides.extra && !g_cli_overrides.bounce && g_numbounce < 12)
    {
        g_numbounce = 12;
    }
    CaptureCliOverrides();

    if (!mapname_from_arg)
    {
        Log("No mapname specified\n");
        Usage();
    }

    g_smoothing_threshold = (float)cos(g_smoothing_value * (Q_PI / 180.0));

    safe_strncpy(g_Mapname, mapname_from_arg, _MAX_PATH);
    FlipSlashes(g_Mapname);
	ExtractFilePath(g_Mapname, temp);	// skip mapname
	ExtractFilePath(temp, g_Wadpath);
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

    CheckForErrorLog();

	compress_compatability_test ();
#ifdef PLATFORM_CAN_CALC_EXTENT
	hlassume (CalcFaceExtents_test (), assume_first);
#endif
    dtexdata_init();
    atexit(dtexdata_free);
    // END INIT

    // BEGIN RAD
    start = I_FloatTime();

    // normalise maxlight

	safe_snprintf(g_source, _MAX_PATH, "%s.bsp", g_Mapname);
    LoadBSPFile(g_source);
#ifndef PLATFORM_CAN_CALC_EXTENT
	char extentfilename[_MAX_PATH];
	safe_snprintf (extentfilename, _MAX_PATH, "%s.ext", g_Mapname);
	Log ("Loading extent file '%s'\n", extentfilename);
	if (!q_exists (extentfilename))
	{
		hlassume (false, assume_NO_EXTENT_FILE);
	}
	LoadExtentFile (extentfilename);
#endif
    ParseEntities();
    ApplyCliOverrides();
	if (g_fastmode)
	{
		g_numbounce = 0;
		g_softsky = false;
	}
	ThreadSetPriority(g_threadpriority);
	Settings();
	DeleteEmbeddedLightmaps ();
	LoadTextures ();
    LoadRadFiles(g_Mapname, user_lights, argv[0]);
	ReadCustomChopValue ();
	ReadCustomSmoothValue ();
	ReadTranslucentTextures ();
	ReadLightingCone ();
    g_smoothing_threshold_2 = g_smoothing_value_2 < 0 ? g_smoothing_threshold : (float)cos(g_smoothing_value_2 * (Q_PI / 180.0));
	{
		int style;
		for (style = 0; style < ALLSTYLES; ++style)
		{
			g_corings[style] = style? g_coring: 0;
		}
	}
	if (g_direct_scale != 1.0)
	{
		Warning ("dscale value should be 1.0 for final compile.\nIf you need to adjust the bounced light, use the '-texreflectscale' and '-texreflectgamma' options instead.");
	}
	if (g_colour_lightscale[0] != 2.0 || g_colour_lightscale[1] != 2.0 || g_colour_lightscale[2] != 2.0)
	{
		Warning ("light scale value should be 2.0 for final compile.\nValues other than 2.0 will result in incorrect interpretation of light_environment's brightness when the engine loads the map.");
	}
	if (g_drawlerp)
	{
		g_direct_scale = 0.0;
	}
    
    if (!g_visdatasize)
    {
		Warning("No vis information.");
    }
	if (g_blur < 1.0)
	{
		g_blur = 1.0;
	}
	if (g_ao_enable)
	{
		FinalizeAOColor ();
	}
    RadWorld();
	FreeStudioModels(); //seedee
    FreeOpaqueFaceList();
    FreePatches();
	DeleteOpaqueNodes ();

	EmbedLightmapInTextures ();
    if (g_chart)
        PrintBSPFileSizes();

    WriteBSPFile(g_source);

    end = I_FloatTime();
    ProfReport(end - start);
    LogTimeElapsed(end - start);
    // END RAD

		}
	}
    return 0;
}
