/** \file
 * VRAM Compositor interface
 */

/**
 * There's a hardware accelerated compositor running on Digic 6+ cameras.
 * It has couple of variants (pure Ximr, XCM) - see further comments.
 *
 * For more detailed explanation on how this was discovered, look at forums:
 * https://www.magiclantern.fm/forum/index.php?topic=26024
 */

/**
 * Terminology:
 * Zico core    - Xtensa core, running DryOS, used for graphics acceeleration,
 *                GUI rendering and compositing. Connected with GPU (Takumi
 *                GV550 IP core)
 * mzrm         - Marius - Zico remote messaging (?). RPC used to talk between
 *                main ARM core (named Marius on D6) and Zico.
 * Ximr         - Render MIXer (?). Low level compositor on D6 and up.
 * Ximr Context - Data structure representing Ximr configuration, sent via mzrm
 *                using XimrExe() to Zico for render.
 * Input layer  - Layer (described by MARV struct) to be included in mix.
 * XOC          - Ximr Output Chunk. Buffer where final image is rendered.
 * XCM          - Ximr Context Maker. "Userspace" tool to deal with Ximr setup.
 *                Exists on D8 and up, from EOS R (M50 uses pure Ximr)
 */

#include "dryos.h"
#include "bmp.h"
#include "compositor.h"
#include "timer.h"

#ifdef CONFIG_COMPOSITOR_DEDICATED_LAYER
/**
 * refreshVrmsSurface (renamed to VMIX_TransferRectangleToVram somewhere around 850D)
 * is used by Canon code to render Input layers into XOC.
 *
 * On pure XIMR cameras it uses XIMR functions to setup Ximr Context
 */
extern void      refreshVrmsSurface();
extern uint32_t  display_refresh_needed;

/**
 * Stores our layer ID. Defaults to Canon GUI layer, so in case
 * alocation failed - everything falls back to non-compositing behaviour.
 */
int _rgb_vram_layer_id = CANON_GUI_LAYER_ID;
struct MARV * pNewLayer;

/**
 * Not sure if sync_caches() call is needed. It was when I was drawing
 * over Canon buffers, but now when we have our own may be unnecessary.
 */
void _compositor_force_redraw()
{
    display_refresh_needed = 1;
    ml_refresh_display_needed = 1;
    sync_caches();
    //refreshVrmsSurface(); // not needed as we do XimrExe() in bmp.c
}

struct MARV *_compositor_create_layer(uint32_t bmp_w, uint32_t bmp_h)
{
    // buffer for MARV structure
    struct MARV* pNewLayer = malloc(sizeof(struct MARV));
    if(pNewLayer == NULL) return NULL;
    
    // buffer for layer data, +0x100 for alignment
    uint8_t* pBitmapData = malloc((BMP_VRAM_SIZE * 4) + 0x100);
    if(pBitmapData == NULL) {
        free(pNewLayer); // cleanup
        return NULL;
    }
    
    // Align to 0x100 and use uncacheable region.
    // This is expected by some Zico functions.
    pBitmapData = UNCACHEABLE((uint8_t*)((((uintptr_t)pBitmapData + 0x100) >> 8) << 8));

    // fill MARV data
    pNewLayer->signature    = 0x5652414D;  // MARV
    pNewLayer->bitmap_data  = pBitmapData;
    pNewLayer->opacity_data = 0x0;
    pNewLayer->flags        = XIMR_FLAGS_LAYER_RGBA; // see compositor.h
#ifdef CONFIG_DIGIC_X
    extern uint64_t MemifWindow_GetIBusAddress(uint8_t* buf);
    pNewLayer->memif_1      = 0xFFFFFFFF;   // no idea
    pNewLayer->ibus_addr    = MemifWindow_GetIBusAddress(CACHEABLE(pBitmapData));
#endif
    pNewLayer->width        = (uint32_t)bmp_w;
    pNewLayer->height       = (uint32_t)bmp_h;
    // Probably pmem is not needed. No issues observed so far.
    pNewLayer->pmem         = 0x0;

    DryosDebugMsg(0, 15, "MARV 0x%08x, bitmap_data 0x%08x", pNewLayer, pBitmapData);

    return pNewLayer;
}

#ifdef CONFIG_COMPOSITOR_XCM
/**
 * Implementation specific to models with Ximr Context Maker (XCM)
 */

#if !defined(CONFIG_COMPOSITOR_XCM_V1) && !defined(CONFIG_COMPOSITOR_XCM_V2)
#error "CONFIG_COMPOSITOR_XCM enabled, but no XCM type was defined!"
#endif

#ifdef CONFIG_DIGIC_X
#error XCM is not yet implemented for DIGIC_X, see compositor.c for details!
/*
 * Digic X uses the new "IBus" stuff for some kind of memory banking
 * We don't know how to use it yet, and Ximr now requires buffers to be
 * "on specific ibus". Otherwise camera aserts.
 *
 * I left in my best guess on Digic X implementation, but it requires malloc
 * replacment that will satisfy Ximr IBus requirements.
 */
#endif

#ifdef CONFIG_COMPOSITOR_XCM_V1
/*
 * Structures specific to EOS R / PowerShot SX740
 * XCM_SetSourceSurface(), XCM_SetSourceArea(), XOC_SetLayerEnable() calls are
 * done on each redraw (in refreshVrmsSurface() ) based on structures below.
 *
 * VMIX_Layers        List of *MARV for all existing layers
 * VMIX_LayersEnable  Controls if layer with given ID is displayed or not.
 */
extern struct MARV *VMIX_Layers[XIMR_MAX_LAYERS];
#ifdef CONFIG_R
extern uint32_t VMIX_LayersEnable[XIMR_MAX_LAYERS]; // R only, DNE on SX740
#endif // CONFIG_R
#endif // CONFIG_COMPOSITOR_XCM_V1

#ifdef CONFIG_COMPOSITOR_XCM_V2
/*
 * Pure XCM API is used
 */
extern uint32_t XCM_SetSourceSurface(void * pXCM, uint layer, struct MARV * pMARV);
extern uint32_t XCM_SetSourceArea(void * pXCM, uint layer, uint16_t srcX, uint16_t srcY, uint16_t srcW, uint16_t srcH);
extern uint32_t XOC_SetLayerEnable(int p1, int p2, uint layer, int p4);
#endif // CONFIG_COMPOSITOR_XCM_V2

/*
 * CONFIG_COMPOSITOR_XCM_V2 models use a single array of structures, and won't
 * override settings of the layers that we've created.
 * Left for reference only:
 *
 * struct RENDERER_LayerMedatata
 * {
 *   struct MARV* pMARV;  // pointer to layer MARV
 *    uint32_t w;   // layer width
 *    uint32_t h;   // layer height
 * };
 * extern struct RENDERER_LayerMedatata RENDERER_LayersMetadata[XIMR_MAX_LAYERS];
 *
 * ======
 *
 * On models since 850D(?), XCM_SetColorMatrixType() was added to XCM API.
 * extern uint32_t XCM_SetColorMatrixType(void * pXCM, uint layer, uint matrixType);
 * As tested on 850D: matrixType 0, 1, 2
 * 0: RGB->BT709FULL
 * 1: RGB->BT709VIDEO
 * 2: RGB->BT709FULL (?!) WINSYS_getMixColorMatrixIndex supports only 0-1
 *
 * Since XCM defaults to 0 on a new layer, we ommit this call.
 */

/*
 * Create a new VRAM (MARV) structure, alloc buffer for VRAM.
 * Call compositor to enable newly created layer.
 */
int compositor_layer_setup()
{
    // So far it seems that default GUI layer is always 0
    int newLayerID = 0;

    // Find first available, non used layer slot
    while( newLayerID < XIMR_MAX_LAYERS 
      && XCM_GetSourceSurface(_pXCM, newLayerID) != NULL)
    {
        newLayerID++;
    }

    DryosDebugMsg(0, 15, "Found %d layers", newLayerID);
    if(newLayerID >= XIMR_MAX_LAYERS)
    {
        DryosDebugMsg(0, 15, "Too many layers: %d/%d, aborting!",
                newLayerID, XIMR_MAX_LAYERS);
        return 1;
    }

    // compute our layer size
    uint32_t bmp_w = BMP_W_PLUS - BMP_W_MINUS;
    uint32_t bmp_h = BMP_H_PLUS - BMP_H_MINUS;

    // create layer
    pNewLayer = _compositor_create_layer(bmp_w, bmp_h);
    if(pNewLayer == NULL){
        DryosDebugMsg(0, 15, "Failed to create a new layer. Falling back to _rgb_vram_info");
        return 1;
    }
    /*
     * The code below seems to be R specific. RP/R6 seems to use single struct
     * for that.
     */

#ifdef CONFIG_COMPOSITOR_XCM_V1
    VMIX_Layers[newLayerID] = pNewLayer;
#ifdef CONFIG_R
    VMIX_LayersEnable[newLayerID] = 1;
#endif // CONFIG_R
#endif // CONFIG_COMPOSITOR_XCM_V1

#ifdef CONFIG_COMPOSITOR_XCM_V2
    XCM_SetSourceSurface(_pXCM, newLayerID, pNewLayer);
    XCM_SetSourceArea(_pXCM, newLayerID, -BMP_W_MINUS, -BMP_H_MINUS, BMP_W_PLUS + BMP_W_MINUS, BMP_H_PLUS + BMP_H_MINUS);
    XOC_SetLayerEnable(0, 0, newLayerID, 1); // seems layer is enabled by default
#endif // CONFIG_COMPOSITOR_XCM_V2

    // save rgb_vram_info as last step, in case something above fails.
    rgb_vram_info   = pNewLayer;
    _rgb_vram_layer_id = newLayerID;

    // erase buffer and force redraw
    rgba_buffer_clear();
    return 0;
}

/*
// TODO: Write implementationf for pure Ximr, if we ever want it.
#elif defined(CONFIG_COMPOSITOR_XIMR)
*/
#endif // CONFIG_COMPOSITOR_XCM

#endif // CONFIG_COMPOSITOR_DEDICATED_LAYER

#ifdef CONFIG_5D4

/*
 * TEST146 — 5D4 pure-XIMR Global Draw backend API prototype
 *
 * Refactor hardware-PASS TEST145 into four backend operations:
 *
 *     setup
 *     begin_frame
 *     present
 *     disable
 *
 * Still diagnostic-only:
 * no Zebra integration,
 * no indexed framebuffer,
 * no changes to bmp.c or vram.c.
 */

extern volatile int lv_5d4;
extern int XimrExe(void *);


typedef int (*test146_surface_fn)(
    void *, uint32_t, struct MARV *, uint32_t
);

typedef int (*test146_enable_fn)(
    void *, uint32_t, uint32_t
);

typedef int (*test146_rect_fn)(
    void *, uint32_t,
    uint32_t, uint32_t,
    uint32_t, uint32_t,
    uint32_t, uint32_t
);

typedef int (*test146_blend_fn)(
    void *, uint32_t,
    uint32_t, uint32_t, uint32_t
);

typedef int (*test146_mode_fn)(
    void *, uint32_t,
    struct MARV *, uint32_t
);

#define TEST146_THUMB(addr, type) \
    ((type)((uintptr_t)(addr) | 1))


/*
 * Backend state.
 */
static struct MARV *test146_marv_a = NULL;
static struct MARV *test146_marv_b = NULL;

static uint8_t *test146_buf_a = NULL;
static uint8_t *test146_buf_b = NULL;

/*
 * TEST154 — cached CPU draw aliases.
 *
 * test146_buf_* remain the UNCACHEABLE addresses supplied
 * to MARV/XIMR.
 *
 * test154_draw_* point to the same physical allocations
 * through the normal cached CPU mapping.
 */
static uint8_t *test154_draw_a = NULL;
static uint8_t *test154_draw_b = NULL;

static uint32_t test146_surface_w = 0;
static uint32_t test146_surface_h = 0;
static uint32_t test146_surface_bytes = 0;

static uint32_t test146_ox = 0;
static uint32_t test146_oy = 0;

static int test146_display_a = 1;
static int test146_active = 0;


/*
 * GHOST03-AB-PRESENT-SEQUENCE-PROBE
 *
 * RAM-only diagnostic.
 *
 * Detect whether any successful layer1 present occurs between
 * the first ML-menu begin_rgba() and its later present_rgba().
 *
 * Buffer IDs:
 *   1 = A
 *   2 = B
 *   0 = unknown
 */
volatile uint32_t gd5d4_ghost03_present_seq_5d4 = 0;

volatile uint32_t gd5d4_ghost03_clear_seq_5d4 = 0xFFFFFFFFU;
volatile uint32_t gd5d4_ghost03_clear_disp_5d4 = 0xFFFFFFFFU;
volatile uint32_t gd5d4_ghost03_clear_vis_5d4 = 0xFFFFFFFFU;

volatile uint32_t gd5d4_ghost03_begin_seq_5d4 = 0xFFFFFFFFU;
volatile uint32_t gd5d4_ghost03_begin_disp_5d4 = 0xFFFFFFFFU;
volatile uint32_t gd5d4_ghost03_begin_buf_5d4 = 0xFFFFFFFFU;

volatile uint32_t gd5d4_ghost03_pre_seq_5d4 = 0xFFFFFFFFU;
volatile uint32_t gd5d4_ghost03_pre_disp_5d4 = 0xFFFFFFFFU;
volatile uint32_t gd5d4_ghost03_pre_back_5d4 = 0xFFFFFFFFU;

volatile uint32_t gd5d4_ghost03_post_seq_5d4 = 0xFFFFFFFFU;
volatile uint32_t gd5d4_ghost03_post_disp_5d4 = 0xFFFFFFFFU;
volatile uint32_t gd5d4_ghost03_post_rc_5d4 = 0xFFFFFFFFU;

volatile uint32_t gd5d4_ghost03_flags_5d4 = 0;


/*
 * GHOST04-PRE-MENU-PRESENT-ORIGIN
 *
 * Attribute the first successful backend present occurring
 * after FAD06A clear-both and before TESTLV6 menu begin.
 *
 * kind:
 *   1 = test149_5d4_gdraw_present_rgba()
 *   2 = test161_5d4_gdraw_blank_keepalive()
 */
volatile uint32_t gd5d4_ghost04_seq_5d4 = 0xFFFFFFFFU;
volatile uint32_t gd5d4_ghost04_kind_5d4 = 0xFFFFFFFFU;
volatile uint32_t gd5d4_ghost04_caller_5d4 = 0xFFFFFFFFU;


static uint32_t
gd5d4_ghost03_buffer_id_5d4(const void *p)
{
    if (p == (const void *)test154_draw_a)
        return 1;

    if (p == (const void *)test154_draw_b)
        return 2;

    return 0;
}


void
gd5d4_ghost03_reset_5d4(void)
{
    gd5d4_ghost03_clear_seq_5d4 = 0xFFFFFFFFU;
    gd5d4_ghost03_clear_disp_5d4 = 0xFFFFFFFFU;
    gd5d4_ghost03_clear_vis_5d4 = 0xFFFFFFFFU;

    gd5d4_ghost03_begin_seq_5d4 = 0xFFFFFFFFU;
    gd5d4_ghost03_begin_disp_5d4 = 0xFFFFFFFFU;
    gd5d4_ghost03_begin_buf_5d4 = 0xFFFFFFFFU;

    gd5d4_ghost03_pre_seq_5d4 = 0xFFFFFFFFU;
    gd5d4_ghost03_pre_disp_5d4 = 0xFFFFFFFFU;
    gd5d4_ghost03_pre_back_5d4 = 0xFFFFFFFFU;

    gd5d4_ghost03_post_seq_5d4 = 0xFFFFFFFFU;
    gd5d4_ghost03_post_disp_5d4 = 0xFFFFFFFFU;
    gd5d4_ghost03_post_rc_5d4 = 0xFFFFFFFFU;

    gd5d4_ghost03_flags_5d4 = 0;

    gd5d4_ghost04_seq_5d4 = 0xFFFFFFFFU;
    gd5d4_ghost04_kind_5d4 = 0xFFFFFFFFU;
    gd5d4_ghost04_caller_5d4 = 0xFFFFFFFFU;
}


void
gd5d4_ghost03_mark_clear_5d4(void)
{
    gd5d4_ghost03_clear_seq_5d4 =
        gd5d4_ghost03_present_seq_5d4;

    gd5d4_ghost03_clear_disp_5d4 =
        test146_display_a ? 1U : 0U;

    gd5d4_ghost03_clear_vis_5d4 =
        test146_display_a ? 1U : 2U;
}


void
gd5d4_ghost03_mark_menu_begin_5d4(const void *dst)
{
    gd5d4_ghost03_begin_seq_5d4 =
        gd5d4_ghost03_present_seq_5d4;

    gd5d4_ghost03_begin_disp_5d4 =
        test146_display_a ? 1U : 0U;

    gd5d4_ghost03_begin_buf_5d4 =
        gd5d4_ghost03_buffer_id_5d4(dst);

    if (
        gd5d4_ghost03_clear_seq_5d4 != 0xFFFFFFFFU &&
        gd5d4_ghost03_clear_seq_5d4 !=
            gd5d4_ghost03_begin_seq_5d4
    )
    {
        /* Present occurred after final clear, before menu begin. */
        gd5d4_ghost03_flags_5d4 |= 0x01U;
    }
}


void
gd5d4_ghost03_mark_menu_pre_5d4(void)
{
    gd5d4_ghost03_pre_seq_5d4 =
        gd5d4_ghost03_present_seq_5d4;

    gd5d4_ghost03_pre_disp_5d4 =
        test146_display_a ? 1U : 0U;

    gd5d4_ghost03_pre_back_5d4 =
        test146_display_a ? 2U : 1U;

    if (
        gd5d4_ghost03_begin_seq_5d4 !=
        gd5d4_ghost03_pre_seq_5d4
    )
    {
        /* Intervening successful present between begin and present. */
        gd5d4_ghost03_flags_5d4 |= 0x02U;
    }

    if (
        gd5d4_ghost03_begin_buf_5d4 !=
        gd5d4_ghost03_pre_back_5d4
    )
    {
        /* Buffer filled at begin is no longer software backbuffer. */
        gd5d4_ghost03_flags_5d4 |= 0x04U;
    }
}


void
gd5d4_ghost03_mark_menu_post_5d4(int rc)
{
    gd5d4_ghost03_post_seq_5d4 =
        gd5d4_ghost03_present_seq_5d4;

    gd5d4_ghost03_post_disp_5d4 =
        test146_display_a ? 1U : 0U;

    gd5d4_ghost03_post_rc_5d4 =
        (uint32_t)rc;

    if (rc == 0)
    {
        if (
            gd5d4_ghost03_post_seq_5d4 !=
            gd5d4_ghost03_pre_seq_5d4 + 1U
        )
        {
            gd5d4_ghost03_flags_5d4 |= 0x08U;
        }

        if (
            gd5d4_ghost03_post_disp_5d4 ==
            gd5d4_ghost03_pre_disp_5d4
        )
        {
            gd5d4_ghost03_flags_5d4 |= 0x10U;
        }
    }
}

/*
 * TEST147:
 * Tells the legacy indexed->Canon-RGBA refresh task that
 * dedicated layer 1 currently owns Global Draw publication.
 */
volatile int test147_5d4_gdraw_active = 0;


static test146_surface_fn
test146_set_surface(void)
{
    return TEST146_THUMB(
        0xfe23d7e8,
        test146_surface_fn
    );
}


static test146_enable_fn
test146_set_enable(void)
{
    return TEST146_THUMB(
        0xfe23d7c8,
        test146_enable_fn
    );
}


static test146_rect_fn
test146_set_rect(void)
{
    return TEST146_THUMB(
        0xfe23d886,
        test146_rect_fn
    );
}


static test146_blend_fn
test146_set_blend(void)
{
    return TEST146_THUMB(
        0xfe23d994,
        test146_blend_fn
    );
}


static test146_mode_fn
test146_set_mode(void)
{
    return TEST146_THUMB(
        0xfe23da24,
        test146_mode_fn
    );
}


/*
 * SETUP
 *
 * Create two independent RGBA surfaces and attach layer 1.
 */
static int
test146_backend_setup(void)
{
    if (test146_active)
        return 0;

    struct MARV *canon = _rgb_vram_info;

    if (!canon ||
        canon->signature != 0x5652414D ||
        !canon->bitmap_data ||
        canon->width < 720 ||
        canon->height < 480 ||
        canon->width > 1024 ||
        canon->height > 640)
    {
        return -1;
    }

    test146_surface_w = canon->width;
    test146_surface_h = canon->height;

    test146_surface_bytes =
        test146_surface_w *
        test146_surface_h *
        sizeof(uint32_t);

    /*
     * Allocate once.
     * As in TEST89D/145, do not free these buffers at runtime.
     */
    if (!test146_marv_a)
        test146_marv_a =
            malloc(sizeof(struct MARV));

    if (!test146_marv_b)
        test146_marv_b =
            malloc(sizeof(struct MARV));

    if (!test146_marv_a ||
        !test146_marv_b)
    {
        return -2;
    }

    memcpy(
        test146_marv_a,
        canon,
        sizeof(struct MARV)
    );

    memcpy(
        test146_marv_b,
        canon,
        sizeof(struct MARV)
    );

    if (!test146_buf_a)
    {
        uint8_t *raw =
            malloc(test146_surface_bytes + 0x100);

        if (!raw)
            return -3;

        /*
         * TEST154:
         * retain both mappings of the same aligned memory.
         */
        test154_draw_a =
            (uint8_t *)
            ((((uintptr_t)raw + 0x100) >> 8) << 8);

        test146_buf_a =
            UNCACHEABLE(test154_draw_a);
    }

    if (!test146_buf_b)
    {
        uint8_t *raw =
            malloc(test146_surface_bytes + 0x100);

        if (!raw)
            return -4;

        /*
         * TEST154:
         * retain both mappings of the same aligned memory.
         */
        test154_draw_b =
            (uint8_t *)
            ((((uintptr_t)raw + 0x100) >> 8) << 8);

        test146_buf_b =
            UNCACHEABLE(test154_draw_b);
    }

    test146_marv_a->bitmap_data =
        test146_buf_a;

    test146_marv_a->opacity_data = 0;

    test146_marv_b->bitmap_data =
        test146_buf_b;

    test146_marv_b->opacity_data = 0;

    /*
     * TEST154:
     * CPU initializes through cached aliases.
     * setup's existing sync_caches() publishes the result.
     */
    memset(
        test154_draw_a,
        0,
        test146_surface_bytes
    );

    memset(
        test154_draw_b,
        0,
        test146_surface_bytes
    );

    test146_ox =
        (test146_surface_w >= 960) ? 120 : 0;

    test146_oy =
        (test146_surface_h >= 540) ? 30 : 0;

    void *ctx =
        (void *)XIMR_CONTEXT;

    /*
     * Same hardware-PASS layer configuration as TEST89D/145.
     */
    if (test146_set_surface()(
            ctx,
            1,
            test146_marv_a,
            0) ||

        test146_set_rect()(
            ctx,
            1,
            120, 30,
            720, 480,
            0, 0) ||

        test146_set_blend()(
            ctx,
            1,
            0, 3, 255) ||

        test146_set_mode()(
            ctx,
            1,
            test146_marv_a,
            1))
    {
        test146_set_enable()(
            ctx,
            1,
            0
        );

        return -5;
    }

    if (test146_set_enable()(
            ctx,
            1,
            1))
    {
        return -6;
    }

    test146_display_a = 1;
    test146_active = 1;
    test147_5d4_gdraw_active = 1;

    sync_caches();
    XimrExe(ctx);

    return 0;
}


/*
 * BEGIN FRAME
 *
 * Return the RGBA surface NOT currently visible.
 */
static uint32_t *
test146_backend_begin_frame(void)
{
    if (!test146_active)
        return NULL;

    /*
     * TEST154:
     *
     * CPU draws through the cached mapping.
     *
     * The MARV presented to XIMR continues to reference the
     * corresponding UNCACHEABLE mapping of the same memory.
     *
     * test146_backend_present() already performs sync_caches()
     * before switching the XIMR surface.
     */
    uint8_t *back =
        test146_display_a
        ? test154_draw_b
        : test154_draw_a;

    if (!back)
        return NULL;

    return (uint32_t *)back;
}


/*
 * PRESENT
 *
 * Switch layer 1 only after the complete back buffer is ready.
 */
static int
test146_backend_present(
    uint32_t ghost04_kind,
    uint32_t ghost04_caller
)
{
    if (!test146_active)
        return -1;

    struct MARV *back_marv =
        test146_display_a
        ? test146_marv_b
        : test146_marv_a;

    void *ctx =
        (void *)XIMR_CONTEXT;

    sync_caches();

    if (test146_set_surface()(
            ctx,
            1,
            back_marv,
            0))
    {
        return -2;
    }

    XimrExe(ctx);

    test146_display_a =
        !test146_display_a;

    gd5d4_ghost03_present_seq_5d4++;

    if (
        gd5d4_ghost03_clear_seq_5d4 != 0xFFFFFFFFU &&
        gd5d4_ghost03_begin_seq_5d4 == 0xFFFFFFFFU &&
        gd5d4_ghost04_seq_5d4 == 0xFFFFFFFFU
    )
    {
        gd5d4_ghost04_seq_5d4 =
            gd5d4_ghost03_present_seq_5d4;

        gd5d4_ghost04_kind_5d4 =
            ghost04_kind;

        gd5d4_ghost04_caller_5d4 =
            ghost04_caller;
    }

    return 0;
}


/*
 * DISABLE
 *
 * Remove ML layer 1 without touching Canon GUI layer 0.
 */
static void
test146_backend_disable(void)
{
    if (!test146_active)
        return;

    void *ctx =
        (void *)XIMR_CONTEXT;

    test146_set_enable()(
        ctx,
        1,
        0
    );

    sync_caches();
    XimrExe(ctx);

    test146_active = 0;
    test147_5d4_gdraw_active = 0;
}





static const char
gd5d4_z21b_build_marker[]
__attribute__((used)) =
    "GD-D6-ZEBRA21B-NO-Z10-TIMERS";


/*
 * TEST149 — direct RGBA Global Draw frame access.
 *
 * No indexed framebuffer is involved.
 *
 * begin_rgba():
 *   - setup dedicated XIMR layer if necessary
 *   - acquire invisible backbuffer
 *   - clear ONLY visible 720x480 RGBA region
 *
 * present_rgba():
 *   - atomically switch XIMR layer 1 to completed backbuffer
 */

int
test149_5d4_gdraw_begin_rgba(
    uint32_t **buffer,
    uint32_t *pitch,
    uint32_t *ox,
    uint32_t *oy
)
{
    if (!buffer || !pitch || !ox || !oy)
        return -10;

    if (!test146_active)
    {
        int rc = test146_backend_setup();

        if (rc != 0)
            return rc;
    }

    uint32_t *dst =
        test146_backend_begin_frame();

    if (!dst)
        return -11;

    /*
     * Clear only ML's visible 720x480 area.
     *
     * Everything outside this region was made transparent
     * during backend setup and remains untouched.
     *
     * This replaces the old 345600 indexed2rgb conversions.
     */
    for (uint32_t y = 0; y < 480; y++)
    {
        memset(
            dst +
                (test146_oy + y) *
                    test146_surface_w +
                test146_ox,
            0,
            720 * sizeof(uint32_t)
        );
    }

    *buffer = dst;
    *pitch = test146_surface_w;
    *ox = test146_ox;
    *oy = test146_oy;

    return 0;
}



/*
 * TEST162 / GD-D6-ZEBRA8-ONEPASS
 *
 * Acquire the dedicated layer1 backbuffer without clearing the
 * visible 720x480 area.
 *
 * Caller MUST overwrite the entire visible frame before present.
 * Existing TEST149 begin_rgba() remains unchanged.
 */
int
test162_5d4_gdraw_begin_rgba_noclear(
    uint32_t **buffer,
    uint32_t *pitch,
    uint32_t *ox,
    uint32_t *oy
)
{
    if (!buffer || !pitch || !ox || !oy)
        return -10;

    if (!test146_active)
    {
        int rc = test146_backend_setup();

        if (rc != 0)
            return rc;
    }

    uint32_t *dst =
        test146_backend_begin_frame();

    if (!dst)
        return -11;

    *buffer = dst;
    *pitch = test146_surface_w;
    *ox = test146_ox;
    *oy = test146_oy;

    return 0;
}



/*
 * GD-D6-ZEBRA31D-VISIBLE-INPLACE
 *
 * Diagnostic only.
 *
 * Return the cached CPU alias of the RGBA surface that the dedicated
 * 5D4 layer1 backend currently considers VISIBLE.
 *
 * Unlike test146_backend_begin_frame(), this does not select the
 * opposite backbuffer and does not change front/back state.
 *
 * Caller must synchronize/reassert before judging display output.
 */
int
test31d_5d4_gdraw_begin_visible_rgba(
    uint32_t **buffer,
    uint32_t *pitch,
    uint32_t *ox,
    uint32_t *oy
)
{
    if (!buffer || !pitch || !ox || !oy)
        return -10;

    if (!test146_active)
    {
        int rc =
            test146_backend_setup();

        if (rc != 0)
            return rc;
    }

    uint8_t *front =
        test146_display_a
        ? test154_draw_a
        : test154_draw_b;

    if (!front)
        return -11;

    *buffer =
        (uint32_t *)front;

    *pitch =
        test146_surface_w;

    *ox =
        test146_ox;

    *oy =
        test146_oy;

    return 0;
}


int
test149_5d4_gdraw_present_rgba(void)
{

    int rc =
        test146_backend_present(
            1U,
            (uint32_t)(uintptr_t)
                __builtin_return_address(0)
        );

    return rc;
}


/*
 * TEST161 — transparent standby.
 *
 * Keep dedicated XIMR layer 1 enabled, but publish a completely
 * transparent visible frame.
 *
 * This avoids set_enable(layer1, 0) / re-enable transitions while
 * staying in Canon LiveView.
 */
int
test161_5d4_gdraw_blank_keepalive(void)
{
    if (!test146_active)
        return 0;

    uint32_t *dst =
        test146_backend_begin_frame();

    if (!dst)
        return -1;

    /*
     * CPU uses the cached alias introduced by TEST154.
     * Clear only the visible 720x480 layer rectangle.
     */
    for (uint32_t y = 0; y < 480; y++)
    {
        memset(
            dst +
                (test146_oy + y) *
                    test146_surface_w +
                test146_ox,
            0,
            720 * sizeof(uint32_t)
        );
    }

    return test146_backend_present(
        2U,
        (uint32_t)(uintptr_t)
            __builtin_return_address(0)
    );
}


/*
 * GD-D6-ZEBRA26E-XIMR-REASSERT-CLEAR-BOTH
 *
 * Re-assert the surface which ML believes is currently visible.
 * Do NOT toggle front/back state.
 *
 * Diagnostic purpose:
 * Canon may execute its own compositor transaction during
 * half-shutter ExpSim while ML's software ownership flags remain
 * unchanged.
 */
int
test26e_5d4_gdraw_reassert_visible(void)
{
    if (!test146_active)
        return 0;

    struct MARV *visible_marv =
        test146_display_a
        ? test146_marv_a
        : test146_marv_b;

    if (!visible_marv)
        return -1;

    void *ctx =
        (void *)XIMR_CONTEXT;

    /*
     * GD-D6-ZEBRA26F-FULL-LAYER1-REASSERT
     *
     * Z26E restored only surface + enable.
     *
     * Hardware showed Zebra disappears specifically while
     * Canon LiveView AF is actually running.
     *
     * Restore the complete hardware-PASS layer1 description,
     * matching test146_backend_setup():
     *
     * surface + rect + blend + mode + enable.
     */
    if (test146_set_surface()(
            ctx,
            1,
            visible_marv,
            0))
        return -2;

    if (test146_set_rect()(
            ctx,
            1,
            120, 30,
            720, 480,
            0, 0))
        return -3;

    if (test146_set_blend()(
            ctx,
            1,
            0, 3, 255))
        return -4;

    if (test146_set_mode()(
            ctx,
            1,
            visible_marv,
            1))
        return -5;

    if (test146_set_enable()(
            ctx,
            1,
            1))
        return -6;

    sync_caches();
    XimrExe(ctx);

    return 0;
}


int
test26e_5d4_gdraw_clear_both_keepalive(void)
{
    if (!test146_active)
        return 0;

    if (!test154_draw_a || !test154_draw_b)
        return -1;

    uint32_t *a =
        (uint32_t *)test154_draw_a;

    uint32_t *b =
        (uint32_t *)test154_draw_b;

    for (uint32_t y = 0; y < 480; y++)
    {
        uint32_t off =
            (test146_oy + y) *
                test146_surface_w +
            test146_ox;

        memset(
            a + off,
            0,
            720 * sizeof(uint32_t)
        );

        memset(
            b + off,
            0,
            720 * sizeof(uint32_t)
        );
    }

    struct MARV *visible_marv =
        test146_display_a
        ? test146_marv_a
        : test146_marv_b;

    if (!visible_marv)
        return -2;

    void *ctx =
        (void *)XIMR_CONTEXT;

    gd5d4_ghost03_mark_clear_5d4();

    sync_caches();

    if (test146_set_surface()(
            ctx,
            1,
            visible_marv,
            0))
    {
        return -3;
    }

    if (test146_set_enable()(
            ctx,
            1,
            1))
    {
        return -4;
    }

    XimrExe(ctx);

    return 0;
}




/*
 * GD-D6-ZEBRA31E-VISIBLE-EXECUTE-ONLY
 *
 * Diagnostic publication path.
 *
 * The caller has modified the RGBA source surface which is already
 * selected as the visible layer1 input.
 *
 * Do NOT:
 * - switch A/B surfaces
 * - call set_surface()
 * - change rectangle
 * - change blend
 * - change mode
 * - change enable
 *
 * Only make CPU writes visible and ask XIMR/Zico to execute the
 * already configured context.
 */
extern void
gd5d4_g4_compositor_stamp(
    int phase
);

int
test31e_5d4_gdraw_execute_visible(void)
{
    if (!test146_active)
        return -1;

    void *ctx =
        (void *)XIMR_CONTEXT;

    gd5d4_g4_compositor_stamp(0);

    sync_caches();

    gd5d4_g4_compositor_stamp(1);

    XimrExe(ctx);

    gd5d4_g4_compositor_stamp(2);

    return 0;
}

/*
 * FAD04A-SYNC-PREHOST-FADEOUT
 *
 * Scale alpha only on the currently visible dedicated RGBA layer1
 * surface. No front/back switch and no layer reconfiguration.
 *
 * Caller controls serialization and timing.
 */
int
testfad04a_5d4_gdraw_scale_visible_alpha(
    unsigned int num,
    unsigned int den
)
{
    if (!den)
        return -1;

    uint32_t *buf = 0;
    uint32_t pitch = 0;
    uint32_t ox = 0;
    uint32_t oy = 0;

    int rc =
        test31d_5d4_gdraw_begin_visible_rgba(
            &buf,
            &pitch,
            &ox,
            &oy
        );

    if (rc != 0 || !buf)
        return rc ? rc : -2;

    for (uint32_t y = 0; y < 480; y++)
    {
        uint32_t *row =
            buf +
            (oy + y) * pitch +
            ox;

        for (uint32_t x = 0; x < 720; x++)
        {
            uint32_t px = row[x];
            uint32_t a = px >> 24;

            if (!a)
                continue;

            uint32_t new_a =
                (a * num + den / 2) / den;

            if (new_a > 255)
                new_a = 255;

            row[x] =
                (px & 0x00FFFFFFU) |
                (new_a << 24);
        }
    }

    return test31e_5d4_gdraw_execute_visible();
}


void
test147_5d4_gdraw_disable(void)
{
    test146_backend_disable();
}


/*
 * TESTLV5 — temporary Canon GUI layer0 gate.
 *
 * Existing ML Global Draw backend owns XIMR layer 1.
 * Canon GUI remains on XIMR layer 0.
 *
 * This helper changes layer 0 enable state only.
 */
int
testlv5_5d4_canon_gui_layer_enable(int enable)
{
    void *ctx =
        (void *)XIMR_CONTEXT;

    int rc =
        test146_set_enable()(
            ctx,
            0,
            enable ? 1 : 0
        );

    if (rc != 0)
        return rc;

    sync_caches();
    XimrExe(ctx);

    return 0;
}

#endif /* CONFIG_5D4 */
