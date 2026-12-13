/** \file
 * Big file that needs to be splitted by features
 *
 */
/*
 * Copyright (C) 2009 Trammell Hudson <hudson+ml@osresearch.net>
 * 
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 * 
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * 
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#include "zebra.h"
#include "vectorscope.h"
#include "electronic_level.h"
#include "dryos.h"
#include "bmp.h"
#include "version.h"
#include "config.h"
#include "menu.h"
#include "property.h"
#include "gui.h"
#include "lens.h"
#include "math.h"
#include "beep.h"
#include "raw.h"
#include "shoot.h"
#include "focus.h"
#include "lvinfo.h"
#include "powersave.h"

#include "imgconv.h"
#include "falsecolor.h"
#include "histogram.h"

/* todo: move battery stuff in battery.c */
#include "battery.h"

#ifdef FEATURE_LCD_SENSOR_SHORTCUTS
#include "lcdsensor.h"
#endif

extern uint32_t ml_refresh_display_needed;

#ifdef CONFIG_5D4
extern uint32_t log_length(int v);
#endif

#if defined(FEATURE_RAW_HISTOGRAM) || defined(FEATURE_RAW_ZEBRAS) || defined(FEATURE_RAW_SPOTMETER)
#define FEATURE_RAW_OVERLAYS
#endif


#define DIGIC_ZEBRA_REGISTER 0xC0F140cc

// those colors will not be considered for histogram (so they should be very unlikely to appear in real situations)
#define MZ_WHITE 0xFE12FE34
#define MZ_BLACK 0x00120034
#define MZ_GREEN 0xB68DB69E

// spotmeter_formula modes
#define SPTMTR_F_RGB_PERCENT 4

#ifdef CONFIG_KILL_FLICKER // this will block all Canon drawing routines when the camera is idle 
extern int kill_canon_gui_mode;
#endif                      // but it will display ML graphics




static void waveform_init();
//~ static void histo_init();
static void do_disp_mode_change();
static void show_overlay();
static void transparent_overlay_from_play();
static void transparent_overlay_offset_clear(void* priv, int delta);
//~ static void draw_histogram_and_waveform();
static void schedule_transparent_overlay();
//~ static void defish_draw();
//~ static void defish_draw_lv_color();
static int zebra_color_word_row(int c, int y);
static void spotmeter_step();
static int zebra_rgb_color(int underexposed, int clipR, int clipG, int clipB, int y);
static int zebra_rgb_solid_color(int underexposed, int clipR, int clipG, int clipB);

//~ static void defish_draw_play();

extern void zoom_sharpen_step();
extern void bv_auto_update();

void lens_display_set_dirty();
void update_disp_mode_bits_from_params();
//~ void uyvy2yrgb(uint32_t , int* , int* , int* , int* );
int toggle_disp_mode();
static void toggle_disp_mode_menu(void *priv, int delta);

// in movie mode: skip the 16:9 bar when computing overlays
// in photo mode: compute the overlays on full-screen image
int FAST get_y_skip_offset_for_overlays()
{
    // in playback mode, and skip 16:9 bars for movies, but cover the entire area for photos
    if (!lv) return is_pure_play_movie_mode() ? os.off_169 : 0;

    // in liveview, try not to overlap top and bottom bars
    int off = 0;
    if (lv && is_movie_mode() && video_mode_resolution <= 1) off = os.off_169;
    int t = get_ml_topbar_pos();
    int b = get_ml_bottombar_pos();
    int mid = os.y0 + (os.y_ex >> 1);
    if (t < mid && t + 25 > os.y0 + off) off = t + 25 - os.x0;
    if (t > mid) b = MIN(b, t);
    if (b < os.y_max - off) off = os.y_max - b;
    return off;
}

int FAST get_y_skip_offset_for_histogram()
{
    // in playback mode, and skip 16:9 bars for movies, but cover the entire area for photos
    if (!lv) return is_pure_play_movie_mode() ? os.off_169 : 0;

    // in liveview, try not to overlap top and bottom bars
    int off = 0;
    if (lv && is_movie_mode() && video_mode_resolution <= 1) off = os.off_169;
    return off;
}

static int is_zoom_mode_so_no_zebras() 
{ 
    if (!lv) return 0;
    if (lv_dispsize == 1) return 0;     /* always on in x1 */
    if (lv_dispsize > 5) return 1;      /* always disable in x10 zoom and also in the special x1 mode from some recent models (0x81) */
    if (raw_lv_is_enabled()) return 0;  /* exception: in raw mode we can record crop videos */
    
    return 1;
}

// true if LV image reflects accurate luma of the final picture / video
int lv_luma_is_accurate()
{
    if (is_movie_mode()) return 1;
    
    int digic_iso_gain_photo = get_digic_iso_gain_photo();
    return get_expsim() && digic_iso_gain_photo == 1024;
}

#ifdef FEATURE_SHOW_OVERLAY_FPS
static int show_lv_fps = 0; // for debugging
#endif

#define WAVEFORM_WIDTH 180
#define WAVEFORM_HEIGHT 120
#define WAVEFORM_FACTOR (1 << waveform_size) // 1, 2 or 4
#define WAVEFORM_OFFSET (waveform_size <= 1 ? 80 : 0)

#define WAVEFORM_FULLSCREEN (waveform_draw && waveform_size == 2)

CONFIG_INT("lv.disp.profiles", disp_profiles_0, 0);

static CONFIG_INT("disp.mode", disp_mode, 0);
static CONFIG_INT("disp.mode.a", disp_mode_a, 1);
static CONFIG_INT("disp.mode.b", disp_mode_b, 1);
static CONFIG_INT("disp.mode.c", disp_mode_c, 1);
static CONFIG_INT("disp.mode.x", disp_mode_x, 1);

static CONFIG_INT( "transparent.overlay", transparent_overlay, 0);
static CONFIG_INT( "transparent.overlay.x", transparent_overlay_offx, 0);
static CONFIG_INT( "transparent.overlay.y", transparent_overlay_offy, 0);
static CONFIG_INT( "transparent.overlay.autoupd", transparent_overlay_auto_update, 0);
#ifdef FEATURE_GHOST_IMAGE
static int transparent_overlay_hidden = 0;
#endif

static CONFIG_INT( "global.draw",   global_draw, 3 );

#define ZEBRAS_IN_QUICKREVIEW (global_draw > 1)
#define ZEBRAS_IN_LIVEVIEW (global_draw & 1)

static CONFIG_INT( "zebra.draw",    zebra_draw, 1 );
#ifdef FEATURE_ZEBRA_FAST
static CONFIG_INT( "zebra.colorspace",    zebra_colorspace,   2 );// luma/rgb/lumafast
#else
static CONFIG_INT( "zebra.colorspace",    zebra_colorspace,   0 );// luma/rgb/lumafast
#endif
static CONFIG_INT( "zebra.thr.hi",    zebra_level_hi, 99 );
static CONFIG_INT( "zebra.thr.lo",    zebra_level_lo, 0 );
static CONFIG_INT( "zebra.rec", zebra_rec,  1 );
static CONFIG_INT( "zebra.raw.under", zebra_raw_underexposure,  1 );

#define MZ_ZOOM_WHILE_RECORDING 1
#define MZ_ZOOMREC_N_FOCUS_RING 2
#define MZ_TAKEOVER_ZOOM_IN_BTN 3
#define MZ_ALWAYS_ON            4
static CONFIG_INT( "zoom.overlay", zoom_overlay_enabled, 0);
static CONFIG_INT( "zoom.overlay.trig", zoom_overlay_trigger_mode, MZ_TAKEOVER_ZOOM_IN_BTN);
static CONFIG_INT( "zoom.overlay.size", zoom_overlay_size, 1);
static CONFIG_INT( "zoom.overlay.x", zoom_overlay_x, 1);
#ifdef CONFIG_5D3
static CONFIG_INT( "zoom.overlay.pos", zoom_overlay_pos, 4); // less flicker when MZ is at the bottom
#else
static CONFIG_INT( "zoom.overlay.pos", zoom_overlay_pos, 1);
#endif
static CONFIG_INT( "zoom.overlay.split", zoom_overlay_split, 0);

int get_zoom_overlay_trigger_mode() 
{ 
#ifdef FEATURE_MAGIC_ZOOM
    if (!get_global_draw()) return 0;
    if (!zoom_overlay_enabled) return 0;
    return zoom_overlay_trigger_mode;
#else
    return 0;
#endif
}

int get_zoom_overlay_trigger_by_focus_ring()
{
#ifdef FEATURE_MAGIC_ZOOM
    int z = get_zoom_overlay_trigger_mode();
    #ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
    return z == 2 || z == 3;
    #else
    return z == 2;
    #endif
#else
    return 0;
#endif
}

static int get_zoom_overlay_trigger_by_halfshutter()
{
#ifdef FEATURE_MAGIC_ZOOM
    #ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
    int z = get_zoom_overlay_trigger_mode();
    return z == 1 || z == 3;
    #else
    return 0;
    #endif
#else
    return 0;
#endif
}

static int zoom_overlay_triggered_by_zoom_btn = 0;
static int zoom_overlay_triggered_by_focus_ring_countdown = 0;
static int is_zoom_overlay_triggered_by_zoom_btn() 
{ 
    if (!get_global_draw()) return 0;
    return zoom_overlay_triggered_by_zoom_btn;
}

static int zoom_overlay_dirty = 0;

int should_draw_zoom_overlay()
{
#ifdef FEATURE_MAGIC_ZOOM
    if (!lv) return 0;
    if (!zoom_overlay_enabled) return 0;
    if (!zebra_should_run()) return 0;
    if (EXT_MONITOR_RCA) return 0;
    if (hdmi_code >= 5) return 0;
    #if defined(CONFIG_DISPLAY_FILTERS) && defined(CONFIG_CAN_REDIRECT_DISPLAY_BUFFER) && !defined(CONFIG_CAN_REDIRECT_DISPLAY_BUFFER_EASILY)
    extern int display_broken_for_mz(); /* tweaks.c */
    if (display_broken_for_mz()) return 0;
    #endif
    
    if (zoom_overlay_size == 3 && video_mode_crop && is_movie_mode()) return 0;
    
    if (zoom_overlay_trigger_mode == 4) return true;

    #ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
    if (zoom_overlay_triggered_by_zoom_btn || zoom_overlay_triggered_by_focus_ring_countdown) return true;
    #else
    int zt = zoom_overlay_triggered_by_zoom_btn;
    int zm = get_zoom_overlay_trigger_mode();
    if (zt && (zm==1 || zm==2) && NOT_RECORDING) zt = 0; // in ZR and ZR+F modes, if triggered while recording, it should only work while recording
    if (zt || zoom_overlay_triggered_by_focus_ring_countdown) return true;
    #endif
#endif
    return false;
}

int digic_zoom_overlay_enabled()
{
    #ifdef FEATURE_MAGIC_ZOOM_FULL_SCREEN
    return zoom_overlay_size == 3 &&
        should_draw_zoom_overlay();
    #else
    return 0;
    #endif
}

int nondigic_zoom_overlay_enabled()
{
    return zoom_overlay_size != 3 &&
        should_draw_zoom_overlay();
}

static CONFIG_INT( "focus.peaking", focus_peaking, 0);
//~ static CONFIG_INT( "focus.peaking.method", focus_peaking_method, 1);
static CONFIG_INT( "focus.peaking.filter.edges", focus_peaking_filter_edges, 0); // prefer texture details rather than strong edges
static CONFIG_INT( "focus.peaking.thr", focus_peaking_pthr, 5); // 1%
static CONFIG_INT( "focus.peaking.color", focus_peaking_color, 7); // R,G,B,C,M,Y,cc1,cc2
CONFIG_INT( "focus.peaking.grayscale", focus_peaking_grayscale, 0); // R,G,B,C,M,Y,cc1,cc2

#if defined(CONFIG_DISPLAY_FILTERS) && defined(FEATURE_FOCUS_PEAK_DISP_FILTER)
static CONFIG_INT( "focus.peaking.disp", focus_peaking_disp, 0); // display as dots or blended
#else
#define focus_peaking_disp 0
#endif

int focus_peaking_as_display_filter() 
{
    #if defined(CONFIG_DISPLAY_FILTERS) && defined(FEATURE_FOCUS_PEAK_DISP_FILTER)
    return lv && focus_peaking && focus_peaking_disp;
    #else
    return 0;
    #endif
}

static CONFIG_INT( "waveform.draw", waveform_draw,
#ifdef CONFIG_4_3_SCREEN
1
#else
0
#endif
 );
static CONFIG_INT( "waveform.size", waveform_size,  0 );
static CONFIG_INT( "waveform.bg",   waveform_bg,    COLOR_ALMOST_BLACK ); // solid black

#ifdef CONFIG_5D4
/*
 * LIVEGND MASK01-B
 *
 * Overlay only.
 * No LVAE writes, exposure changes or capture hooks.
 */
static CONFIG_INT("live.gnd.enabled", live_gnd_enabled, 0);
static CONFIG_INT("live.gnd.soft", live_gnd_soft, 0);
#endif

int histogram_or_small_waveform_enabled()
{
    return 
    (
        #ifdef FEATURE_HISTOGRAM
        (
            (hist_draw) &&
            #ifdef FEATURE_RAW_OVERLAYS
            !(RAW_HISTOBAR_ENABLED && can_use_raw_overlays_menu()) &&
            #endif
            1
        )
        ||
        #endif
        (waveform_draw && !waveform_size)
    )
    && get_expsim(); 
}

       CONFIG_INT( "clear.preview", clearscreen, 0);
static CONFIG_INT( "clear.preview.delay", clearscreen_delay, 1000); // ms
       //~ CONFIG_INT( "clear.preview.mode", clearscreen_mode, 0); // 2 is always

// keep old program logic
//~ #define clearscreen (clearscreen_enabled ? clearscreen_mode+1 : 0)

static CONFIG_INT( "spotmeter.size",        spotmeter_size, 5 );
static CONFIG_INT( "spotmeter.draw",        spotmeter_draw, 1 );
static CONFIG_INT( "spotmeter.formula",     spotmeter_formula, 0 ); // 0 percent, 1 IRE AJ, 2 IRE Piers
static CONFIG_INT( "spotmeter.position",        spotmeter_position, 1 ); // fixed / attached to AF frame

//~ static CONFIG_INT( "unified.loop", unified_loop, 2); // temporary; on/off/auto
//~ static CONFIG_INT( "zebra.density", zebra_density, 0); 
//~ static CONFIG_INT( "hd.vram", use_hd_vram, 0); 

/**
 * Normal BMP VRAM has its origin in 720x480 center crop
 * But on HDMI you are allowed to go back 120x30 pixels (BMP_W_MINUS x BMP_H_MINUS).
 * 
 * For mirror VRAM we'll keep the same addressing mode:
 * allocate full size (960x540) and use the pointer to 720x480 center crop.
 */


static uint8_t* bvram_mirror_start = 0;
static uint8_t* bvram_mirror = 0;
uint8_t* get_bvram_mirror() { return bvram_mirror; }
//~ #define bvram_mirror bmp_vram_idle()

#include "cropmarks.c"
#include "timer.h"
#include "arm-mcr.h"

PROP_HANDLER(PROP_LV_OUTPUT_TYPE)
{
    extern int ml_started;
    if (ml_started) redraw();
}

#ifdef CONFIG_VARIANGLE_DISPLAY
static volatile int lcd_position = 0;
static volatile int display_dont_mirror_dirty;
PROP_HANDLER(PROP_LCD_POSITION)
{
    if (lcd_position != (int)buf[0]) display_dont_mirror_dirty = 1;
    lcd_position = buf[0];
    redraw_after(100);
}
#endif

/* from powersave.c */
extern int idle_globaldraw_disable;

#ifdef LV_OVERLAYS_MODE
#ifndef LV_OVERLAYS_MODE_CLEAN
#define LV_OVERLAYS_MODE_CLEAN 3
#endif
#endif

int get_global_draw() // menu setting, or off if 
{
#ifdef FEATURE_GLOBAL_DRAW
    
    #ifdef LV_OVERLAYS_MODE
        /* kitor: As checked on R180:
         *    0x0 - 1st overlays mode in LV (top+bottom)
         *    0x1 - above + sides
         *    0x2 - above + level
         *    0x3 - clean overlays
         *    0x6 - OlcApp? The screen like outside LV on DSLR
         * EOSM and 5D2 already used this value in the past, and it was also "3"
         * for clean overlays.
         */
        /*
         * Platform may override Canon's clean-overlay state.
         * Existing ports default to 3; 5D4.133 uses 4.
         */
        lv_disp_mode =
            LV_OVERLAYS_MODE != LV_OVERLAYS_MODE_CLEAN;
    #endif

    extern int ml_started;
    if (!ml_started) return 0;
    if (!global_draw) return 0;
    
    if (PLAY_MODE) return 1; // exception, always draw stuff in play mode
    
    #ifdef CONFIG_CONSOLE
    extern int console_visible;
    if (console_visible && !lv) return 0;
    #endif
    
    if (lv && ZEBRAS_IN_LIVEVIEW)
    {
        return 
            lv_disp_mode == 0 &&
            !idle_globaldraw_disable && 
            bmp_is_on() &&
            DISPLAY_IS_ON && 
            !RECORDING_H264_STARTING &&
            #ifdef CONFIG_KILL_FLICKER
            !(lv && kill_canon_gui_mode && !canon_gui_front_buffer_disabled() && !gui_menu_shown()) &&
            #endif
            !LV_PAUSED && 
            #ifdef CONFIG_5D3
            !(hdmi_code >= 5 && video_mode_resolution>0) && // unusual VRAM parameters
            #endif
            job_state_ready_to_take_pic();
    }
    
    if (!lv && ZEBRAS_IN_QUICKREVIEW)
    {
        return DISPLAY_IS_ON;
    }
#endif
    return 0;
}

int get_global_draw_setting() // whatever is set in menu
{
    return global_draw;
}

/** Store the waveform data for each of the WAVEFORM_WIDTH bins with
 * 128 levels
 */
#ifdef FEATURE_WAVEFORM
static uint8_t* waveform = 0;
#endif
#define WAVEFORM_UNSAFE(x,y) (waveform[(x) + (y) * WAVEFORM_WIDTH])
#define WAVEFORM(x,y) (waveform[COERCE((x), 0, WAVEFORM_WIDTH-1) + COERCE((y), 0, WAVEFORM_HEIGHT-1) * WAVEFORM_WIDTH])

/** Generate the histogram data from the YUV frame buffer.
 *
 * Walk the frame buffer two pixels at a time, in 32-bit chunks,
 * to avoid err70 while recording.
 *
 * Average two adjacent pixels to try to reduce noise slightly.
 *
 * Update the hist_max for the largest number of bin entries found
 * to scale the histogram to fit the display box from top to
 * bottom.
 */

#if defined(FEATURE_HISTOGRAM) || defined(FEATURE_WAVEFORM) || defined(FEATURE_VECTORSCOPE)
#ifdef FEATURE_HISTOGRAM
static void hist_add_pixel(uint32_t pixel, int Y)
{
    if (histogram.is_rgb)
    {
        int R, G, B;
        //~ uyvy2yrgb(pixel, &Y, &R, &G, &B);
        COMPUTE_UYVY2YRGB(pixel, Y, R, G, B);
        // YRGB range: 0-255
        uint32_t R_level = (R * HIST_WIDTH) >> 8;
        uint32_t G_level = (G * HIST_WIDTH) >> 8;
        uint32_t B_level = (B * HIST_WIDTH) >> 8;
        
        histogram.hist_r[R_level & (HIST_WIDTH-1)]++;
        histogram.hist_g[G_level & (HIST_WIDTH-1)]++;
        histogram.hist_b[B_level & (HIST_WIDTH-1)]++;
    }
    
    /* luma component is always computed, since we need histogram.max */
    /* and it's much less expensive than RGB anyway */
    histogram.total_px++;
    uint32_t hist_level = (Y * HIST_WIDTH) >> 8;

    // Ignore the 0 bin.  It generates too much noise
    unsigned count = ++ (histogram.hist[ hist_level & (HIST_WIDTH-1)]);
    if( hist_level && count > histogram.max )
        histogram.max = count;
}
#endif

#ifdef FEATURE_WAVEFORM
static inline void waveform_add_pixel(int x, int Y)
{
    if (!waveform) return;
    int column;
#ifdef CONFIG_5D4
    /* GRAPHS09: exact 180/720 bin mapping without per-sample division.
     * Retain the generic expression for all other geometries.
     */
    if (os.x0 == 0 && os.x_ex == 720) column = x >> 2;
    else
#endif
        column = ((x-os.x0) * WAVEFORM_WIDTH) / os.x_ex;
    uint8_t* w = &WAVEFORM(column, (Y * WAVEFORM_HEIGHT) >> 8);
    if ((*w) < 250) (*w)++;
}
#endif

#if defined(FEATURE_HISTOGRAM)
/* R26D: diagnostics, one update per graph scan. */
static volatile uint32_t gd5d4_r26d_probe = 0;
static volatile uint32_t gd5d4_r26d_fast = 0;
static volatile uint32_t gd5d4_r26d_last_miss = 0;

static void
hist_build()
{
    struct vram_info * lv = get_yuv422_vram();
    uint32_t* buf = (uint32_t*)lv->vram;
    if (!buf) return;

    int x,y;

    memset(&histogram, 0, sizeof(histogram));

    #ifdef FEATURE_WAVEFORM
    if (waveform_draw)
    {
        waveform_init();
    }
    #endif
    
    #ifdef FEATURE_VECTORSCOPE
    int vectorscope_draw = vectorscope_should_draw();
    
    if (vectorscope_draw)
    {
        vectorscope_start();
    }
    #else
    int vectorscope_draw = 0;
    #endif
    
    #ifdef FEATURE_RAW_HISTOGRAM
    if (RAW_HISTOGRAM_ENABLED && can_use_raw_overlays())
    {
        hist_build_raw();
    }
    #endif
    
    histogram.is_rgb =
        histogram.is_raw ||    /* RAW histogram is always RGB-based */
        ((hist_type == 1 ||    /* Use YUV RGB histogram if selected */
          hist_type == 2) &&   /* Fall back to YUV RGB if we can't use the RAW RGB histogram */
         !EXT_MONITOR_RCA);    /* However, we cannot use YUV RGB histogram on RCA monitors, because they use YUV411 instead of YUV422 */
    
    if (!waveform_draw && !vectorscope_draw && (!hist_draw || histogram.is_raw))
    {
        /* optimization: no YUV-based histogram/waveform/scope enabled
         * => no need to scan the entire image */
        return;
    }
    
    int mz = nondigic_zoom_overlay_enabled();
    int off = get_y_skip_offset_for_histogram();

#if defined(CONFIG_5D4) && defined(FEATURE_HISTOGRAM) && defined(FEATURE_WAVEFORM)
    /*
     * SHOOT05-R26B
     * Exact-sample fast path for 5D4 YUV Histogram
     * and small Waveform, 720px active image only.
     *
     * All excluded configurations use the original
     * generic path below.
     */
    extern volatile int test147_5d4_gdraw_active;

    /*
     * Count scans in the intended YUV Histogram
     * plus small Waveform configuration.
     */
    const int r26d_interest =
        hist_draw && waveform_draw &&
        hist_type == 0 &&
        waveform_size <= 1 &&
        !zebra_draw;

    if (r26d_interest &&
        gd5d4_r26d_probe < 1000000U)
        gd5d4_r26d_probe++;

    if (hist_draw && waveform_draw && waveform &&
        hist_type == 0 &&
        !histogram.is_raw && !histogram.is_rgb &&
        !vectorscope_draw && !mz && !zebra_draw &&
        waveform_size <= 1 && !WAVEFORM_FULLSCREEN &&
        os.x0 == 0 && os.x_ex == 720 &&
        os.x_max > 0 && os.x_max <= 720 &&
        WAVEFORM_WIDTH == 180 &&
        lv_5d4 && test147_5d4_gdraw_active &&
        (global_draw & 1) &&
        DISPLAY_IS_ON && !gui_menu_shown())
    {
        if (gd5d4_r26d_fast < 1000000U)
            gd5d4_r26d_fast++;

        for (y = os.y0 + off; y < os.y_max - off; y += 2)
        {
            const int r26b_row_base = BM2LV_R(y) >> 2;

            for (x = os.x0; x < os.x_max; x += 2)
            {
                /*
                 * Exact same YUV address and sampling
                 * interval as the generic combined path.
                 */
                const uint32_t pixel =
                    buf[r26b_row_base + ((x * 5) >> 3)];

                const int Y = UYVY_GET_AVG_Y(pixel);

                /*
                 * Same arithmetic as hist_add_pixel
                 * when histogram.is_rgb is false.
                 */
                histogram.total_px++;

                const uint32_t level =
                    (Y * HIST_WIDTH) >> 8;

                const unsigned count =
                    ++histogram.hist[
                        level & (HIST_WIDTH - 1)
                    ];

                if (level && count > histogram.max)
                    histogram.max = count;

                /*
                 * Same 720->180 column mapping,
                 * luminance mapping and 250 saturation.
                 *
                 * Bounds follow from the scope gates
                 * and UYVY luminance range 0..255.
                 */
                if (waveform)
                {
                    uint8_t *w = &waveform[
                        (x >> 2) +
                        ((Y * WAVEFORM_HEIGHT) >> 8)
                        * WAVEFORM_WIDTH
                    ];

                    if (*w < 250)
                        (*w)++;
                }
            }
        }

        return;
    }

    if (r26d_interest)
    {
        uint32_t miss = 0;

        if (!waveform) miss |= 1U;
        if (histogram.is_raw ||
            histogram.is_rgb) miss |= 2U;
        if (vectorscope_draw) miss |= 4U;
        if (mz) miss |= 8U;
        if (WAVEFORM_FULLSCREEN) miss |= 16U;

        if (os.x0 != 0 ||
            os.x_ex != 720 ||
            os.x_max <= 0 ||
            os.x_max > 720 ||
            WAVEFORM_WIDTH != 180)
            miss |= 32U;

        if (!lv_5d4) miss |= 64U;
        if (!test147_5d4_gdraw_active)
            miss |= 128U;
        if (!(global_draw & 1))
            miss |= 256U;
        if (!DISPLAY_IS_ON) miss |= 512U;
        if (gui_menu_shown()) miss |= 1024U;

        gd5d4_r26d_last_miss = miss;
    }
#endif
    for( y = os.y0 + off; y < os.y_max - off; y += 2 )
    {
#if defined(CONFIG_5D4) && defined(FEATURE_WAVEFORM)
        /* GRAPHS10: the active-image mapping has one row base shared by
         * every sample on this row. Keep the generic geometry fallback.
         */
        const int active_waveform_row = waveform_draw &&
            (WAVEFORM_FULLSCREEN || !hist_draw || hist_type < 2);
        const int waveform_row_base = active_waveform_row ? (BM2LV_R(y) >> 2) : 0;
#endif
        for( x = os.x0 ; x < os.x_max ; x += 2 )
        {
            uint32_t pixel;
#if defined(CONFIG_5D4) && defined(FEATURE_WAVEFORM)
            /* WAVEFORM02: row pitch includes padding. Match the accepted
             * Zebra 720 -> 900 active-image mapping for fullscreen only.
             * Other graph modes retain the existing coordinate mapping.
             */
            if (active_waveform_row)
                pixel = buf[waveform_row_base + ((x * 5) >> 3)];
            else
#endif
                pixel = buf[BM2LV(x,y) >> 2];

            // ignore magic zoom borders
            if (mz && (pixel == MZ_WHITE || pixel == MZ_BLACK || pixel == MZ_GREEN))
                continue;

            int Y = UYVY_GET_AVG_Y(pixel);
            
            if (hist_draw && !histogram.is_raw)
            {
                hist_add_pixel(pixel, Y);
            }
            
            #ifdef FEATURE_WAVEFORM
            if (waveform_draw) 
            {
                waveform_add_pixel(x, Y);
            }
            #endif
            
            #ifdef FEATURE_VECTORSCOPE
            if (vectorscope_draw)
            {
                int8_t U = (pixel >>  0) & 0xFF;
                int8_t V = (pixel >> 16) & 0xFF;
                vectorscope_addpixel(Y, U, V);
            }
            #endif
        }
    }
}
#endif // FEATURE_HISTOGRAM
#endif // FEATURE_HISTOGRAM || FEATURE_WAVEFORM || FEATURE_VECTORSCOPE


#if defined(CONFIG_5D4) && defined(FEATURE_HISTOGRAM) && defined(FEATURE_WAVEFORM)
/*
 * GD-D6-ZEBRA27E-SMALL-WAVEFORM-SPLIT-CADENCE
 *
 * Upstream keeps Histogram/Waveform on the low-priority path.
 *
 * On 5D4, cache the Waveform analysis result here and let the
 * READY-driven direct RGBA Zebra renderer composite that cached
 * graph without forcing Zebra through the full indexed publisher.
 *
 * Double buffering prevents the fast renderer from reading the
 * cache currently being refreshed by the low-priority task.
 */

/*
 * SHOOT05-R24C — experimental bounded profiler.
 * Writer: combined graph producer on low-priority LV.
 * Reader: ML Debug menu.
 *
 * No disk I/O, heap allocation or timer calls in READY.
 * No change to graph production algorithms.
 */
#define GD5D4_R24C_LIMIT 192U

static volatile struct
{
    uint32_t samples;
    uint32_t intervals;
    uint32_t yuv_sum, yuv_max;
    uint32_t wf_sum, wf_max;
    uint32_t hist_sum, hist_max;
    uint32_t total_sum, total_max;
    uint32_t interval_sum, interval_max;
    uint32_t clock_us;
    uint64_t previous_start;
} gd5d4_r24c_stats;

static uint32_t
gd5d4_r24c_delta(uint64_t a,uint64_t b)
{
    if (b<a) return 0;
    uint64_t d=b-a;
    return (uint32_t)(d>1000000ULL ? 1000000ULL : d);
}

static void
gd5d4_r24c_push(
    uint64_t t0,
    uint64_t t1,
    uint64_t t2,
    uint64_t t3
)
{
    uint32_t n=gd5d4_r24c_stats.samples;
    if (n>=GD5D4_R24C_LIMIT) return;

    if (n==0)
    {
        uint64_t a=get_us_clock();
        uint64_t b=get_us_clock();
        gd5d4_r24c_stats.clock_us=
            gd5d4_r24c_delta(a,b);
    }

    if (n && t0>=gd5d4_r24c_stats.previous_start)
    {
        uint32_t d=gd5d4_r24c_delta(
            gd5d4_r24c_stats.previous_start,t0
        );
        gd5d4_r24c_stats.interval_sum+=d;
        if (d>gd5d4_r24c_stats.interval_max)
            gd5d4_r24c_stats.interval_max=d;
        gd5d4_r24c_stats.intervals++;
    }

    gd5d4_r24c_stats.previous_start=t0;

    uint32_t y=gd5d4_r24c_delta(t0,t1);
    uint32_t w=gd5d4_r24c_delta(t1,t2);
    uint32_t h=gd5d4_r24c_delta(t2,t3);
    uint32_t total=gd5d4_r24c_delta(t0,t3);

    gd5d4_r24c_stats.yuv_sum+=y;
    gd5d4_r24c_stats.wf_sum+=w;
    gd5d4_r24c_stats.hist_sum+=h;
    gd5d4_r24c_stats.total_sum+=total;

    if (y>gd5d4_r24c_stats.yuv_max)
        gd5d4_r24c_stats.yuv_max=y;
    if (w>gd5d4_r24c_stats.wf_max)
        gd5d4_r24c_stats.wf_max=w;
    if (h>gd5d4_r24c_stats.hist_max)
        gd5d4_r24c_stats.hist_max=h;
    if (total>gd5d4_r24c_stats.total_max)
        gd5d4_r24c_stats.total_max=total;

    __sync_synchronize();
    gd5d4_r24c_stats.samples=n+1;
}

/*
 * SHOOT05-R21: deferred Waveform cache.
 * Both tiles remain valid for the entire session.
 * Only low-priority LiveView may allocate.
 */
static uint8_t (*gd5d4_waveform_cache)
    [WAVEFORM_WIDTH * WAVEFORM_HEIGHT];

static volatile int gd5d4_waveform_cache_index = -1;
static int gd5d4_waveform_alloc_failed = 0;

static void
gd5d4_waveform_cache_ensure_allocated(void)
{
    if (gd5d4_waveform_cache || gd5d4_waveform_alloc_failed)
        return;

    uint8_t (*cache)
        [WAVEFORM_WIDTH * WAVEFORM_HEIGHT] =
        ml_alloc_persistent_am(
            2 * sizeof(*gd5d4_waveform_cache),
            __FILE__,
            __LINE__
        );

    if (!cache)
    {
        gd5d4_waveform_alloc_failed = 1;
        return;
    }

    /*
     * Index remains -1 until a producer writes
     * and publishes a complete Waveform tile.
     */
    __sync_synchronize();
    gd5d4_waveform_cache = cache;
}


static const char gd5d4_focus01_marker[] __attribute__((used)) = "FOCUS01-STANDALONE-RGBA";

/* FOCUS01: independent first probe; preserve accepted graph paths. */
static int gd5d4_focus_scope(void)
{
    return focus_peaking && !zebra_draw && !hist_draw && !waveform_draw;
}

/* GRAPHS04: direct YUV Histogram + compact Waveform, single producer. */
static int gd5d4_g04_combined_scope(void)
{
    return hist_draw && hist_type < 2 && waveform_draw && waveform_size <= 1 &&
        (!zebra_draw || zebra_colorspace == 0);
}

/* GRAPHS11: reuse the accepted preemptible graph producer only for
 * Luma Zebra + compact Waveform without Histogram. Standalone Waveform,
 * Fullscreen and RGB combinations retain their previous ownership.
 */
static int gd5d4_g11_waveform_split_scope(void)
{
    return !hist_draw && waveform_draw && waveform_size <= 1 &&
        zebra_draw && zebra_colorspace == 0;
}

static void
gd5d4_waveform_cache_refresh(void)
{
    /*
     * Z27I-A:
     * Small and Large use exactly the same 180x120 analysis cache.
     * Only the display geometry changes.
     */
    if (!waveform_draw || waveform_size > 1)
        return;

    /*
     * The renderer can call this function.
     * It must never allocate from here.
     */
    if (!gd5d4_waveform_cache)
        return;

    hist_build();

    if (!waveform)
        return;

    int next =
        (gd5d4_waveform_cache_index == 0) ? 1 : 0;

    memcpy(
        gd5d4_waveform_cache[next],
        waveform,
        sizeof(gd5d4_waveform_cache[next])
    );

    __sync_synchronize();
    gd5d4_waveform_cache_index = next;
}


/*
 * GD-D6-ZEBRA27G-R2-HISTOGRAM-SPLIT-CADENCE
 *
 * Keep expensive YUV histogram analysis on the low-priority task.
 * Cache only the compact Histogram result for the READY-driven
 * direct RGBA compositor.
 *
 * First hardware candidate:
 * - YUV Luma
 * - YUV RGB
 * - Linear / Log
 *
 * RAW Histogram/HistoBar remain legacy.
 */
static struct Histogram
gd5d4_histogram_cache[2];

static volatile int
gd5d4_histogram_cache_index = -1;

/*
 * Z27H-A:
 * when set, Histogram cache publication reuses the Histogram
 * already produced by the shared Histogram+Waveform hist_build().
 */
static int
gd5d4_histogram_use_current_build = 0;

#define GD5D4_HIST_TILE_W (HIST_WIDTH + 2)
#define GD5D4_HIST_TILE_H (hist_height + 2)

/*
 * SHOOT05-R16B — experimental deferred allocation.
 * Keep the original two-tile layout and sizes.
 * Never free the allocation in this prototype.
 */
static uint32_t
    (*gd5d4_histogram_rgba_cache)
    [GD5D4_HIST_TILE_W * GD5D4_HIST_TILE_H];

static int gd5d4_histogram_rgba_alloc_failed = 0;

/* implemented below with the 5D4 RGBA helpers */
static int
gd5d4_hist_rgb_color(
    int y,
    int sizeR,
    int sizeG,
    int sizeB
);


static void
gd5d4_histogram_cache_refresh(void)
{
    if (!hist_draw)
        return;

    if (
        waveform_draw &&
        !gd5d4_histogram_use_current_build
    )
        return;

    if (hist_type >= 2)
        return;

    /*
     * R16B: only the Histogram producer allocates.
     * Allocation is persistent and never performed
     * by the READY compositor.
     *
     * Allocator backend is NOT YET HARDWARE-VALIDATED.
     */
    if (!gd5d4_histogram_rgba_cache)
    {
        if (gd5d4_histogram_rgba_alloc_failed)
            return;

        uint32_t (*new_cache)
            [GD5D4_HIST_TILE_W * GD5D4_HIST_TILE_H] =
            ml_alloc_persistent_am(
                2 * sizeof(*gd5d4_histogram_rgba_cache),
                __FILE__,
                __LINE__
            );

        if (!new_cache)
        {
            gd5d4_histogram_rgba_alloc_failed = 1;
            return;
        }

        gd5d4_histogram_rgba_cache = new_cache;
    }

    if (!gd5d4_histogram_use_current_build)
        hist_build();

    if (histogram.is_raw)
        return;

    int next =
        (gd5d4_histogram_cache_index == 0) ? 1 : 0;

    memcpy(
        &gd5d4_histogram_cache[next],
        &histogram,
        sizeof(struct Histogram)
    );

    /*
     * GD-D6-ZEBRA27G-R5-HISTOGRAM-PRERENDER-TILE
     *
     * Convert the Histogram to its final RGBA representation here,
     * on the low-priority producer.
     *
     * READY-driven Zebra frames will only copy this small tile.
     */
    const struct Histogram *h =
        &gd5d4_histogram_cache[next];

    uint32_t *tile =
        gd5d4_histogram_rgba_cache[next];

    memset(
        tile,
        0,
        sizeof(gd5d4_histogram_rgba_cache[next])
    );

    static uint32_t rgba_lut[256];
    static int rgba_lut_ready = 0;

    if (!rgba_lut_ready)
    {
        for (int i = 0; i < 256; i++)
            rgba_lut[i] = indexed2rgb(i);

        rgba_lut_ready = 1;
    }

    uint32_t hmax =
        h->max ? h->max : 1;

    uint32_t log_max =
        log_length(hmax);

    if (!log_max)
        log_max = 1;

    for (int x = 0; x < HIST_WIDTH; x++)
    {
        uint32_t size =
            hist_log
                ? log_length(h->hist[x]) *
                    hist_height / log_max
                : h->hist[x] *
                    hist_height / hmax;

        uint32_t sizeR =
            hist_log
                ? log_length(h->hist_r[x]) *
                    hist_height / log_max
                : h->hist_r[x] *
                    hist_height / hmax;

        uint32_t sizeG =
            hist_log
                ? log_length(h->hist_g[x]) *
                    hist_height / log_max
                : h->hist_g[x] *
                    hist_height / hmax;

        uint32_t sizeB =
            hist_log
                ? log_length(h->hist_b[x]) *
                    hist_height / log_max
                : h->hist_b[x] *
                    hist_height / hmax;

        for (int row = 0; row < hist_height; row++)
        {
            int level =
                hist_height - row;

            int pal;

            if (h->is_rgb)
            {
                pal =
                    gd5d4_hist_rgb_color(
                        level,
                        sizeR,
                        sizeG,
                        sizeB
                    );
            }
            else
            {
                if (level > (int)size)
                {
                    pal = COLOR_BG;
                }
                else
                {
#ifdef FEATURE_FALSE_COLOR
                    pal =
                        falsecolor_fordraw(
                            ((x << 8) / HIST_WIDTH) &
                            0xFF
                        );
#else
                    pal = COLOR_WHITE;
#endif
                }
            }

            tile[
                (row + 1) *
                    GD5D4_HIST_TILE_W +
                (x + 1)
            ] =
                rgba_lut[pal & 0xFF];
        }
    }

    const uint32_t border =
        rgba_lut[60];

    for (int x = 0; x < GD5D4_HIST_TILE_W; x++)
    {
        tile[x] = border;

        tile[
            (GD5D4_HIST_TILE_H - 1) *
                GD5D4_HIST_TILE_W +
            x
        ] = border;
    }

    for (int y = 0; y < GD5D4_HIST_TILE_H; y++)
    {
        tile[
            y * GD5D4_HIST_TILE_W
        ] = border;

        tile[
            y * GD5D4_HIST_TILE_W +
            GD5D4_HIST_TILE_W - 1
        ] = border;
    }

    /*
     * Publish only after BOTH data and RGBA tile are complete.
     * The READY renderer therefore never sees a partially updated
     * Histogram.
     */
    __sync_synchronize();
    gd5d4_histogram_cache_index = next;
}
#endif


#ifdef FEATURE_RAW_ZEBRAS

static CONFIG_INT("raw.zebra", raw_zebra_enable, 2); /* 1 = always, 2 = photo only */
#define RAW_ZEBRA_ENABLE (raw_zebra_enable == 1 || (raw_zebra_enable == 2 && !lv))

static void FAST draw_zebras_raw()
{
    if (!DISPLAY_IS_ON) return;
    if (!PLAY_OR_QR_MODE) return;
    if (!raw_update_params()) return;

    uint8_t * bvram = bmp_vram();
    if (!bvram) return;

    int white = raw_info.white_level;
    int underexposed = zebra_raw_underexposure ? ev_to_raw(- (raw_info.dynamic_range - (zebra_raw_underexposure - 1) * 100) / 100.0) : 0;
    
    int zoom0 = (int32_t)MEM(IMGPLAY_ZOOM_LEVEL_ADDR); /* stop when zooming in playback */

    for (int i = os.y0; i < os.y_max; i ++)
    {
        int y = BM2RAW_Y(i);

        for (int j = os.x0; j < os.x_max; j ++)
        {
            int x = BM2RAW_X(j);

            /* for dual ISO: show solid zebras if both sub-images are overexposed */
            /* show semitransparent zebras if only one is overexposed */
            /* impact on normal ISOs should be minimal */
            int dark = (i + j) % 4;
            int r = dark ? raw_red_pixel_dark(x, y) : raw_red_pixel_bright(x, y);
            int g = dark ? raw_green_pixel_dark(x, y) : raw_green_pixel_bright(x, y);
            int b = dark ? raw_blue_pixel_dark(x, y) : raw_blue_pixel_bright(x, y);
            int u = raw_green_pixel_bright(x, y);

            /* define this to check if color channels are identified correctly */
            #undef RAW_ZEBRA_TEST
            
            #ifdef RAW_ZEBRA_TEST
            {
                uint32_t* lv = get_yuv422_vram()->vram;
                int R = r > raw_info.black_level+16 ? (int)(log2f((r - raw_info.black_level) / 16.0f) * 255 / 10) : 1;
                int G = g > raw_info.black_level+16 ? (int)(log2f((g - raw_info.black_level) / 32.0f) * 255 / 10) : 1;
                int B = b > raw_info.black_level+16 ? (int)(log2f((b - raw_info.black_level) / 16.0f) * 255 / 10) : 1;
                int Y =  (0.257 * R) + (0.504 * G) + (0.098 * B);
                int U = -(0.148 * R) - (0.291 * G) + (0.439 * B);
                int V =  (0.439 * R) - (0.368 * G) - (0.071 * B);
                lv[BM2LV(j,i)/4] = UYVY_PACK(U,Y,V,Y);
                continue;
            }
            #endif
            
            int c = zebra_rgb_solid_color(u <= underexposed, r > white, g > white, b > white);
            if (c)
            {
                uint8_t* bp = (uint8_t*) &bvram[BM(j,i)];
                uint8_t* mp = (uint8_t*) &bvram_mirror[BM(j,i)];

                #define BP (*bp)
                #define MP (*mp)
                if (BP != 0 && BP != MP) continue;
                if ((MP & 0x80)) continue;
                
                BP = MP = c;
                    
                #undef MP
                #undef BP
            }
        }

        if (!DISPLAY_IS_ON) break;
        if (!PLAY_OR_QR_MODE) break;
        if ((int)(int32_t)MEM(IMGPLAY_ZOOM_LEVEL_ADDR) != zoom0) break; /* stop when zooming */

    }
}

void FAST zebra_highlight_raw_advanced(struct raw_highlight_info * raw_highlight_info)
{
    if (!DISPLAY_IS_ON) return;
    if (!raw_update_params()) return;
    
    if (lv)
    {
        static int aux = INT_MIN;
        if (!should_run_polling_action(2000, &aux))
            return;
    }

    uint8_t * bvram = bmp_vram();
    if (!bvram) return;
    
    int gray_projection = raw_highlight_info->gray_projection;

    for (int i = os.y0; i < os.y_max; i ++)
    {
        int y = BM2RAW_Y(i);
        int p_prev = 0;

        for (int j = os.x0; j < os.x_max; j ++)
        {
            int x = BM2RAW_X(j);
            
            int color = 0;
            int p = raw_get_gray_pixel(x, y, gray_projection);
            for (struct raw_highlight_info * hinf = raw_highlight_info; hinf->raw_level_lo || hinf->raw_level_hi; hinf++)
            {
                /* gray projection changed? re-sample the pixel */
                if (hinf->gray_projection != gray_projection)
                {
                    gray_projection = hinf->gray_projection;
                    p = raw_get_gray_pixel(x, y, gray_projection);
                }

                /* draw line around the highlighted area? */
                if (hinf->line_type && p_prev)
                {
                    /* don't use exact checks in order to filter out some noise */
                    int sign = SGN(p - hinf->raw_level_lo);
                    int sign_prev = SGN(p_prev - hinf->raw_level_lo);
                    int zerocross = sign != sign_prev;
                    
                    if (unlikely(hinf->raw_level_hi != hinf->raw_level_lo))
                    {
                        int sign = SGN(p - hinf->raw_level_hi);
                        int sign_prev = SGN(p_prev - hinf->raw_level_hi);
                        int zerocross_hi = sign != sign_prev;
                        zerocross = zerocross || zerocross_hi;
                    }
                    
                    if (zerocross)
                    {
                        color = hinf->color;
                    }
                }
                
                /* fill the highlighted area with something? */
                if (!color && hinf->fill_type)
                {
                    int should_fill = 
                        hinf->fill_type == ZEBRA_FILL_DIAG ? (i + j) % 4 == 0 : 
                        hinf->fill_type == ZEBRA_FILL_50_PERCENT ? (i + j) % 2 :
                        1;
                    
                    if (should_fill)
                    {
                        if (p >= hinf->raw_level_lo && p <= hinf->raw_level_hi)
                        {
                            color = hinf->color;
                        }
                    }
                }

                if (color)
                {
                    /* do not check further rules if a pixel was drawn */
                    /* (first rules have higher priority) */
                    break;
                }
            }
            p_prev = p;

            /* should we draw something? */
            if (color || lv)
            {
                uint8_t* bp = (uint8_t*) &bvram[BM(j,i)];
                uint8_t* mp = (uint8_t*) &bvram_mirror[BM(j,i)];

                #define BP (*bp)
                #define MP (*mp)
                if (BP != 0 && BP != MP) continue;
                if ((MP & 0x80)) continue;
                
                BP = MP = color;
                    
                #undef MP
                #undef BP
            }
        }

        if (!DISPLAY_IS_ON) break;
   }
}

static void FAST draw_zebras_raw_lv()
{
    if (!raw_update_params()) return;

    uint8_t * const bvram = bmp_vram_real();
    if (!bvram) return;
    uint8_t * const bvram_mirror = get_bvram_mirror();
    if (!bvram_mirror) return;

    int white = raw_info.white_level;
    if (white > 16383) white = 15000;
    int underexposed = zebra_raw_underexposure ? ev_to_raw(- (raw_info.dynamic_range - (zebra_raw_underexposure - 1) * 100) / 100.0) : 0;

    int off = get_y_skip_offset_for_overlays();
    for(int i = os.y0 + off; i < os.y_max - off; i += 2 )
    {
        uint64_t * const b_row = (uint64_t*)( bvram        + BM_R(i)       );  // 2 pixels
        uint64_t * const m_row = (uint64_t*)( bvram_mirror + BM_R(i)       );  // 2 pixels
        
        uint64_t* bp;  // through bmp vram
        uint64_t* mp;  // through mirror

        int y = BM2RAW_Y(i);
        if (y < raw_info.active_area.y1 || y > raw_info.active_area.y2) continue;
        
        for (int j = os.x0; j < os.x_max; j += 8)
        {
            bp = b_row + j/8;
            mp = m_row + j/8;
            
            #define BP (*bp)
            #define MP (*mp)
            
            if (BP != 0 && BP != MP) { little_cleanup(bp, mp); continue; }
            if ((MP & 0x80808080)) continue;
            
            int x = BM2RAW_X(j);
            
            if (x < raw_info.active_area.x1 || x > raw_info.active_area.x2) continue;
            
            /* for dual ISO: use dark lines for overexposure and bright lines for underexposure */
            int r = raw_red_pixel_dark(x, y);
            int g = raw_green_pixel_dark(x, y);
            int b = raw_blue_pixel_dark(x, y);
            int u = raw_green_pixel_bright(x, y);

            uint64_t c = zebra_rgb_solid_color(u <= underexposed, r > white, g > white, b > white);
            c = c | (c << 32);

            MP = BP = c;

            #undef BP
            #undef MP
        }
    }
}

static MENU_UPDATE_FUNC(raw_zebra_update)
{
    menu_checkdep_raw(entry, info);

    if (raw_zebra_enable)
        MENU_SET_WARNING(MENU_WARN_INFO, "Will use RAW RGB zebras %safter taking a pic.", raw_zebra_enable == 1 ? "in LiveView and " : "");
}
#endif // FEATURE_RAW_ZEBRAS

/* used for auto bracketing */
int get_under_and_over_exposure(int thr_lo, int thr_hi, int* under, int* over)
{
    *under = -1;
    *over = -1;
    struct vram_info * lv = get_yuv422_vram();
    if (!lv) return -1;

    *under = 0;
    *over = 0;
    int total = 0;
    void* vram = lv->vram;

    bmp_draw_rect(COLOR_GRAY(50), os.x0 + 20, os.y0 + 20, os.x_ex - 40, os.y_ex - 40);
    for (int y = os.y0 + 20 ; y < os.y_max - 20; y++)
    {
        uint32_t * const v_row = (uint32_t*)( vram + BM2LV_R(y) );
        for (int x = os.x0 + 20 ; x < os.x_max - 20; x += 2)
        {
            uint32_t pixel = v_row[x >> 1];
            
            int Y, R, G, B;
            COMPUTE_UYVY2YRGB(pixel, Y, R, G, B);
            
            int M = MAX(R,G);
            M = MAX(M, B);
            if (pixel && Y < thr_lo) (*under)++; // try to ignore black bars
            if (M > thr_hi) (*over)++;
            total++;
        }
    }
    return total;
}

#ifdef FEATURE_ZEBRA
#define ZEBRA_COLOR_WORD_SOLID(x) ( (x) | (x)<<8 | (x)<<16 | (x)<<24 )
static int zebra_rgb_color(int underexposed, int clipR, int clipG, int clipB, int y)
{
    if (underexposed) return zebra_color_word_row(79, y);
    
    switch ((clipR ? 4 : 0) |
            (clipG ? 2 : 0) |
            (clipB ? 1 : 0))
    {
        case 0b111: return ZEBRA_COLOR_WORD_SOLID(COLOR_BLACK);
        case 0b110: return ZEBRA_COLOR_WORD_SOLID(COLOR_YELLOW);
        case 0b101: return ZEBRA_COLOR_WORD_SOLID(COLOR_MAGENTA);
        case 0b011: return ZEBRA_COLOR_WORD_SOLID(COLOR_CYAN);
        case 0b100: return y&2 ? 0 : ZEBRA_COLOR_WORD_SOLID(COLOR_RED);
        case 0b001: return y&2 ? 0 : ZEBRA_COLOR_WORD_SOLID(COLOR_BLUE);
        case 0b010: return y&2 ? 0 : ZEBRA_COLOR_WORD_SOLID(COLOR_GREEN2);
        default: return 0;
    }
}

static int zebra_rgb_solid_color(int underexposed, int clipR, int clipG, int clipB)
{
    if (underexposed) return ZEBRA_COLOR_WORD_SOLID(79);
    
    switch ((clipR ? 4 : 0) |
            (clipG ? 2 : 0) |
            (clipB ? 1 : 0))
    {
        case 0b111: return ZEBRA_COLOR_WORD_SOLID(COLOR_BLACK);
        case 0b110: return ZEBRA_COLOR_WORD_SOLID(COLOR_YELLOW);
        case 0b101: return ZEBRA_COLOR_WORD_SOLID(COLOR_MAGENTA);
        case 0b011: return ZEBRA_COLOR_WORD_SOLID(COLOR_CYAN);
        case 0b100: return ZEBRA_COLOR_WORD_SOLID(COLOR_RED);
        case 0b001: return ZEBRA_COLOR_WORD_SOLID(COLOR_BLUE);
        case 0b010: return ZEBRA_COLOR_WORD_SOLID(COLOR_GREEN2);
        default: return 0;
    }
}
#endif // FEATURE_ZEBRA

#ifdef FEATURE_WAVEFORM
/** Draw the waveform image into the bitmap framebuffer.
 *
 * Draw one pixel at a time; it seems to be ok with err70.
 * Since there is plenty of math per pixel this doesn't
 * swamp the bitmap framebuffer hardware.
 */

static void
waveform_draw_image(
    unsigned        x_origin,
    unsigned        y_origin,
    unsigned        height
)
{
    if (!waveform) return;

    if (!PLAY_OR_QR_MODE)
    {
        if (!lv_luma_is_accurate()) return;
    }

    // Ensure that x_origin is quad-word aligned
    x_origin &= ~3;
    
    uint8_t * const bvram = bmp_vram();
    if (!bvram) return;
    unsigned pitch = BMPPITCH;
    if( histogram.max == 0 )
        histogram.max = 1;

    int i, y;

    // vertical line up to the hist size
    for (int k = 0; k < WAVEFORM_FACTOR; k++)
    {
        for( y=WAVEFORM_HEIGHT-1 ; y>=0 ; y-- )
        {
            int y_bmp = y_origin + y * height / WAVEFORM_HEIGHT + k;
            if (y_bmp < 0) continue;
            if (y_bmp >= BMP_H_PLUS) continue;

            uint8_t * row = bvram + x_origin + y_bmp * pitch;
            //int y_next = (y-1) * height / WAVEFORM_HEIGHT;
            uint32_t pixel = 0;
            int w = WAVEFORM_WIDTH*WAVEFORM_FACTOR;
            for( i=0 ; i<w; i++ )
            {
                uint32_t count = WAVEFORM_UNSAFE( i / WAVEFORM_FACTOR, WAVEFORM_HEIGHT - y - 1);
                if (height < WAVEFORM_HEIGHT)
                { // smooth it a bit to reduce aliasing; not perfect, but works.. sort of
                    count += WAVEFORM_UNSAFE( i / WAVEFORM_FACTOR, WAVEFORM_HEIGHT - y - 1);
                    //~ count /= 2;
                }
                // Scale to a grayscale
                count = (count * 42) >> 7;
                if( count > 42 - 5 )
                    count = COLOR_RED;
                else
                if( count >  0 )
                    count += 38 + 5;
                else
                // Draw a series of colored scales
                if( y == (WAVEFORM_HEIGHT*1)>>2 )
                    count = COLOR_BLUE;
                else
                if( y == (WAVEFORM_HEIGHT*2)>>2 )
                    count = 0xE; // pink
                else
                if( y == (WAVEFORM_HEIGHT*3)>>2 )
                    count = COLOR_BLUE;
                else
                    count = waveform_bg; // transparent

                pixel |= (count << ((i & 3)<<3));

                if( (i & 3) != 3 )
                    continue;

                // Draw the pixel, rounding down to the nearest
                // quad word write (and then nop to avoid err70).
                *(uint32_t*) ALIGN32(row + i) = pixel;
                pixel = 0;
            }
        }
        bmp_draw_rect(60, x_origin-1, y_origin-1, WAVEFORM_WIDTH*WAVEFORM_FACTOR+1, height+1);
    }
}
#endif // FEATURE_WAVEFORM

static int fps_ticks = 0;

static void waveform_init()
{
#ifdef FEATURE_WAVEFORM
    if (!waveform)
        waveform = malloc(WAVEFORM_WIDTH * WAVEFORM_HEIGHT);
    bzero32(waveform, WAVEFORM_WIDTH * WAVEFORM_HEIGHT);
#endif
}

static void bvram_mirror_clear()
{
    ASSERT(bvram_mirror_start);
    BMP_LOCK( bzero32(bvram_mirror_start, BMP_VRAM_SIZE); )
    cropmark_cache_dirty = 1;
}
void bvram_mirror_init()
{
    if (!bvram_mirror_start)
    {
        #if defined(RSCMGR_MEMORY_PATCH_END)
        extern unsigned int ml_reserved_mem;
        bvram_mirror_start = (uint8_t*) (RESTARTSTART + ml_reserved_mem);
        #else
        bvram_mirror_start = (void*)malloc(BMP_VRAM_SIZE);
        #endif
        if (!bvram_mirror_start) 
        {   
            while(1)
            {
                bmp_printf(FONT_MED, 30, 30, "Failed to allocate BVRAM mirror");
                msleep(100);
            }
        }
        // to keep the same addressing mode as with normal BMP VRAM - origin in 720x480 center crop
        bvram_mirror = bvram_mirror_start + BMP_HDMI_OFFSET;
        bvram_mirror_clear();
    }
}

#if defined(FEATURE_FOCUS_PEAK) || defined(CONFIG_5D4)
static int get_focus_color(int thr, int d)
{
    return
        focus_peaking_color == 0 ? COLOR_RED :
        focus_peaking_color == 1 ? 7 :
        focus_peaking_color == 2 ? COLOR_BLUE :
        focus_peaking_color == 3 ? 5 :
        focus_peaking_color == 4 ? 14 :
        focus_peaking_color == 5 ? 15 :
        focus_peaking_color == 6 ?  (thr > 50 ? COLOR_RED :
                                     thr > 40 ? 19 /*orange*/ :
                                     thr > 30 ? 15 /*yellow*/ :
                                     thr > 20 ? 5 /*cyan*/ : 
                                     9 /*light blue*/) :
        focus_peaking_color == 7 ? ( d > 50 ? COLOR_RED :
                                     d > 40 ? 19 /*orange*/ :
                                     d > 30 ? 15 /*yellow*/ :
                                     d > 20 ? 5 /*cyan*/ : 
                                     9 /*light blue*/) : 1;
}
#endif

#ifdef FEATURE_ZEBRA
static inline int zebra_color_word_row(int c, int y)
{
    if (!c) return 0;
    
    uint32_t cw = 0;
    switch(y % 4)
    {
        case 0:
            cw  = c  | c  << 8;
            break;
        case 1:
            cw  = c << 8 | c << 16;
            break;
        case 2:
            cw = c  << 16 | c << 24;
            break;
        case 3:
            cw  = c  << 24 | c ;
            break;
    }
    return cw;
}
#endif

#ifdef FEATURE_FOCUS_PEAK

#define MAX_DIRTY_PIXELS 5000


static int* dirty_pixels = 0;
static uint32_t* dirty_pixel_values = 0;
static int dirty_pixels_num = 0;
//~ static unsigned int* bm_hd_r_cache = 0;
static uint16_t bm_lv_x_cache[BMP_W_PLUS - BMP_W_MINUS];

static void zebra_update_lut()
{
    static int prev_bm2lv_sx = 0;
    int rebuild = 0;

    if(unlikely(prev_bm2lv_sx != bm2lv.sx))
    {
        prev_bm2lv_sx = bm2lv.sx;
        rebuild = 1;
    }
    
    if(unlikely(rebuild))
    {
        int xStart = os.x0 + 8;
        int xEnd = os.x_max - 8;

        for (int x = xStart; x < xEnd; x += 1)
        {
            bm_lv_x_cache[x - BMP_W_MINUS] = BM2LV_X(x) * 2 + 1;
        }        
    }
}

#endif

#ifdef FEATURE_ZEBRA

#ifdef FEATURE_ZEBRA_FAST
static int zebra_digic_dirty = 0;
#endif


#ifdef CONFIG_5D4
/*
 * GD-D6-ZEBRA26V-LUMA-THRESHOLD-UNIFY
 *
 * Canon EOS 5D Mark IV FW 1.3.3.
 *
 * Hardware calibration uses Canon LiveView YUV video-range
 * luma coding (16..235).
 *
 * Centralize the conversion so all 5D4 Zebra paths use the
 * same threshold calculation.
 */
static inline int
gd5d4_zebra_luma_hi_from_percent(int level)
{
    /*
     * GD-D6-ZEBRA26X-HIGHLIGHT-CURVE
     *
     * Hardware calibration on Canon EOS 5D Mark IV FW 1.3.3:
     *
     * Zebra 100% is hardware-calibrated against Canon's
     * highlight-warning boundary in image review.
     *
     * Map the complete overexposure scale continuously from
     * Y=16 to the hardware-calibrated clipping reference; Z31W uses Y>=246 at 100%.
     *
     * Current renderer comparison is:
     *
     *     Y > threshold
     *
     * Z31W special-cases 100% to return 245, therefore Y>=246.
     */
    if (level > 100)
        return 255;

    /*
     * GD-D6-ZEBRA31W-Y246-CAL
     *
     * Z31V hardware comparison showed the 100% Zebra starting
     * very slightly before Canon's highlight-warning boundary.
     *
     * Renderer comparison:
     *
     *     Y > threshold
     *
     * Return 245 at 100%, therefore Zebra starts at Y >= 246.
     * The existing 1..99% curve remains unchanged.
     */
    if (level == 100)
        return 245;

    return
        16 + ((level * 229) / 100) - 1;
}

static inline int
gd5d4_zebra_luma_lo_from_percent(int level)
{
    return
        (level > 0)
            ? (16 + ((level * 219) / 100))
            : 0;
}
#endif

static void draw_zebras( int Z )
{
    uint8_t * const bvram = bmp_vram_real();
    int zd = Z && zebra_draw && (lv_luma_is_accurate() || PLAY_OR_QR_MODE) && (zebra_rec || NOT_RECORDING); // when to draw zebras
    if (zd)
    {
        #ifdef FEATURE_RAW_ZEBRAS
        if (RAW_ZEBRA_ENABLE && can_use_raw_overlays())
        {
            if (lv) draw_zebras_raw_lv();
            else draw_zebras_raw();
            return;
        }
        #endif
        /*
         * GD-D6-ZEBRA24A-LUMA-RANGE-CAL
         *
         * Calibrate luma thresholds for Canon YUV studio/video range
         * instead of assuming full 0..255 swing.
         *
         * This should improve correspondence between ML zebras in
         * LiveView and Canon highlight warning in image review.
         */
#ifdef CONFIG_5D4
        int zlh =
            gd5d4_zebra_luma_hi_from_percent(
                zebra_level_hi
            );

        int zll =
            gd5d4_zebra_luma_lo_from_percent(
                zebra_level_lo
            );
#else
        int zlh =
            zebra_level_hi * 255 / 100 - 1;

        int zll =
            zebra_level_lo * 255 / 100;
#endif

        #ifdef FEATURE_ZEBRA_FAST
        int only_over  = (zebra_level_hi <= 100 && zebra_level_lo ==   0);
        int only_under = (zebra_level_lo  >   0 && zebra_level_hi  > 100);
        int only_one = only_over || only_under;

        // fast zebras
        /*
            C0F140cc configurable "zebra" (actually solid color)
            -------- -------- -------- --------
                                       ******** threshold
                                  ****          bmp palette entry (0-F)
                              ****              zebra color (0-F)
                            *                   type (1=under,0=over)
                     *******                    blinking flags maybe (0=no blink)
         */
        if (zebra_colorspace == 2 && (lv || only_one)) // if both under and over are enabled, fall back to regular zebras in play mode
        {
            zebra_digic_dirty = 1;
            
            // if both zebras are enabled, alternate them (can't display both at the same time)
            // if only one is enabled, show them both
            
            int parity = (get_seconds_clock() / 2) % 2;
            
            int ov = (zebra_level_hi <= 100 && (zebra_level_lo ==   0 || parity == 0));
            int un = (zebra_level_lo  >   0 && (zebra_level_hi  > 100 || parity == 1));
            
            if (ov)
                EngDrvOut(DIGIC_ZEBRA_REGISTER, 0x08000 | (FAST_ZEBRA_GRID_COLOR<<8) | zlh);
            else if (un)
                EngDrvOut(DIGIC_ZEBRA_REGISTER, 0x1B000 | (FAST_ZEBRA_GRID_COLOR<<8) | zll);

            // make invisible diagonal strips onto which the zebras will be displayed
            // only refresh this once per second
            
            static int last_s = 0;
            int s = get_seconds_clock();
            if (s == last_s) return;
            last_s = s;
            
            alter_bitmap_palette_entry(FAST_ZEBRA_GRID_COLOR, 0, 256, 256);
            int off = get_y_skip_offset_for_overlays();
            for(int y = os.y0 + off; y < os.y_max - off; y++)
            {
                #define color_zeb           zebra_color_word_row(FAST_ZEBRA_GRID_COLOR,  y)

                uint32_t * const b_row = (uint32_t*)( bvram        + BM_R(y)       );  // 4 pixels
                uint32_t * const m_row = (uint32_t*)( bvram_mirror + BM_R(y)       );  // 4 pixels
                
                uint32_t* bp;  // through bmp vram
                uint32_t* mp;  // through mirror

                for (int x = os.x0; x < os.x_max; x += 4)
                {
                    bp = b_row + (x >> 2);
                    mp = m_row + (x >> 2);
                    #define BP (*bp)
                    #define MP (*mp)
                    if (BP != 0 && BP != MP) { little_cleanup(bp, mp); continue; }
                    if ((MP & 0x80808080)) continue;
                    
                    BP = MP = color_zeb;
                        
                    #undef MP
                    #undef BP
                }
            }

            return;
        }
        #endif
        
        uint8_t * lvram = get_yuv422_vram()->vram;
        if (!lvram) return;

        int zlr = zlh;
        int zlg = zlh;
        int zlb = zlh;

        // draw zebra in 16:9 frame
        // y is in BM coords
        int off = get_y_skip_offset_for_overlays();
        for(int y = os.y0 + off; y < os.y_max - off; y += 2 )
        {
            #define color_over           zebra_color_word_row(COLOR_RED,  y)
            #define color_under          zebra_color_word_row(COLOR_BLUE, y)
            #define color_over_2         zebra_color_word_row(COLOR_RED,  y+1)
            #define color_under_2        zebra_color_word_row(COLOR_BLUE, y+1)
            
            #define color_rgb_under      zebra_rgb_color(1, 0, 0, 0, y)
            #define color_rgb_under_2    zebra_rgb_color(1, 0, 0, 0, y+1)
            
            #define color_rgb_clipR      zebra_rgb_color(0, 1, 0, 0, y)
            #define color_rgb_clipR_2    zebra_rgb_color(0, 1, 0, 0, y+1)
            #define color_rgb_clipG      zebra_rgb_color(0, 0, 1, 0, y)
            #define color_rgb_clipG_2    zebra_rgb_color(0, 0, 1, 0, y+1)
            #define color_rgb_clipB      zebra_rgb_color(0, 0, 0, 1, y)
            #define color_rgb_clipB_2    zebra_rgb_color(0, 0, 0, 1, y+1)
            
            #define color_rgb_clipRG     zebra_rgb_color(0, 1, 1, 0, y)
            #define color_rgb_clipRG_2   zebra_rgb_color(0, 1, 1, 0, y+1)
            #define color_rgb_clipGB     zebra_rgb_color(0, 0, 1, 1, y)
            #define color_rgb_clipGB_2   zebra_rgb_color(0, 0, 1, 1, y+1)
            #define color_rgb_clipRB     zebra_rgb_color(0, 1, 0, 1, y)
            #define color_rgb_clipRB_2   zebra_rgb_color(0, 1, 0, 1, y+1)
            
            #define color_rgb_clipRGB    zebra_rgb_color(0, 1, 1, 1, y)
            #define color_rgb_clipRGB_2  zebra_rgb_color(0, 1, 1, 1, y+1)

            uint32_t * const v_row = (uint32_t*)( lvram        + BM2LV_R(y)    );  // 2 pixels
            uint32_t * const b_row = (uint32_t*)( bvram        + BM_R(y)       );  // 4 pixels
            uint32_t * const m_row = (uint32_t*)( bvram_mirror + BM_R(y)       );  // 4 pixels
            
            uint32_t* lvp; // that's a moving pointer through lv vram
            uint32_t* bp;  // through bmp vram
            uint32_t* mp;  // through mirror

            for (int x = os.x0; x < os.x_max; x += 4)
            {
                lvp = v_row + (BM2LV_X(x) >> 1);
                bp = b_row + (x >> 2);
                mp = m_row + (x >> 2);
                #define BP (*bp)
                #define MP (*mp)
                #define BN (*(bp + BMPPITCH/4))
                #define MN (*(mp + BMPPITCH/4))
                if (BP != 0 && BP != MP) { little_cleanup(bp, mp); continue; }
                if (BN != 0 && BN != MN) { little_cleanup(bp + (BMPPITCH >> 2), mp + (BMPPITCH >> 2)); continue; }
                if ((MP & 0x80808080) || (MN & 0x80808080)) continue;
                
                if (zebra_colorspace == 1 && !EXT_MONITOR_RCA) // rgb
                {
                    int Y, R, G, B;
                    //~ uyvy2yrgb(*lvp, &Y, &R, &G, &B);
                    COMPUTE_UYVY2YRGB(*lvp, Y, R, G, B);

                    if(unlikely(Y < zll)) // underexposed
                    {
                        BP = MP = color_rgb_under;
                        BN = MN = color_rgb_under_2;
                    }
                    else
                    {
                        //~ BP = MP = zebra_rgb_color(Y < zll, R > zlh, G > zlh, B > zlh, y);
                        //~ BN = MN = zebra_rgb_color(Y < zll, R > zlh, G > zlh, B > zlh, y+1);

                        if (unlikely(R > zlr)) // R clipped
                        {
                            if (unlikely(G > zlg)) // RG clipped
                            {
                                if (B > zlb) // RGB clipped (all of them)
                                {
                                    BP = MP = color_rgb_clipRGB;
                                    BN = MN = color_rgb_clipRGB_2;
                                }
                                else // only R and G clipped
                                {
                                    BP = MP = color_rgb_clipRG;
                                    BN = MN = color_rgb_clipRG_2;
                                }
                            }
                            else // R clipped, G not clipped
                            {
                                if (unlikely(B > zlb)) // only R and B clipped
                                {
                                    BP = MP = color_rgb_clipRB;
                                    BN = MN = color_rgb_clipRB_2;
                                }
                                else // only R clipped
                                {
                                    BP = MP = color_rgb_clipR;
                                    BN = MN = color_rgb_clipR_2;
                                }
                            }
                        }
                        else // R not clipped
                        {
                            if (unlikely(G > zlg)) // R not clipped, G clipped
                            {
                                if (unlikely(B > zlb)) // only G and B clipped
                                {
                                    BP = MP = color_rgb_clipGB;
                                    BN = MN = color_rgb_clipGB_2;
                                }
                                else // only G clipped
                                {
                                    BP = MP = color_rgb_clipG;
                                    BN = MN = color_rgb_clipG_2;
                                }
                            }
                            else // R not clipped, G not clipped
                            {
                                if (unlikely(B > zlb)) // only B clipped
                                {
                                    BP = MP = color_rgb_clipB;
                                    BN = MN = color_rgb_clipB_2;
                                }
                                else // nothing clipped
                                {
                                    BN = MN = BP = MP = 0;
                                }
                            }
                        }
                    }
                }
                else // luma
                {
                    int p0 = (*lvp) >> 8 & 0xFF;
                    if (unlikely(p0 > zlh))
                    {
                        BP = MP = color_over;
                        BN = MN = color_over_2;
                    }
                    else if (unlikely(p0 < zll))
                    {
                        BP = MP = color_under;
                        BN = MN = color_under_2;
                    }
                    else
                        BN = MN = BP = MP = 0;
                }
                    
                #undef MP
                #undef BP
                #undef BN
                #undef MN
            }
        }
    }
}
#endif

#if defined(FEATURE_FOCUS_PEAK) || defined(CONFIG_5D4)
static inline int FAST calc_peak(const uint8_t* p8, const int pitch)
{
    // approximate second derivative with a Laplacian kernel:
    //     -1
    //  -1  4 -1
    //     -1
    const int p8_xmin1 = (int)(*(p8 - 2));
    const int p8_xplus1 = (int)(*(p8 + 2));
    const int p8_ymin1 = (int)(*(p8 - pitch));
    const int p8_yplus1 = (int)(*(p8 + pitch));

    int result = ((int)(*p8) * 4);
    result -= p8_xplus1 + p8_xmin1 + p8_yplus1 + p8_ymin1;

    int e = ABS(result);

    if (focus_peaking_filter_edges)
    {
        // filter out strong edges where first derivative is strong
        // as these are usually false positives
        int d1x = ABS(p8_xplus1 - p8_xmin1);
        int d1y = ABS(p8_yplus1 - p8_ymin1);
        int d1 = MAX(d1x, d1y);
        e = MAX(e - ((d1 << focus_peaking_filter_edges) >> 2), 0) * 2;
    }
    return e;
}
#endif

#ifdef FEATURE_FOCUS_PEAK

/* superseded by the peak_d2xy algorithm (2012-09-01)
static inline int peak_d1xy(uint8_t* p8)
{
    int p_cc = (int)(*p8);
    int p_rc = (int)(*(p8 + 2));
    int p_cd = (int)(*(p8 + vram_lv.pitch));
    
    int e_dx = ABS(p_rc - p_cc);
    int e_dy = ABS(p_cd - p_cc);
    
    int e = MAX(e_dx, e_dy);
    return peak_scaling[MIN(e, 255)];
}*/

static inline int peak_d2xy_sharpen(uint8_t* p8)
{
    int orig = (int)(*p8);
    int diff = orig * 4 - (int)(*(p8 + 2));
    diff -= (int)(*(p8 - 2));
    diff -= (int)(*(p8 + vram_lv.pitch));
    diff -= (int)(*(p8 - vram_lv.pitch));
    int v = orig + (diff << 2);
    return COERCE(v, 0, 255);
}



static inline int FAST peak_d2xy(const uint8_t* p8)
{
    return calc_peak(p8, vram_lv.pitch);
}

#ifdef FEATURE_FOCUS_PEAK_DISP_FILTER

//~ static inline int peak_blend_solid(uint32_t* s, int e, int thr) { return 0x4C7F4CD5; }
//~ static inline int peak_blend_raw(uint32_t* s, int e) { return (e << 8) | (e << 24); }
static inline int peak_blend_alpha(uint32_t* s, int e)
{
    // e=0 => cold (original color)
    // e=255 => hot (red)
    
    uint8_t* s8u = (uint8_t*)s;
    int8_t*  s8s = (int8_t*)s;

    int y_cold = *(s8u+1);
    int u_cold = *(s8s);
    int v_cold = *(s8s+2);
    
    // red (255,0,0)
    const int y_hot = 76;
    const int u_hot = -43;
    const int v_hot = 127;
    
    int er = 255-e;
    int y = (y_cold * er + y_hot * e) >> 8;
    int u = (u_cold * er + u_hot * e) >> 8;
    int v = (v_cold * er + v_hot * e) >> 8;
    
    return UYVY_PACK(u,y,v,y);
}

static int peak_scaling[256];

void FAST peak_disp_filter()
{
    uint32_t* src_buf;
    uint32_t* dst_buf;
    if (lv)
    {
        display_filter_get_buffers(&src_buf, &dst_buf);
    }
    else if (PLAY_OR_QR_MODE)
    {
        void* aux_buf = (void*)YUV422_HD_BUFFER_2;
        void* current_buf = get_yuv422_vram()->vram;
        if (!current_buf) return;
        int w = get_yuv422_vram()->width;
        int h = get_yuv422_vram()->height;
        int buf_size = w * h * 2;
        memcpy(aux_buf, current_buf, buf_size);
        
        src_buf = aux_buf;
        dst_buf = current_buf;
    }
    else return;

    static int thr = 50;
    static int thr_increment = 1;
    static int thr_delta = 0;
    
    #define FOCUSED_THR 64
    // the percentage selected in menu represents how many pixels are considered in focus
    // let's say above some FOCUSED_THR
    // so, let's scale edge value so that e=thr maps to e=FOCUSED_THR
    for (int i = 0, i_fthr = 0; i < 255; i++, i_fthr += FOCUSED_THR)
        peak_scaling[i] = MIN(i_fthr / thr, 255);
    
    int n_over = 0;
    int n_total = 720 * (os.y_max - os.y0) / 2;

    #define PEAK_LOOP for (int i = 720 * (os.y0/2), max = 720 * (os.y_max/2); i < max; i++)
    // generic loop:
    //~ for (int i = 720 * (os.y0/2); i < 720 * (os.y_max/2); i++)
    //~ {
        //~ int e = peak_compute((uint8_t*)&src_buf[i] + 1);
        //~ dst_buf[i] = peak_blend(&src_buf[i], e, blend_thr);
        //~ if (unlikely(e > FOCUSED_THR)) n_over++;
    //~ }
    
    if (focus_peaking_disp == 4) // raw
    {
        PEAK_LOOP
        {
            int e = peak_d2xy((uint8_t*)&src_buf[i] + 1);
            e = MIN(e * 4, 255);
            dst_buf[i] = (e << 8) | (e << 24);
        }
    }
    
    else if (focus_peaking_grayscale)
    {
        if (focus_peaking_disp == 1) 
        {
            PEAK_LOOP
            {
                int e = peak_d2xy((uint8_t*)&src_buf[i] + 1);
                e = peak_scaling[MIN(e, 255)];
                if (likely(e < FOCUSED_THR)) dst_buf[i] = src_buf[i] & 0xFF00FF00;
                else 
                { 
                    dst_buf[i] = 0x4C7F4CD5; // red
                    n_over++;
                }
            }
        }
        else if (focus_peaking_disp == 2) // alpha
        {
            PEAK_LOOP
            {
                int e = peak_d2xy((uint8_t*)&src_buf[i] + 1);
                e = peak_scaling[MIN(e, 255)];
                if (likely(e < 20)) dst_buf[i] = src_buf[i] & 0xFF00FF00;
                else dst_buf[i] = peak_blend_alpha(&src_buf[i], e);
                if (unlikely(e > FOCUSED_THR)) n_over++;
            }
        }
        else if (focus_peaking_disp == 3) // sharp
        {
            PEAK_LOOP
            {
                int e = peak_d2xy_sharpen((uint8_t*)&src_buf[i] + 1);
                dst_buf[i] = (src_buf[i] & 0xFF000000) | ((e & 0xFF) << 8);
            }
        }
    }
    else // color
    {
        if (focus_peaking_disp == 1) 
        {
            PEAK_LOOP
            {
                int e = peak_d2xy((uint8_t*)&src_buf[i] + 1);
                e = peak_scaling[MIN(e, 255)];
                if (likely(e < FOCUSED_THR)) dst_buf[i] = src_buf[i];
                else 
                { 
                    dst_buf[i] = 0x4C7F4CD5; // red
                    n_over++;
                }
            }
        }
        else if (focus_peaking_disp == 2) // alpha
        {
            PEAK_LOOP
            {
                int e = peak_d2xy((uint8_t*)&src_buf[i] + 1);
                e = peak_scaling[MIN(e, 255)];
                if (likely(e < 20)) dst_buf[i] = src_buf[i];
                else dst_buf[i] = peak_blend_alpha(&src_buf[i], e);
                if (unlikely(e > FOCUSED_THR)) n_over++;
            }
        }
        else if (focus_peaking_disp == 3) // sharp
        {
            PEAK_LOOP
            {
                int e = peak_d2xy_sharpen((uint8_t*)&src_buf[i] + 1);
                dst_buf[i] = (src_buf[i] & 0xFFFF00FF) | ((e & 0xFF) << 8);
            }
        }
    }

    // update threshold for next iteration
    if (1000 * n_over / n_total > (int)focus_peaking_pthr)
    {
        if (thr_delta > 0) thr_increment++; else thr_increment = 1;
        thr += thr_increment;
    }
    else
    {
        if (thr_delta < 0) thr_increment++; else thr_increment = 1;
        thr -= thr_increment;
    }

    thr_increment = COERCE(thr_increment, -10, 10);
    thr = COERCE(thr, 10, 255);
    
    if (focus_peaking_disp == 3) thr = 64;
}
#endif

static void FAST focus_found_pixel(int x, int y, int e, int thr, uint8_t * const bvram)
{    
    int color = get_focus_color(thr, e);
    //~ int color = COLOR_RED;
    color = (color << 8) | color;
    
    uint16_t * const b_row = (uint16_t*)( bvram + BM_R(y) );   // 2 pixels
    uint16_t * const m_row = (uint16_t*)( bvram_mirror + BM_R(y) );   // 2 pixels

    const int x_half = x >> 1;
    uint32_t pixel = b_row[x_half];
    uint32_t mirror = m_row[x_half];
    const int pos = x_half + (BMPPITCH >> 1);
    uint32_t pixel2 = b_row[pos];
    uint32_t mirror2 = m_row[pos];
    if (mirror  & 0x8080) 
        return;
    if (mirror2 & 0x8080)
        return;
    if (pixel  != 0 && pixel  != mirror)
        return;
    if (pixel2 != 0 && pixel2 != mirror2)
        return;

    if (dirty_pixels_num < MAX_DIRTY_PIXELS)
    {
        dirty_pixel_values[dirty_pixels_num] = pixel + (pixel2 << 16);
        dirty_pixels[dirty_pixels_num++] = (void*)&b_row[x_half] - (void*)bvram;
    }

    b_row[x_half] = b_row[pos] = 
    m_row[x_half] = m_row[pos] = color;
}

static void focus_found_pixel_playback(int x, int y, int e, int thr, uint8_t * const bvram)
{    
    int color = get_focus_color(thr, e);

    uint16_t * const b_row = (uint16_t*)( bvram + BM_R(y) );   // 2 pixels
    uint16_t * const m_row = (uint16_t*)( bvram_mirror + BM_R(y) );   // 2 pixels

    const int x_half = x >> 1;
    uint16_t pixel = b_row[x_half];
    uint16_t mirror = m_row[x_half];
    if (mirror  & 0x8080) 
        return;
    if (pixel  != 0 && pixel  != mirror)
        return;

    bmp_putpixel_fast(bvram, x, y, color);
    bmp_putpixel_fast(bvram, x+1, y, color);
}
#endif

// returns how the focus peaking threshold changed
static int FAST
draw_zebra_and_focus( int Z, int F )
{
    if (unlikely(!get_global_draw())) return 0;

    uint8_t * const bvram = bmp_vram_real();
    if (unlikely(!bvram)) return 0;
    if (unlikely(!bvram_mirror)) return 0;
    
    #ifdef FEATURE_ZEBRA
    draw_zebras(Z);
    #endif
    
    #ifdef FEATURE_FOCUS_PEAK
    if (focus_peaking && focus_peaking_disp && !EXT_MONITOR_CONNECTED)
    {
        if (lv) 
        {
            return 0; // it's drawn from display filters routine
        }
        else  // display filters are not called in playback
        {
            if (F != 1) return 0; // problem: we need to update the threshold somehow
            peak_disp_filter(); return 0; 
        }
    }

    static int thr = 50;
    static int thr_increment = 1;
    static int prev_thr = 50;
    static int thr_delta = 0;

    if (F && focus_peaking)
    {
        // clear previously written pixels
        if (unlikely(!dirty_pixels)) dirty_pixels = malloc(MAX_DIRTY_PIXELS * sizeof(int));
        if (unlikely(!dirty_pixels)) return -1;
        if (unlikely(!dirty_pixel_values)) dirty_pixel_values = malloc(MAX_DIRTY_PIXELS * sizeof(int));
        if (unlikely(!dirty_pixel_values)) return -1;
        int i;
        for (i = 0; i < dirty_pixels_num; i++)
        {
            #define B1 *(uint16_t*)(bvram + dirty_pixels[i])
            #define B2 *(uint16_t*)(bvram + dirty_pixels[i] + BMPPITCH)
            #define M1 *(uint16_t*)(bvram_mirror + dirty_pixels[i])
            #define M2 *(uint16_t*)(bvram_mirror + dirty_pixels[i] + BMPPITCH)

            if (likely((B1 == 0 || B1 == M1)) && likely((B2 == 0 || B2 == M2)))
            {
                B1 = M1 = dirty_pixel_values[i] & 0xFFFF;
                B2 = M2 = dirty_pixel_values[i] >> 16;
            }
            #undef B1
            #undef B2
            #undef M1
            #undef M2
        }
        dirty_pixels_num = 0;
        
        uint32_t vram = (uint32_t)CACHEABLE(YUV422_LV_BUFFER_DISPLAY_ADDR);
        if (!vram) return 0;
        
        int off = get_y_skip_offset_for_overlays();
        int yStart = os.y0 + off + 8;
        int yEnd = os.y_max - off - 8;
        int xStart = os.x0 + 8;
        int xEnd = os.x_max - 8;
        int n_over = 0;

        #ifdef FEATURE_ANAMORPHIC_PREVIEW
        yStart = anamorphic_squeeze_bmp_y(yStart);
        yEnd   = anamorphic_squeeze_bmp_y(yEnd);
        #endif

        const uint8_t* p8; // that's a moving pointer
        
        zebra_update_lut();

        /** simple Laplacian filter
         *     -1
         *  -1  4 -1
         *     -1
         * 
         * Big endian:
         *  uyvy uyvy uyvy
         *  uyvy uYvy uyvy
         *  uyvy uyvy uyvy
         */

        int n_total = 0;
        if (lv) // fast, realtime
        {
            n_total = ((yEnd - yStart) * (xEnd - xStart)) / 6;
            for(int y = yStart; y < yEnd; y += 3)
            {
                uint32_t row = vram + BM2LV_R(y);
                
                for (int x = xStart; x < xEnd; x += 2)
                {
                    p8 = (uint8_t *)(row + bm_lv_x_cache[x - BMP_W_MINUS]);
                     
                    int e = peak_d2xy(p8);
                    
                    /* executed for 1% of pixels */
                    if (unlikely(e >= thr))
                    {
                        n_over++;
                        if (unlikely(dirty_pixels_num >= MAX_DIRTY_PIXELS)) break; // threshold too low, abort
                        focus_found_pixel(x, y, e, thr, bvram);
                    }
                }
            }
        }
        else // playback - can be slower and more accurate
        {
            n_total = ((yEnd - yStart) * (xEnd - xStart));
            for(int y = yStart; y < yEnd; y ++)
            {
                uint32_t row = vram + BM2LV_R(y);
                
                for (int x = xStart; x < xEnd; x ++)
                {
                    p8 = (uint8_t *)(row + bm_lv_x_cache[x - BMP_W_MINUS]);
                    int e = peak_d2xy(p8);
                    
                    /* executed for 1% of pixels */
                    if (unlikely(e >= thr))
                    {
                        n_over++;

                        if (unlikely(dirty_pixels_num >= MAX_DIRTY_PIXELS)) // threshold too low, abort
                            break;

                        if (F==1) focus_found_pixel_playback(x, y, e, thr, bvram);
                    }
                }
            }
        }

        //~ bmp_printf(FONT_LARGE, 10, 50, "%d ", thr);
        
        if (1000 * n_over / n_total > (int)focus_peaking_pthr)
        {
            if (thr_delta > 0) thr_increment++; else thr_increment = 1;
            thr += thr_increment;
        }
        else
        {
            if (thr_delta < 0) thr_increment++; else thr_increment = 1;
            thr -= thr_increment;
        }

        thr_increment = COERCE(thr_increment, -5, 5);
        int thr_min = 15;
        thr = COERCE(thr, thr_min, 255);


        thr_delta = thr - prev_thr;
        prev_thr = thr;

        if (n_over > MAX_DIRTY_PIXELS)
            return thr_delta;
    }

    return thr_delta;
    #endif
    
    return 0;
}

static void guess_focus_peaking_threshold()
{
#ifdef FEATURE_FOCUS_PEAK
    if (!focus_peaking) return;
    int prev_thr_delta = 1234;
    for (int i = 0; i < 50; i++)
    {
        int thr_delta = draw_zebra_and_focus(0,2);
        //~ bmp_printf(FONT_LARGE, 0, 0, "%x ", thr_delta); msleep(1000);
        if (!thr_delta) break;
        if (prev_thr_delta != 1234 && SGN(thr_delta) != SGN(prev_thr_delta)) break;
        prev_thr_delta = thr_delta;
    }
#endif
}


// clear only zebra, focus assist and whatever else is in BMP VRAM mirror
static void
clrscr_mirror( void )
{
    if (!lv && !PLAY_OR_QR_MODE) return;
    if (!get_global_draw()) return;

    uint8_t * const bvram = bmp_vram();
    if (!bvram) return;
    if (!bvram_mirror) return;

    int x, y;
    for( y = os.y0; y < os.y_max; y++ )
    {
        for( x = os.x0; x < os.x_max; x += 4 )
        {
            uint32_t* bp = (uint32_t*)bvram        + BM(x,y)/4;
            uint32_t* mp = (uint32_t*)bvram_mirror + BM(x,y)/4;
            #define BP (*bp)
            #define MP (*mp)
            if (BP != 0)
            { 
                if (BP == MP) BP = MP = 0;
                else little_cleanup(bp, mp);
            }           
            #undef MP
            #undef BP
        }
    }
}

#ifdef FEATURE_ZEBRA
static MENU_UPDATE_FUNC(zebra_draw_display)
{
#ifdef CONFIG_5D4
    if (zebra_draw && zebra_colorspace == 1 && (hist_draw || waveform_draw))
        MENU_SET_WARNING(MENU_WARN_ADVICE, "RGB currently requires Histogram and Waveform OFF.");
#endif
    unsigned z = MENU_CURRENT_VALUE;
    
    int over_disabled = (zebra_level_hi > 100);
    int under_disabled = (zebra_level_lo == 0);
    
    if (z)
    {
        MENU_SET_VALUE(
            "%s, ",
            zebra_colorspace == 0 ? "Luma" :
            zebra_colorspace == 1 ? "RGB" : "LumaFast"
        );
    
        if (over_disabled)
        {
            MENU_APPEND_VALUE(
                "under %d%%",
                zebra_level_lo
            );
        }
        else if (under_disabled)
        {
            MENU_APPEND_VALUE(
                "over %d%%",
                zebra_level_hi
            );
        }
        else
        {
            MENU_APPEND_VALUE(
                "%d..%d%%",
                zebra_level_lo, zebra_level_hi
            );
        }
    }

    #ifdef FEATURE_RAW_ZEBRAS
    if (z && can_use_raw_overlays_menu())
    {
        raw_zebra_update(entry, info);
        if (RAW_ZEBRA_ENABLE) MENU_SET_VALUE("RAW RGB");
    }
    #endif
}

static MENU_UPDATE_FUNC(zebra_param_not_used_for_raw)
{
    #ifdef FEATURE_RAW_ZEBRAS
    if (raw_zebra_enable && can_use_raw_overlays_menu())
        MENU_SET_WARNING(RAW_ZEBRA_ENABLE ? MENU_WARN_NOT_WORKING : MENU_WARN_ADVICE, "Not used for RAW zebras.");
    #endif
}

static MENU_UPDATE_FUNC(zebra_level_display)
{
    int level = MENU_CURRENT_VALUE;
    if (level == 0 || level > 100)
    {
        MENU_SET_VALUE("Disabled");
        MENU_SET_ICON(MNI_PERCENT_OFF, 0);
        MENU_SET_ENABLED(0);
    }
    else
    {
#ifdef CONFIG_5D4
        /*
         * GD-D6-ZEBRA26Y-SUBMENU-CALIBRATED-Y
         *
         * Display the same Y boundary actually used by the
         * hardware-calibrated 5D4 Zebra renderer.
         *
         * Overexposure uses Y > zlh, so display zlh + 1:
         * the first luma code that receives Zebra.
         *
         * Underexposure uses Y < zll, so display zll:
         * the configured lower boundary.
         */
        int y_level;

        if (entry->priv == &zebra_level_hi)
        {
            y_level =
                gd5d4_zebra_luma_hi_from_percent(level) + 1;
        }
        else if (entry->priv == &zebra_level_lo)
        {
            y_level =
                gd5d4_zebra_luma_lo_from_percent(level);
        }
        else
        {
            y_level =
                (level * 255 + 50) / 100;
        }

        /*
         * GD-D6-ZEBRA26Y-R3-MENU-VARARG-PAD
         *
         * Keep the historical dummy argument between formatted
         * integer values.
         *
         * On 5D4.133, ML snprintf() forwards a va_list to Canon
         * vsnprintf(). Hardware + disassembly showed that without
         * this padding the second %d reads the following stack slot
         * instead of y_level (observed 0x20C460 = menu info.25).
         */
        MENU_SET_VALUE(
            "%d%% (%d)",
            level, 0,
            y_level
        );
#else
        MENU_SET_VALUE(
            "%d%% (%d)",
            level,
            (level * 255 + 50) / 100
        );
#endif
    }
    
    zebra_param_not_used_for_raw(entry, info);
}
#endif


#if defined(FEATURE_FOCUS_PEAK) || defined(CONFIG_5D4)
static MENU_UPDATE_FUNC(focus_peaking_display)
{
    unsigned f = MENU_CURRENT_VALUE;
#ifdef CONFIG_5D4
    if (f && !gd5d4_focus_scope())
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Focus Peak requires Zebra, Histogram and Waveform OFF.");
#endif
    if (f)
        MENU_SET_VALUE(
            "ON,%d.%d,%s%s",
            focus_peaking_pthr / 10, focus_peaking_pthr % 10, 
            focus_peaking_color == 0 ? "R" :
            focus_peaking_color == 1 ? "G" :
            focus_peaking_color == 2 ? "B" :
            focus_peaking_color == 3 ? "C" :
            focus_peaking_color == 4 ? "M" :
            focus_peaking_color == 5 ? "Y" :
            focus_peaking_color == 6 ? "global" :
            focus_peaking_color == 7 ? "local" : "err",
            #ifdef CONFIG_5D4
            ""
#else
            focus_peaking_grayscale ? ",Gray" : ""
#endif
        );
}

static void focus_peaking_adjust_thr(void* priv, int delta)
{
    focus_peaking_pthr = (int)focus_peaking_pthr + (focus_peaking_pthr < 10 ? 1 : 5) * delta;
    if ((int)focus_peaking_pthr > 50) focus_peaking_pthr = 1;
    if ((int)focus_peaking_pthr <= 0) focus_peaking_pthr = 50;
}
#endif

#ifdef FEATURE_WAVEFORM
static MENU_UPDATE_FUNC(waveform_print)
{
    if (waveform_draw)
        MENU_SET_VALUE(
            waveform_size == 0 ? "Small" : 
            waveform_size == 1 ? "Large" : 
                                 "FullScreen"
        );
}
#endif

#ifdef FEATURE_GLOBAL_DRAW
#ifdef CONFIG_5D4
/*
 * GD-D6-ZEBRA26B-WHEEL1TO1
 *
 * Zebra percentage thresholds are precision controls.
 * One logical wheel click must always mean exactly one percentage
 * point, independent of generic menu fast-toggle timing.
 */
static MENU_SELECT_FUNC(gd5d4_zebra_level_select)
{
    int step = (delta > 0) ? 1 : -1;

    if (priv == &zebra_level_lo)
    {
        menu_numeric_toggle(
            (int *)priv,
            step,
            0,
            20
        );
    }
    else if (priv == &zebra_level_hi)
    {
        menu_numeric_toggle(
            (int *)priv,
            step,
            70,
            101
        );
    }
}
#endif


static MENU_UPDATE_FUNC(global_draw_display)
{
#ifdef CONFIG_5D4
    extern volatile int lv_5d4;
    const int menu_lv = lv_5d4;
    MENU_SET_ENABLED(global_draw != 0);
#else
    const int menu_lv = lv;
#endif

    if (disp_profiles_0)
    {
        MENU_SET_RINFO("DISP %d", get_disp_mode());
        if (entry->selected && info->can_custom_draw) bmp_printf(FONT(FONT_MED, COLOR_CYAN, COLOR_BLACK), 700 - font_med.width * strlen(Q_BTN_NAME), info->y + font_large.height, Q_BTN_NAME);
    }

    #ifdef CONFIG_5D3
    if (hdmi_code >= 5 && video_mode_resolution>0) // unusual VRAM parameters
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Not compatible with HDMI 50p/60p.");
    #endif
    if (menu_lv && lv_disp_mode && ZEBRAS_IN_LIVEVIEW)
    {
#ifdef CONFIG_5D4
        /*
         * GD-D6-ZEBRA26J-CANON-OVERLAY-GATING
         *
         * Hardware testing showed repeated layer1 XIMR updates
         * interfere with Canon Electronic Level refresh.
         * Keep the entry selectable, but explain the clean-LV
         * requirement.
         */
        MENU_SET_WARNING(
            MENU_WARN_ADVICE,
            "Press " INFO_BTN_NAME
            " (outside ML menu) to hide Canon overlays."
        );
#else
        MENU_SET_WARNING(
            MENU_WARN_NOT_WORKING,
            "Press " INFO_BTN_NAME
            " (outside ML menu) to turn Canon displays off."
        );
#endif
    }
    if (global_draw && menu_lv && !ZEBRAS_IN_LIVEVIEW)
    {
        MENU_SET_ENABLED(0);
    }
    if (global_draw && !menu_lv && !ZEBRAS_IN_QUICKREVIEW)
    {
        MENU_SET_ENABLED(0);
    }
}
#endif

#ifdef FEATURE_MAGIC_ZOOM
static MENU_UPDATE_FUNC(zoom_overlay_display)
{
    if (zoom_overlay_enabled) MENU_SET_VALUE(
        "%s%s%s%s%s",
        zoom_overlay_trigger_mode == 0 ? "err" :
#ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
        zoom_overlay_trigger_mode == 1 ? "HalfS, " :
        zoom_overlay_trigger_mode == 2 ? "Focus, " :
        zoom_overlay_trigger_mode == 3 ? "F+HS, " : "ALW, ",
#else
        zoom_overlay_trigger_mode == 1 ? "Zrec, " :
        zoom_overlay_trigger_mode == 2 ? "F+Zr, " :
        zoom_overlay_trigger_mode == 3 ? "(+), " : "ALW, ",
#endif

        zoom_overlay_trigger_mode == 0 ? "" :
            zoom_overlay_size == 0 ? "Small, " :
            zoom_overlay_size == 1 ? "Med, " :
            zoom_overlay_size == 2 ? "Large, " : "FullScreen",

        zoom_overlay_trigger_mode == 0 || zoom_overlay_size == 3 ? "" :
            zoom_overlay_pos == 0 ? "AFbox, " :
            zoom_overlay_pos == 1 ? "TL, " :
            zoom_overlay_pos == 2 ? "TR, " :
            zoom_overlay_pos == 3 ? "BR, " :
            zoom_overlay_pos == 4 ? "BL, " : "err",

        zoom_overlay_trigger_mode == 0 || zoom_overlay_size == 3 ? "" :
            zoom_overlay_x == 0 ? "1:1" :
            zoom_overlay_x == 1 ? "2:1" :
            zoom_overlay_x == 2 ? "3:1" :
            zoom_overlay_x == 3 ? "4:1" : "err",

        zoom_overlay_trigger_mode == 0 || zoom_overlay_size == 3 ? "" :
            zoom_overlay_split == 0 ? "" :
            zoom_overlay_split == 1 ? ", Ss" :
            zoom_overlay_split == 2 ? ", Sz" : "err"

    );

    if (EXT_MONITOR_RCA)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Magic Zoom does not work with SD monitors");
    else if (hdmi_code >= 5)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Magic Zoom does not work in HDMI 1080i.");
    #if defined(CONFIG_DISPLAY_FILTERS) && defined(CONFIG_CAN_REDIRECT_DISPLAY_BUFFER) && !defined(CONFIG_CAN_REDIRECT_DISPLAY_BUFFER_EASILY)
    extern int display_broken_for_mz(); /* tweaks.c */
    if (display_broken_for_mz())
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "After using display filters, go outside LiveView and back.");
    #endif
    #if !defined(CONFIG_6D) && !defined(CONFIG_5D3) && !defined(CONFIG_EOSM)
    else if (is_movie_mode() && video_mode_fps > 30)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Magic Zoom does not work well in current video mode");
    #endif
    else if (is_movie_mode() && video_mode_crop && zoom_overlay_size == 3)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Full-screen Magic Zoom does not work in crop mode");
    else if (zoom_overlay_enabled && zoom_overlay_trigger_mode && !get_zoom_overlay_trigger_mode() && get_global_draw()) // MZ enabled, but for some reason it doesn't work in current mode
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Magic Zoom is not available in this mode");
}
#endif

#ifdef FEATURE_SPOTMETER
static MENU_UPDATE_FUNC(spotmeter_menu_display)
{
    if (spotmeter_draw)
    {
        MENU_SET_VALUE(
            "%s%s",
            
            spotmeter_formula == 0 ? "Percent" :
            spotmeter_formula == 1 ? "0..255" :
            spotmeter_formula == 2 ? "RGB" :          
            spotmeter_formula == 3 ? "RAW" : "Percent RGB",

            spotmeter_draw && spotmeter_position ? ", AFbox" : ""
        );
        
        #ifdef FEATURE_RAW_SPOTMETER
        if (spotmeter_formula == 3)
        {
            menu_checkdep_raw(entry, info);
        }
        #endif
    }
}
#endif

void get_spot_yuv_ex(int size_dxb, int dx, int dy, int* Y, int* U, int* V, int draw, int erase)
{
    struct vram_info *  vram = get_yuv422_vram();

    if( !vram->vram )
        return;
    const uint16_t*     vr = (void*) vram->vram;
    const unsigned      width = vram->width;
    //~ const unsigned      pitch = vram->pitch;
    //~ const unsigned      height = vram->height;
    int                 x, y;

    int xcb = os.x0 + os.x_ex/2 + dx;
    int ycb = os.y0 + os.y_ex/2 + dy;
    int xcl = BM2LV_X(xcb);
    int ycl = BM2LV_Y(ycb);
    int dxl = BM2LV_DX(size_dxb);

    if (erase)
    {
        // clean previous marker
        static int spy_pre_xcb = -1;
        static int spy_pre_ycb = -1;
        if ( spy_pre_xcb != -1 && spy_pre_ycb != -1  && (spy_pre_xcb != xcb || spy_pre_ycb != ycb) ) {
            bmp_draw_rect(0, spy_pre_xcb - size_dxb, spy_pre_ycb - size_dxb, 2*size_dxb, 2*size_dxb);
        }
        spy_pre_xcb = xcb;
        spy_pre_ycb = ycb;
    }
    
    if (draw)
    {
        bmp_draw_rect(COLOR_WHITE, xcb - size_dxb, ycb - size_dxb, 2*size_dxb, 2*size_dxb);
    }
    
    unsigned sy = 0;
    int32_t su = 0, sv = 0; // Y is unsigned, U and V are signed
    // Sum the values around the center
    for( y = ycl - dxl ; y <= ycl + dxl ; y++ )
    {
        for( x = xcl - dxl ; x <= xcl + dxl ; x++ )
        {
            uint16_t p = vr[ x + y * width ];
            sy += (p >> 8) & 0xFF;
            if (x % 2) sv += (int8_t)(p & 0x00FF); else su += (int8_t)(p & 0x00FF);
        }
    }

    const int dx1_two_plus1 = (2 * dxl + 1);
    const int val = (dxl + 1) * dx1_two_plus1;
    sy /= dx1_two_plus1 * dx1_two_plus1;
    su /= val;
    sv /= val;

    *Y = sy;
    *U = su;
    *V = sv;
}

void get_spot_yuv(int dxb, int* Y, int* U, int* V)
{
    get_spot_yuv_ex(dxb, 0, 0, Y, U, V, 1, 0);
}

// for surface cleaning
static int spm_pre_xcb = -1;
static int spm_pre_ycb = -1;

int get_spot_motion(int dxb, int xcb, int ycb, int draw)
{
    struct vram_info *  vram = get_yuv422_vram();

    if( !vram->vram )
        return 0;
    const uint16_t*     vr1 = (void*)YUV422_LV_BUFFER_DISPLAY_ADDR;
    const uint16_t*     vr2 = (void*)get_fastrefresh_422_buf();
    uint8_t * const     bm = bmp_vram();
    if (!bm) return 0;
    const unsigned      width = vram->width;
    int                 x, y;


    const int xcl = BM2LV_X(xcb);
    const int ycl = BM2LV_Y(ycb);
    const int dxl = BM2LV_DX(dxb);

	// surface cleaning
	if ( spm_pre_xcb != -1 && spm_pre_ycb != -1 && draw && (spm_pre_xcb != xcb || spm_pre_ycb != ycb) ) {
		int p_xcl = BM2LV_X(spm_pre_xcb);
		int p_ycl = BM2LV_Y(spm_pre_ycb);
		int ymax = p_ycl + dxl+5;
		int xmax = p_xcl + dxl+5;
		int x, y;
		for( y = p_ycl - (dxl+5) ; y <= ymax ; y++ ) {
		    const int yskip = y * BMPPITCH;
		    for( x = p_xcl - (dxl+5) ; x <= xmax ; x++ )
		    {
		        bm[x + yskip] = 0;
		    }
		}
	}

	spm_pre_xcb = xcb;
	spm_pre_ycb = ycb;

    for (int ddxb = dxb; ddxb < dxb+5; ddxb++) {
		draw_line(xcb - ddxb, ycb - ddxb, xcb + ddxb, ycb - ddxb, COLOR_WHITE);
		draw_line(xcb + ddxb, ycb - ddxb, xcb + ddxb, ycb + ddxb, COLOR_WHITE);
		draw_line(xcb + ddxb, ycb + ddxb, xcb - ddxb, ycb + ddxb, COLOR_WHITE);
		draw_line(xcb - ddxb, ycb + ddxb, xcb - ddxb, ycb - ddxb, COLOR_WHITE);
    }

    unsigned D = 0;
    for( y = ycl - dxl ; y <= ycl + dxl ; y++ )
    {
        const int yskip = y * width;
        const int y_skip_pitch = y * BMPPITCH;
        for( x = xcl - dxl ; x <= xcl + dxl ; x++ )
        {
            const int pos = x + yskip;
            int p1 = (vr1[pos] >> 8) & 0xFF;
            int p2 = (vr2[pos] >> 8) & 0xFF;
            int dif = ABS(p1 - p2);
            D += dif;
            if (draw) bm[x + y_skip_pitch] = falsecolor_value_ex(5, dif & 0xFF);
        }
    }

    D <<= 1;
    const int val = (2 * dxl + 1);
    D /= val * val;
    return D;
}

int get_spot_focus(int dxb)
{
    struct vram_info *  vram = get_yuv422_vram();

    if( !vram->vram )
        return 0;
    const uint32_t*     vr = (uint32_t*) vram->vram; // 2px
    const unsigned      width = vram->width;
    //~ const unsigned      pitch = vram->pitch;
    //~ const unsigned      height = vram->height;
    int                 x, y;
    
    unsigned sf = 0;
    unsigned br = 0;

    int xcb = os.x0 + os.x_ex/2;
    int ycb = os.y0 + os.y_ex/2;
    int xcl = BM2LV_X(xcb);
    int ycl = BM2LV_Y(ycb);
    int dxl = BM2LV_DX(dxb);
    
    // Sum the absolute difference of values around the center
    for( y = ycl - dxl ; y <= ycl + dxl ; y++ )
    {
        const int yskip = y * (width >> 1);
        for( x = xcl - dxl ; x <= xcl + dxl ; x++ )
        {
            uint32_t p = vr[ x/2 + yskip ];
            int32_t p0 = (p >> 24) & 0xFF;
            int32_t p1 = (p >>  8) & 0xFF;
            sf += ABS(p1 - p0);
            br += p1 + p0;
        }
    }
    return sf / (br >> 14);
}

#ifdef FEATURE_SPOTMETER

static int spot_prev_xcb = 0;
static int spot_prev_ycb = 0;
static int spotmeter_dirty = 0;

// will be called from prop_handler PROP_LV_AFFRAME
// no BMP_LOCK here, please
void
spotmeter_erase()
{
    if (!spotmeter_dirty) return;
    spotmeter_dirty = 0;

    int xcb = spot_prev_xcb;
    int ycb = spot_prev_ycb;
    int dx = spotmeter_formula == 2 ? 52 : (spotmeter_formula == SPTMTR_F_RGB_PERCENT ? 80: 26); 
    int y0 = -13;
    uint32_t* M = (uint32_t*)get_bvram_mirror();
    uint32_t* B = (uint32_t*)bmp_vram();
    for(int y = (ycb&~1) + y0 ; y <= (ycb&~1) + 36 ; y++ )
    {
        for(int x = xcb - dx ; x <= xcb + dx ; x+=4 )
        {
            uint8_t* m = (uint8_t*)(&(M[BM(x,y)/4])); //32bit to 8bit 
            if (*m == 0x80) *m = 0;
            m++;
            if (*m == 0x80) *m = 0;
            m++;
            if (*m == 0x80) *m = 0;
            m++;
            if (*m == 0x80) *m = 0;
            B[BM(x,y)/4] = 0;
        }
    }
}

/* spotmeter position in QR mode */
/* (in LiveView it's linked to focus box, but in QR we can't always move the LV box) */
static int spotmeter_playback_offset_x = 0;
static int spotmeter_playback_offset_y = 0;

static void spotmeter_step()
{
    if (gui_menu_shown()) return;
    if (!get_global_draw()) return;
    if (digic_zoom_overlay_enabled()) return; // incorrect readings
    //~ if (!lv) return;
    if (!PLAY_OR_QR_MODE)
    {
        if (!lv_luma_is_accurate()) return;
    }
    struct vram_info *  vram = get_yuv422_vram();

    if( !vram->vram )
        return;

    if (!PLAY_OR_QR_MODE)
        spotmeter_erase();
    
    const uint16_t*     vr = (uint16_t*) vram->vram;
    const unsigned      width = vram->width;
    //~ const unsigned      pitch = vram->pitch;
    //~ const unsigned      height = vram->height;
    const unsigned      dxb = spotmeter_size;
    //unsigned        sum = 0;
    int                 x, y;

    int xcb = os.x0 + os.x_ex/2;
    int ycb = os.y0 + os.y_ex/2;
    
    if (spotmeter_position == 1) // AF frame
    {
        int aff_x0 = 360;
        int aff_y0 = 240;
        if (lv)
        {
            if (lv_dispsize == 1)
                get_afframe_pos(720, 480, &aff_x0, &aff_y0);
        }
        else
        {
            spotmeter_playback_offset_x = COERCE(spotmeter_playback_offset_x, -300, 300);
            spotmeter_playback_offset_y = COERCE(spotmeter_playback_offset_y, -200, 200);
            aff_x0 = 360 + spotmeter_playback_offset_x;
            aff_y0 = 240 + spotmeter_playback_offset_y;
        }
        xcb = N2BM_X(aff_x0);
        ycb = N2BM_Y(aff_y0);
        xcb = COERCE(xcb, os.x0 + 50, os.x_max - 50);
        ycb = COERCE(ycb, os.y0 + 50, os.y_max - 50);
    }
    
    // save coords, so we know where to erase the spotmeter from
    spot_prev_xcb = xcb;
    spot_prev_ycb = ycb;
    spotmeter_dirty = 1;
    
    int xcl = BM2LV_X(xcb);
    int ycl = BM2LV_Y(ycb);
    int dxl = BM2LV_DX(dxb);
    
    unsigned sy = 0;
    int32_t su = 0, sv = 0; // Y is unsigned, U and V are signed
    // Sum the values around the center
    for( y = ycl - dxl ; y <= ycl + dxl ; y++ )
    {
        for( x = xcl - dxl ; x <= xcl + dxl ; x++ )
        {
            uint16_t p = vr[ x + y * width ];
            sy += (p >> 8) & 0xFF;
            if (x % 2) sv += (int8_t)(p & 0x00FF); else su += (int8_t)(p & 0x00FF);
        }
    }

    const int two_dx1_plus1 = (2 * dxl + 1);
    const int val = (dxl + 1) * two_dx1_plus1;
    sy /= two_dx1_plus1 * two_dx1_plus1;
    su /= val;
    sv /= val;

    // Scale to 100%
    const unsigned      scaled = (101 * sy) >> 8;

    #ifdef FEATURE_RAW_SPOTMETER
    int raw_luma = 0;
    int raw_ev = 0;
    if (can_use_raw_overlays() && raw_update_params())
    {
        const int xcr = BM2RAW_X(xcb);
        const int ycr = BM2RAW_Y(ycb);
        const int dxr = BM2RAW_DX(dxb);

        raw_luma = 0;
        int raw_count = 0;
        for( y = ycr - dxr ; y <= ycr + dxr ; y++ )
        {
            if (y < raw_info.active_area.y1 || y > raw_info.active_area.y2) continue;
            for( x = xcr - dxr ; x <= xcr + dxr ; x++ )
            {
                if (x < raw_info.active_area.x1 || x > raw_info.active_area.x2) continue;

                raw_luma += raw_get_pixel(x, y);
                raw_count++;
                
                /* define this to check if spotmeter reads from the right place;
                 * you should see some gibberish on raw zebras, right inside the spotmeter box */
                #ifdef RAW_SPOTMETER_TEST
                raw_set_pixel(raw_buf, x, y, rand());
                #endif
            }
        }
        if (!raw_count) return;
        raw_luma /= raw_count;
        raw_ev = (int) roundf(10.0 * raw_to_ev(raw_luma));
    }
    #endif
    
    // spotmeter color: 
    // black on transparent, if brightness > 60%
    // white on transparent, if brightness < 50%
    // previous value otherwise
    
    // if false color is active, draw white on semi-transparent gray

    // protect the surroundings from zebras
    #ifndef RAW_SPOTMETER_TEST
    uint32_t* M = (uint32_t*)get_bvram_mirror();
    uint32_t* B = (uint32_t*)bmp_vram();

    int dx = spotmeter_formula == 2 ? 52 : 26;
    int y0 = arrow_keys_shortcuts_active() ? (int)(36 - font_med.height) : (int)(-13);
    for( y = (ycb&~1) + y0 ; y <= (ycb&~1) + 36 ; y++ )
    {
        for( x = xcb - dx ; x <= xcb + dx ; x+=4 )
        {
            uint8_t* m = (uint8_t*)(&(M[BM(x,y)/4])); //32bit to 8bit 
            if (!(*m & 0x80)) *m = 0x80;
            m++;
            if (!(*m & 0x80)) *m = 0x80;
            m++;
            if (!(*m & 0x80)) *m = 0x80;
            m++;
            if (!(*m & 0x80)) *m = 0x80;
            B[BM(x,y)/4] = 0;
        }
    }
    #endif
    
    static int fg = 0;
    if (scaled > 60) fg = COLOR_BLACK;
    if (scaled < 50 || falsecolor_draw) fg = COLOR_WHITE;
    int bg = fg == COLOR_BLACK ? COLOR_WHITE : COLOR_BLACK;
    int fnt = FONT(SHADOW_FONT(FONT_MED), fg, bg);

    if (!arrow_keys_shortcuts_active())
    {
        bmp_draw_rect(COLOR_WHITE, xcb - dxb, ycb - dxb, 2*dxb+1, 2*dxb+1);
        bmp_draw_rect(COLOR_BLACK, xcb - dxb + 1, ycb - dxb + 1, 2*dxb+1-2, 2*dxb+1-2);
    }
    ycb += dxb + 20;
    ycb -= font_med.height/2;

    #ifdef FEATURE_RAW_SPOTMETER
    if (spotmeter_formula == 3)
    {
        if (can_use_raw_overlays())
        {
            bmp_printf(
                fnt | FONT_ALIGN_CENTER,
                xcb, ycb, 
                "-%d.%d EV",
                -raw_ev/10, 
                -raw_ev%10
            );
        }
        else // will fall back to percent if no raw data is available
        {
            goto fallback_from_raw;
        }
    }
    #endif
    
    if (spotmeter_formula <= 1)
    {
#ifdef FEATURE_RAW_SPOTMETER
fallback_from_raw:
#endif
        bmp_printf(
            fnt | FONT_ALIGN_CENTER,
            xcb, ycb, 
            "%3d%s",
            spotmeter_formula == 1 ? sy : scaled,
            spotmeter_formula == 1 ? "" : "%"
        );
    }
    else if (spotmeter_formula == 2)
    {
        int uyvy = UYVY_PACK(su,sy,sv,sy);
        int R,G,B,Y;
        COMPUTE_UYVY2YRGB(uyvy, Y, R, G, B);
        bmp_printf(
            fnt | FONT_ALIGN_CENTER,
            xcb, ycb, 
            "#%02x%02x%02x",
            R,G,B
        );
    }
    else if (spotmeter_formula == SPTMTR_F_RGB_PERCENT)
    {
        int uyvy = UYVY_PACK(su,sy,sv,sy);
        int R,G,B,Y;
        COMPUTE_UYVY2YRGB(uyvy, Y, R, G, B);
        bmp_printf(
            fnt | FONT_ALIGN_CENTER,
            xcb, ycb, 
            "%3d%s%3d%s%3d%s",
            R*100/255,"%", G*100/255, "%", B*100/255, "%"
        );
    }
}

#endif

#ifdef FEATURE_GHOST_IMAGE

static MENU_UPDATE_FUNC(transparent_overlay_display)
{
    if (transparent_overlay && (transparent_overlay_offx || transparent_overlay_offy))
        MENU_SET_VALUE(
            "ON, dx=%d, dy=%d", 
            transparent_overlay_offx, 
            transparent_overlay_offy
        );
    transparent_overlay_hidden = 0;
}

static void transparent_overlay_offset(int dx, int dy)
{
    transparent_overlay_offx = COERCE((int)transparent_overlay_offx + dx, -650, 650);
    transparent_overlay_offy = COERCE((int)transparent_overlay_offy + dy, -400, 400);
    transparent_overlay_hidden = 0;
    redraw();
}

static void transparent_overlay_center_or_toggle()
{
    if (transparent_overlay_offx || transparent_overlay_offy) // if off-center, just center it
    {
        transparent_overlay_offset_clear(0, 0);
        transparent_overlay_offset(0, 0);
    }
    else // if centered, hide it or show it back
    {
        transparent_overlay_hidden = !transparent_overlay_hidden;
        redraw();
    }
}

static void transparent_overlay_offset_clear(void* priv, int delta)
{
    transparent_overlay_offx = transparent_overlay_offy = 0;
}

int handle_transparent_overlay(struct event * event)
{
    if (transparent_overlay && event->param == BGMT_LV && PLAY_OR_QR_MODE)
    {
        schedule_transparent_overlay();
        return 0;
    }

    if (!get_global_draw()) return 1;

    if (transparent_overlay && liveview_display_idle() && !gui_menu_shown())
    {
        if (event->param == BGMT_PRESS_UP)
        {
            transparent_overlay_offset(0, -40);
            return 0;
        }
        if (event->param == BGMT_PRESS_DOWN)
        {
            transparent_overlay_offset(0, 40);
            return 0;
        }
        if (event->param == BGMT_PRESS_LEFT)
        {
            transparent_overlay_offset(-40, 0);
            return 0;
        }
        if (event->param == BGMT_PRESS_RIGHT)
        {
            transparent_overlay_offset(40, 0);
            return 0;
        }
        #if defined(BGMT_JOY_CENTER)
        if (event->param == BGMT_JOY_CENTER)
        #else
        if (event->param == BGMT_PRESS_SET)
        #endif
        {
            transparent_overlay_center_or_toggle();
            return 0;
        }
    }
    return 1;
}
#endif

static CONFIG_INT("electronic.level", electronic_level, 0);

#ifdef CONFIG_5D4

extern volatile int lv_5d4;

static int
gd5d4_live_gnd_other_overlay_active(void)
{
    int active = focus_peaking ? 1 : 0;

#ifdef FEATURE_ZEBRA
    active |= zebra_draw ? 1 : 0;
#endif

#ifdef FEATURE_HISTOGRAM
    active |= hist_draw ? 1 : 0;
#endif

#ifdef FEATURE_WAVEFORM
    active |= waveform_draw ? 1 : 0;
#endif

    return active;
}


/*
 * MASK01-B deliberately starts standalone.
 *
 * Later candidates may allow composition with Zebra/Graphs,
 * but the first hardware test isolates lifecycle and layer1
 * ownership from every existing overlay renderer.
 */
static int
gd5d4_live_gnd_scope(void)
{
    return
        live_gnd_enabled &&
        !gd5d4_live_gnd_other_overlay_active();
}


static int
gd5d4_live_gnd_available(void)
{
    return
        lv_5d4 &&
        (global_draw & 1) &&
        !gd5d4_live_gnd_other_overlay_active();
}


static MENU_UPDATE_FUNC(live_gnd_display)
{
    if (!lv_5d4)
    {
        MENU_SET_WARNING(
            MENU_WARN_NOT_WORKING,
            "Live View only"
        );
    }
    else if (!(global_draw & 1))
    {
        MENU_SET_WARNING(
            MENU_WARN_NOT_WORKING,
            "Global Draw required"
        );
    }
    else if (gd5d4_live_gnd_other_overlay_active())
    {
        MENU_SET_WARNING(
            MENU_WARN_NOT_WORKING,
            "Disable other overlays"
        );
    }
}


static MENU_SELECT_FUNC(live_gnd_toggle)
{
    /*
     * Always allow OFF, even if LiveView or Global Draw disappeared
     * after Live GND had already been enabled.
     */
    if (
        !live_gnd_enabled &&
        !gd5d4_live_gnd_available()
    )
        return;

    menu_numeric_toggle(
        priv,
        delta,
        0,
        1
    );
}


static MENU_SELECT_FUNC(live_gnd_transition_toggle)
{
    if (!gd5d4_live_gnd_available())
        return;

    menu_numeric_toggle(
        priv,
        delta,
        0,
        1
    );
}


static struct menu_entry live_gnd_menus[] =
{
    {
        .name = "Live GND",
        .priv = &live_gnd_enabled,
        .select = live_gnd_toggle,
        .update = live_gnd_display,
        .max = 1,
        .icon_type = IT_BOOL,
        .help =
            "Graduated ND composition guide in LiveView.",
        .help2 =
            "MASK01: overlay only; exposure and capture are unchanged.",
        .submenu_width = 650,
        .children = (struct menu_entry[])
        {
            {
                .name = "Transition",
                .priv = &live_gnd_soft,
                .select = live_gnd_transition_toggle,
                .max = 1,
                .choices = CHOICES(
                    "Hard",
                    "Soft"
                ),
                .icon_type = IT_DICE,
                .help =
                    "Choose a narrow or wide GND transition.",
            },
            MENU_EOL
        },
    },
};

#endif


struct menu_entry zebra_menus[] = {
    #ifdef FEATURE_GLOBAL_DRAW
    {
        .name = "Global Draw",
        .priv       = &global_draw,
        #ifdef FEATURE_OVERLAYS_IN_PLAYBACK_MODE
        .max = 3,
        #else
        .max = 1,
        #endif
        .select_Q   = toggle_disp_mode_menu,
        .update    = global_draw_display,
        .icon_type = IT_DICE_OFF,
        .choices = (const char *[]) {"OFF", "LiveView", "QuickReview", "ON, all modes"},
        .help = "Enable/disable ML overlay graphics (zebra, cropmarks...)",
        //.essential = FOR_LIVEVIEW,
    },
    #endif
    #ifdef FEATURE_ZEBRA
    {
        .name = "Zebras",
        .priv       = &zebra_draw,
        .update     = zebra_draw_display,
        .max = 1,
        .help = "Zebra stripes: show overexposed or underexposed areas.",
#ifdef CONFIG_5D4
        /*
         * GD-D6-ZEBRA25E-5D4-DEPENDENCY
         *
         * The 5D4 dedicated XIMR layer1 Zebra backend is valid in
         * LiveView with Canon overlays still active.
         *
         * Legacy DEP_GLOBAL_DRAW relies on get_global_draw(), whose
         * lv_disp_mode rule describes the old indexed-overlay path
         * and therefore falsely marks Zebra unavailable on 5D4.
         *
         * Keep exposure-simulation dependency. Runtime publication
         * still independently requires Global Draw LiveView enabled.
         */
        .depends_on = DEP_EXPSIM,
#else
        .depends_on = DEP_GLOBAL_DRAW | DEP_EXPSIM,
#endif
        .children =  (struct menu_entry[]) {
            {
                .name = "Color Space",
                .priv = &zebra_colorspace, 
                #ifdef FEATURE_ZEBRA_FAST
                .max = 2,
                #else
                .max = 1,
                #endif
                .choices = (const char *[]) {"Luma", "RGB", "Luma Fast"},
                .icon_type = IT_DICE,
                .update = zebra_param_not_used_for_raw,
                .help = "Luma: red/blue. RGB: show color of the clipped channel(s).",
            },
            {
                .name = "Underexposure",
                .priv = &zebra_level_lo,
#ifdef CONFIG_5D4
                .select = gd5d4_zebra_level_select,
#endif
                .min = 0,
                .max = 20,
                .icon_type = IT_PERCENT_OFF,
                .update = zebra_level_display,
                .help = "Underexposure threshold.",
            },
            {
                .name = "Overexposure",
                .priv = &zebra_level_hi,
#ifdef CONFIG_5D4
                .select = gd5d4_zebra_level_select,
#endif
                .min = 70,
                .max = 101,
                .icon_type = IT_PERCENT_OFF,
                .update = zebra_level_display,
                .help = "Overexposure threshold.",
            },
            #ifdef CONFIG_MOVIE
            {
                .name = "When recording", 
                .priv = &zebra_rec,
                .max = 1,
                .choices = (const char *[]) {"Hide", "Show"},
                .help = "You can hide zebras when recording.",
            },
            #endif
            #ifdef FEATURE_RAW_ZEBRAS
            {
                .name = "Use RAW zebras",
                .priv = &raw_zebra_enable,
                .max = 2,
                .update = raw_zebra_update,
                .choices = (const char *[]) {"OFF", "Always", "Photo only"},
                .help = "Use RAW zebras if possible.",
            },
            {
                .name = "Raw zebra underexposure",
                .priv = &zebra_raw_underexposure,
                .max = 5,
                .choices = (const char *[]) {"OFF", "0 EV", "1 EV", "2 EV", "3 EV", "4 EV"},
                .help = "RAW zebra underexposure threshold",
                .help2 = "(in EVs above the noise floor)"
            },
            #endif
            MENU_EOL
        },
    },
    #endif

    #ifdef FEATURE_FOCUS_PEAK_DISP_FILTER
        #ifndef FEATURE_FOCUS_PEAK
        #error This requires FEATURE_FOCUS_PEAK.
        #endif
    #endif

    #if defined(FEATURE_FOCUS_PEAK) || defined(CONFIG_5D4)
    {
        .name = "Focus Peak",
        .priv           = &focus_peaking,
        .update         = focus_peaking_display,
        .max = 1,
        .help = "Show which parts of the image are in focus.",
        .submenu_width = 650,
#ifdef CONFIG_5D4
        .works_best_in = DEP_LIVEVIEW,
#else
        .depends_on = DEP_GLOBAL_DRAW,
#endif
        .children =  (struct menu_entry[]) {
            {
                .name = "Filter bias", 
                .priv = &focus_peaking_filter_edges,
                .max = 2,
                .choices = (const char *[]) {"Strong edges", "Balanced", "Fine details"},
                .help  = "Fine-tune the focus detection algorithm:",
                .help2 = "Strong edges: looks for edges, works best in low light.\n"
                         "Balanced: tries to cover both strong edges and fine details.\n"
                         "Fine details: looks for microcontrast. Needs lots of light.\n",
                .icon_type = IT_DICE
            },
            /*
            {
                .name = "Method",
                .priv = &focus_peaking_method, 
                .max = 1,
                .choices = (const char *[]) {"1st deriv.", "2nd deriv.", "Nyquist H"},
                .help = "Contrast detection method. 2: more accurate, 1: less noisy.",
            },*/
            #ifdef FEATURE_FOCUS_PEAK_DISP_FILTER
                #ifndef CONFIG_DISPLAY_FILTERS
                #error This requires CONFIG_DISPLAY_FILTERS.
                #endif
            {
                .name = "Display type",
                .priv = &focus_peaking_disp, 
                .max = 4,
                .choices = (const char *[]) {"Blinking dots", "Fine dots", "Alpha blend", "Sharpness", "Raw"},
                .help = "How to display peaking. Alpha looks nicer, but image lags.",
            },
            #endif
            {
                .name = "Threshold", 
                .priv = &focus_peaking_pthr,
                .select = focus_peaking_adjust_thr,
                .max    = 50,
                .icon_type = IT_PERCENT_LOG,
                .unit = UNIT_PERCENT_x10,
                .help = "How many pixels are considered in focus (percentage).",
            },
            {
                .name = "Color", 
                .priv = &focus_peaking_color,
                .max = 7,
                .choices = (const char *[]) {"Red", "Green", "Blue", "Cyan", "Magenta", "Yellow", "Global Focus", "Local Focus"},
                .help = "Focus peaking color (fixed or color coding).",
                .icon_type = IT_DICE,
            },
#ifndef CONFIG_5D4
            {
                .name = "Grayscale image", 
                .priv = &focus_peaking_grayscale,
                .max = 1,
                .help = "Display LiveView image in grayscale.",
            },
#endif
            MENU_EOL
        },
    },
    #endif
    #ifdef FEATURE_MAGIC_ZOOM
    {
        .name = "Magic Zoom",
        .priv = &zoom_overlay_enabled,
        .update = zoom_overlay_display,
        .min = 0,
        .max = 1,
        .help = "Zoom box for checking focus. Can be used while recording.",
        .submenu_width = 650,
        .depends_on = DEP_GLOBAL_DRAW | DEP_LIVEVIEW,
        .children =  (struct menu_entry[]) {
            {
                .name = "Trigger mode",
                .priv = &zoom_overlay_trigger_mode, 
                .min = 1,
                .max = 4,
                #ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
                .choices = (const char *[]) {"HalfShutter", "Focus Ring", "FocusR+HalfS", "Always On"},
                .help = "Trigger Magic Zoom by focus ring or half-shutter.",
                #else
                .choices = (const char *[]) {"Zoom.REC", "Focus+ZREC", "ZoomIn (+)", "Always On"},
                .help = "Zoom when recording / trigger from focus ring / Zoom button",
                #endif
            },
            {
                .name = "Size", 
                .priv = &zoom_overlay_size,
                #ifdef FEATURE_MAGIC_ZOOM_FULL_SCREEN // most new cameras can do fullscreen :)
                .max = 3,
                .help = "Size of zoom box (small / medium / large / full screen).",
                #else // old cameras - simple zoom box
                .max = 2,
                .help = "Size of zoom box (small / medium / large).",
                #endif
                .choices = (const char *[]) {"Small", "Medium", "Large", "FullScreen"},
                .icon_type = IT_SIZE,
            },
            {
                .name = "Position", 
                .priv = &zoom_overlay_pos,
                .max = 4,
                .choices = (const char *[]) {"Focus box", "Top-Left", "Top-Right", "Bottom-Right", "Bottom-Left"},
                .icon_type = IT_DICE,
                .help = "Position of zoom box (fixed or linked to focus box).",
            },
            {
                .name = "Magnification", 
                .priv = &zoom_overlay_x,
                .max = 2,
                .choices = (const char *[]) {"1:1", "2:1", "3:1", "4:1"},
                .icon_type = IT_SIZE,
                .help = "1:1 displays recorded pixels, 2:1 displays them doubled.",
            },
            #ifdef CONFIG_LV_FOCUS_INFO
            {
                .name = "Focus confirm", 
                .priv = &zoom_overlay_split,
                .max = 2,
                .choices = (const char *[]) {"Green Bars", "SplitScreen", "SS ZeroCross"},
                .icon_type = IT_DICE,
                .help = "How to show focus confirmation (green bars / split screen).",
            },
            #endif
            /*{
                .name = "Look-up Table", 
                .priv = &zoom_overlay_lut,
                .max = 1,
                .choices = (const char *[]) {"OFF", "CineStyle"},
                .help = "LUT for increasing contrast in the zoom box.",
            },*/
            MENU_EOL
        },
    },
    #endif
    #ifdef FEATURE_CROPMARKS
    MENU_PLACEHOLDER("Cropmarks"),
    #endif
    #ifdef FEATURE_GHOST_IMAGE
        #ifndef FEATURE_CROPMARKS
        #error This requires FEATURE_CROPMARKS.
        #endif
    {
        .name = "Ghost image",
        .priv = &transparent_overlay, 
        .update = transparent_overlay_display, 
        .max = 1,
        .help = "Overlay any image in LiveView. In PLAY mode, press LV btn.",
        .depends_on = DEP_GLOBAL_DRAW,
        .works_best_in = DEP_LIVEVIEW, // it will actually go into LV if it's not
        .children =  (struct menu_entry[]) {
            {
                .name = "Auto-update",
                .priv = &transparent_overlay_auto_update, 
                .max = 1,
                .help = "Update the overlay whenever you take a picture.",
            },
            MENU_EOL
        }
    },
    #endif
    #ifdef FEATURE_SPOTMETER
    {
        .name = "Spotmeter",
        .priv           = &spotmeter_draw,
        .max = 1,
        .update        = spotmeter_menu_display,
        .help = "Exposure aid: display brightness from a small spot.",
        .depends_on = DEP_GLOBAL_DRAW | DEP_EXPSIM,
        .children =  (struct menu_entry[]) {
            {
                .name = "Spotmeter Unit",
                .priv = &spotmeter_formula, 
                #ifdef FEATURE_RAW_SPOTMETER
                .max = 4,
                #else
                .max = 3,
                #endif
                .choices = (const char *[]) {"Percent", "0..255", "RGB (HTML)", "RAW (EV)", "RGB (Percent)"},
                .icon_type = IT_DICE,
                .help = "Measurement unit for brightness level(s).",
                .help2 =
                    "Percentage of overall brightness level.\n"
                    "8 bit RGB level.\n"
                    "HTML like color codes.\n"
                    "Negative value from clipping, in EV (RAW).\n"
                    "RGB color in Percentage.\n"
            },
            {
                .name = "Spot Position",
                .priv = &spotmeter_position, 
                .max = 1,
                .choices = (const char *[]) {"Center", "Focus box"},
                .icon_type = IT_DICE,
                .help = "Spotmeter position: center or linked to focus box.",
            },
            MENU_EOL
        }
    },
    #endif
    #ifdef FEATURE_FALSE_COLOR
    {
        .name = "False color",
        .priv       = &falsecolor_draw,
        .update     = falsecolor_display,
        .max = 1,
        .submenu_width = 700,
        .submenu_height = 160,
        .help = "Exposure aid: each brightness level is color-coded.",
        .depends_on = DEP_GLOBAL_DRAW | DEP_EXPSIM,
        .children =  (struct menu_entry[]) {
            {
                .name = "Palette      ",
                .priv = &falsecolor_palette,
                .max = 5,
                .icon_type = IT_DICE,
                .choices = CHOICES("Marshall", "SmallHD", "50-55%", "67-72%", "Banding detection", "GreenScreen"),
                .update = falsecolor_display_palette,
                .help = "False color palettes for exposure, banding, green screen...",
            },
            MENU_EOL
        }
    },
    #endif
    #ifdef FEATURE_HISTOGRAM
    {
        .name = "Histogram",
        .priv       = &hist_draw,
        .max = 1,
        .update = hist_print,
        .help = "Exposure aid: shows the distribution of brightness levels.",
        .depends_on = DEP_GLOBAL_DRAW | DEP_EXPSIM,
        .submenu_width = 700,
        .children =  (struct menu_entry[]) {
            {
                .name = "Histogram type",
                .priv = &hist_type,
                #ifdef FEATURE_RAW_HISTOGRAM
                .update = raw_histo_update,
                #endif
                #ifdef FEATURE_RAW_HISTOGRAM
                .max = 3,
                #else
                .max = 1,
                #endif
                .choices = (const char *[]) {
                    "YUV-based, Luma",
                    "YUV-based, RGB",
                    "RAW-based (RGB)",
                    "RAW HistoBar (MAX)",
                },
                .icon_type = IT_DICE,
                .help  = "Choose between YUV-based (JPG) or RAW-based histogram.",
                .help2 = "If RAW data is not available, it will fall back to YUV-based.",
            },
            #ifdef FEATURE_RAW_HISTOGRAM
            {
                .name = "RAW EV indicator",
                .priv = &hist_meter,
                .max = 2,
                .choices = CHOICES("OFF", "Dynamic Range", "ETTR hint"),
                .help = "Choose an EV image indicator to display on the histogram.",
                .help2 = 
                    " \n"
                    "Display the dynamic range at current ISO, from noise stdev.\n"
                    "Show how many stops you can push the exposure to the right.\n"
            },
            #endif
            {
                .name = "Scaling",
                .priv = &hist_log, 
                .max = 1,
                .choices = (const char *[]) {"Linear", "Log"},
                .help = "Linear or logarithmic histogram.",
                .icon_type = IT_DICE,
            },
            {
                .name = "Clip warning",
                .priv = &hist_warn, 
                .max = 1,
                .help = "Display warning dots when one color channel is clipped.",
                .help2 = "Numbers represent the percentage of pixels clipped.",
            },
            MENU_EOL
        },
    },
    #endif
    #ifdef FEATURE_WAVEFORM
    {
        .name = "Waveform",
        .priv       = &waveform_draw,
        .update = waveform_print,
        .max = 1,
        .help = "Exposure aid: useful for checking overall brightness.",
        .depends_on = DEP_GLOBAL_DRAW | DEP_EXPSIM,
        .children =  (struct menu_entry[]) {
            {
                .name = "Waveform Size",
                .priv = &waveform_size, 
                .max = 2,
                .choices = (const char *[]) {"Small", "Large", "FullScreen"},
                .icon_type = IT_SIZE,
                .help = "Waveform size: Small / Large / FullScreen.",
            },
            MENU_EOL
        },
        //.essential = FOR_LIVEVIEW | FOR_PLAYBACK,
    },
    #endif
    MENU_PLACEHOLDER("Vectorscope"),
    #ifdef FEATURE_LEVEL_INDICATOR
    {
        .name = "Level Indicator", 
        .priv = &electronic_level, 
        .max  = 1, 
        .help = "Electronic level indicator in 0.5 degree steps.",
        .depends_on = DEP_GLOBAL_DRAW,
    },
    #endif
};

#ifdef CONFIG_5D4
static MENU_SELECT_FUNC(gd5d4_g12c_arm);
static MENU_SELECT_FUNC(gd5d4_g12c_save);
#endif
static struct menu_entry livev_dbg_menus[] = {
#if 0 /* FOCUS01: manual timing controls disabled; records preserved in GRAPHS workcards. */
    { .name = "Overlay timing: arm", .select = gd5d4_g12c_arm,
      .help = "Record overlay phases in RAM." },
    { .name = "Overlay timing: save", .select = gd5d4_g12c_save,
      .help = "Save overlay timing log." },
#endif
    #ifdef FEATURE_SHOW_OVERLAY_FPS
    {
        .name = "Show Overlay FPS",
        .priv = &show_lv_fps, 
        .max = 1,
        .help = "Show the frame rate of overlay loop (zebras, peaking...)"
    },
    #endif
};

#ifdef FEATURE_LV_DISPLAY_PRESETS
struct menu_entry livev_cfg_menus[] = {
    {
        .name = "LV Display Presets",
        .priv       = &disp_profiles_0,
        .max        = 3,
        .choices    = (const char *[]) {"OFF (1)", "2", "3", "4"},
        .icon_type  = IT_DICE_OFF,
        .help = "Num. of LV display presets. Switch with " INFO_BTN_NAME " or from LiveV.",
        .depends_on = DEP_LIVEVIEW,
    },
};
#endif

/*
void copy_zebras_from_mirror()
{
    uint32_t* B = (uint32_t*)bmp_vram();
    uint32_t* M = (uint32_t*)get_bvram_mirror();
    ASSERT(B);
    ASSERT(M);
    get_yuv422_vram();
    for (int i = os.y0; i < os.y_max; i++)
    {
        for (int j = os.x0; j < os.x_max; j+=4)
        {
            uint32_t p = B[BM(j,i)/4];
            uint32_t m = M[BM(j,i)/4];
            if (p != 0) continue;
            B[BM(j,i)/4] = m & ~0x80808080;
        }
    }
}

void clear_zebras_from_mirror()
{
    uint8_t* M = (uint8_t*)get_bvram_mirror();
    get_yuv422_vram();
    for (int i = os.y0; i < os.y_max; i++)
    {
        for (int j = os.x0; j < os.x_max; j++)
        {
            uint8_t m = M[BM(j,i)];
            if (m & 0x80) continue;
            M[BM(j,i)] = 0;
        }
    }
}
*/

#ifdef FEATURE_OVERLAYS_IN_PLAYBACK_MODE
static void trigger_zebras_for_qr()
{
    fake_simple_button(MLEV_TRIGGER_ZEBRAS_FOR_PLAYBACK);
}
#endif

PROP_HANDLER(PROP_GUI_STATE)
{
    bmp_draw_request_stop(); // abort drawing any slow cropmarks

    lv_paused = 0;
    
#ifdef FEATURE_OVERLAYS_IN_PLAYBACK_MODE
    if (ZEBRAS_IN_QUICKREVIEW && buf[0] == GUISTATE_QR)
        trigger_zebras_for_qr();
#endif

#ifdef FEATURE_GHOST_IMAGE
    if (transparent_overlay && transparent_overlay_auto_update && buf[0] == GUISTATE_QR)
    {
        fake_simple_button(BGMT_LV); // update ghost image
    }
#endif
}

#ifdef FEATURE_MAGIC_ZOOM
static void zoom_overlay_toggle()
{
    zoom_overlay_triggered_by_zoom_btn = !zoom_overlay_triggered_by_zoom_btn;
    if (!zoom_overlay_triggered_by_zoom_btn)
    {
        zoom_overlay_triggered_by_focus_ring_countdown = 0;
    }
}

int handle_zoom_overlay(struct event * event)
{
    if (gui_menu_shown()) return 1;
    if (!lv) return 1;
    if (!get_global_draw()) return 1;
    #ifdef CONFIG_600D
    if (get_disp_pressed()) return 1;
    #endif

#ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
    if (event->param == BGMT_PRESS_HALFSHUTTER && get_zoom_overlay_trigger_by_halfshutter())
        zoom_overlay_toggle();
    if (is_zoom_overlay_triggered_by_zoom_btn() && !get_zoom_overlay_trigger_by_halfshutter())
        zoom_overlay_toggle();
#else

    // zoom in when recording => enable Magic Zoom 
    if (get_zoom_overlay_trigger_mode() && RECORDING_H264_STARTED && MVR_FRAME_NUMBER > 10 && event->param ==
        #if defined(CONFIG_5D3) || defined(CONFIG_6D)
        BGMT_PRESS_ZOOM_IN
        #else
        BGMT_UNPRESS_ZOOM_IN
        #endif
    )
    {
        zoom_overlay_toggle();
        return 0;
    }

    // if magic zoom is enabled, Zoom In should always disable it 
    if (is_zoom_overlay_triggered_by_zoom_btn() && event->param == BGMT_PRESS_ZOOM_IN)
    {
        zoom_overlay_toggle();
        return 0;
    }
    
    if (get_zoom_overlay_trigger_mode() && lv_dispsize == 1 && event->param == BGMT_PRESS_ZOOM_IN)
    {
        #ifdef FEATURE_LCD_SENSOR_SHORTCUTS
        int lcd_sensor_trigger = (get_lcd_sensor_shortcuts() && display_sensor && DISPLAY_SENSOR_POWERED);
        #else
        int lcd_sensor_trigger = 0;
        #endif
        // magic zoom toggled by sensor+zoom in (modes Zr and Zr+F)
        if (get_zoom_overlay_trigger_mode() < 3 && lcd_sensor_trigger)
        {
            zoom_overlay_toggle();
            return 0;
        }
        // (*): magic zoom toggled by zoom in, normal zoom by sensor+zoom in
        else if (get_zoom_overlay_trigger_mode() == MZ_TAKEOVER_ZOOM_IN_BTN && !get_halfshutter_pressed() && !lcd_sensor_trigger)
        {
            zoom_overlay_toggle();
            return 0;
        }
    }
#endif

    return 1;
}

void zoom_overlay_disable()
{
    zoom_overlay_triggered_by_zoom_btn = 0;
    zoom_overlay_triggered_by_focus_ring_countdown = 0;
}

void zoom_overlay_set_countdown(int x)
{
    zoom_overlay_triggered_by_focus_ring_countdown = x;
}

void digic_zoom_overlay_step(int force_off)
{
#ifdef FEATURE_MAGIC_ZOOM_FULL_SCREEN
    #ifndef CONFIG_CAN_REDIRECT_DISPLAY_BUFFER_EASILY
    #error This requires CONFIG_CAN_REDIRECT_DISPLAY_BUFFER_EASILY.
    #endif
    static int prev = 0;
    if (digic_zoom_overlay_enabled() && !force_off)
    {
        if (!prev) // first iteration after trigger
        {
            redraw();
        }
        else
        {
            // center of AF frame
            int aff_x0_lv, aff_y0_lv; 
            get_afframe_pos(720, 480, &aff_x0_lv, &aff_y0_lv); // Get the center of the AF frame in normalized coordinates

            // Translate it into LV coord space
            aff_x0_lv = N2LV_X(aff_x0_lv);
            aff_y0_lv = N2LV_Y(aff_y0_lv);

            // Translate it into HD coord space
            int aff_x0_hd = LV2HD_X(aff_x0_lv);
            int aff_y0_hd = LV2HD_Y(aff_y0_lv);
            
            // Find the top-left corner point in HD space
            int corner_x0 = COERCE(aff_x0_hd - vram_lv.width/2, 0, vram_hd.width - vram_lv.width);
            int corner_y0 = COERCE(aff_y0_hd - vram_lv.height/2, 0, vram_hd.height - vram_lv.height);

            // Compute offset for HD buffer
            int offset = corner_x0 * 2 + corner_y0 * vram_hd.pitch;

            // Redirect the display buffer to show the magnified area
            YUV422_LV_BUFFER_DISPLAY_ADDR = prev + offset;
            
            // and make sure the pitch is right
            EngDrvOut(0xc0f140e8, vram_hd.pitch - vram_lv.pitch);
        }
        
        prev = YUV422_HD_BUFFER_DMA_ADDR;
    }
    else
    {
        if (prev) 
        {
            EngDrvOut(0xc0f140e8, 0);
        }
        prev = 0;
    }
#endif
}

/**
 * Draw Magic Zoom overlay
 */
static void draw_zoom_overlay(int dirty)
{   
    if (zoom_overlay_size == 3) return; // fullscreen zoom done via digic
    
    //~ if (vram_width > 720) return;
    if (!lv) return;
    if (!get_global_draw()) return;
    //~ if (gui_menu_shown()) return;
    if (!bmp_is_on()) return;
    if (lv_dispsize != 1) return;
    //~ if (get_halfshutter_pressed() && clearscreen != 2) return;
    if (RECORDING_H264_STARTING) return;
    
    #ifndef CONFIG_LV_FOCUS_INFO
    zoom_overlay_split = 0; // 50D doesn't report focus
    #endif
    
    struct vram_info *  lv = get_yuv422_vram();
    struct vram_info *  hd = get_yuv422_hd_vram();

    if( !lv->vram ) return;
    if( !hd->vram ) return;
    if( !bmp_vram()) return;

    uint16_t*       lvr = (uint16_t*) lv->vram;
    uint16_t*       hdr = (uint16_t*) hd->vram;

    // select buffer where MZ should be written (camera-specific, guesswork)
    #if defined(CONFIG_5D2) || defined(CONFIG_EOSM) || defined(CONFIG_50D)
    // FIXME: this method uses busy waiting, which causes high CPU usage and overheating when using Magic Zoom
    void busy_vsync(int hd, int timeout_ms)
    {
        int timeout_us = timeout_ms * 1000;
        void* old = (void*)shamem_read(hd ? REG_EDMAC_WRITE_HD_ADDR : REG_EDMAC_WRITE_LV_ADDR);
        int t0 = GET_DIGIC_TIMER();
        while(1)
        {
            int t1 = GET_DIGIC_TIMER();
            int dt = MOD(t1 - t0, 1048576);
            void* new = (void*)shamem_read(hd ? REG_EDMAC_WRITE_HD_ADDR : REG_EDMAC_WRITE_LV_ADDR);
            if (old != new) break;
            if (dt > timeout_us)
                return;
            for (int i = 0; i < 100; i++) asm("nop"); // don't stress the digic too much
        }
    }
    lvr = (uint16_t*) shamem_read(REG_EDMAC_WRITE_LV_ADDR);
    busy_vsync(0, 20);
    #endif

    #if defined(CONFIG_DIGIC_V) && ! defined(CONFIG_EOSM)
    lvr = CACHEABLE(YUV422_LV_BUFFER_DISPLAY_ADDR);
    if (
        lvr != CACHEABLE(YUV422_LV_BUFFER_1) && 
        lvr != CACHEABLE(YUV422_LV_BUFFER_2) && 
        lvr != CACHEABLE(YUV422_LV_BUFFER_3) &&
        #ifdef YUV422_LV_BUFFER_4
        lvr != CACHEABLE(YUV422_LV_BUFFER_4) &&
        #endif
       1)
    {
        /* refuse to draw on invalid buffer addresses */
        return;
    }
    #endif
    
    if (!lvr) return;
    
    // center of AF frame
    int aff_x0_lv, aff_y0_lv; 
    get_afframe_pos(720, 480, &aff_x0_lv, &aff_y0_lv); // Get the center of the AF frame in normalized coordinates

    // Translate it into LV coord space
    aff_x0_lv = N2LV_X(aff_x0_lv);
    aff_y0_lv = N2LV_Y(aff_y0_lv);

    // Translate it into HD coord space
    int aff_x0_hd = LV2HD_X(aff_x0_lv);
    int aff_y0_hd = LV2HD_Y(aff_y0_lv);
    
    int W = 0, H = 0;
    
    switch(zoom_overlay_size)
    {
        case 0:
            W = os.x_ex / 5;
            H = os.y_ex / 4;
            break;
        case 1:
            W = os.x_ex / 3;
            H = os.y_ex * 2/5;
            break;
        case 2:
            W = os.x_ex/2;
            H = os.y_ex/2;
            break;
        case 3:
            W = os.x_ex;
            H = os.y_ex;
            break;
    }

    /* (W<<1) should be 64-bit aligned for memset64 */
    W &= ~3;

    // Magnification factor
    int X = zoom_overlay_x + 1;

    // Center of Magic Zoom box in the LV coordinate space
    int zb_x0_lv, zb_y0_lv; 

    switch(zoom_overlay_pos)
    {
        case 0: // AFF
            zb_x0_lv = aff_x0_lv;
            zb_y0_lv = aff_y0_lv;
            break;
        case 1: // NW
            zb_x0_lv = W/2 + 50;
            zb_y0_lv = H/2 + 50;
            break;
        case 2: // NE
            zb_x0_lv = BM2LV_X(os.x_max) - W/2 - 50;
            zb_y0_lv = H/2 + 50;
            break;
        case 3: // SE
            zb_x0_lv = BM2LV_X(os.x_max) - W/2 - 50;
            zb_y0_lv = BM2LV_Y(os.y_max) - H/2 - 50;
            break;
        case 4: // SV
            zb_x0_lv = W/2 + 50;
            zb_y0_lv = BM2LV_Y(os.y_max) - H/2 - 50;
            break;
        default:
            return;
    }
    //~ bmp_printf(FONT_LARGE, 50, 50, "%d,%d %d,%d", W, H, aff_x0_lv);

    if (zoom_overlay_pos)
    {
        int w = W * lv->width / hd->width;
        int h = H * lv->width / hd->width;

        #ifdef CONFIG_1100D
        h /= 2; // LCD half-height fix
        #endif
        w /= X;
        h /= X;
        w &= ~3;    /* (w<<1) should be 64-bit aligned for memset64 */
        const int val_in_coerce_w = aff_x0_lv - (w>>1);
        const int coerce_w = COERCE(val_in_coerce_w, 0, 720-w) & ~1;    /* should be 32-bit (2px) aligned for memset64 */
        const int val_in_coerce_h1 = aff_y0_lv - (h>>1);
        const int val_in_coerce_h2 = aff_y0_lv + (h>>1);

        memset64(lvr + coerce_w + COERCE(val_in_coerce_h1 - 2, 0, lv->height) * lv->width, MZ_BLACK, w<<1);
        memset64(lvr + coerce_w + COERCE(val_in_coerce_h1 - 1, 0, lv->height) * lv->width, MZ_WHITE, w<<1);
        memset64(lvr + coerce_w + COERCE(val_in_coerce_h2 + 1, 0, lv->height) * lv->width, MZ_WHITE, w<<1);
        memset64(lvr + coerce_w + COERCE(val_in_coerce_h2 + 2, 0, lv->height) * lv->width, MZ_BLACK, w<<1);
    }

    //~ draw_circle(x0,y0,45,COLOR_WHITE);
    int y;
    int x0c = COERCE(zb_x0_lv - (W>>1), 0, lv->width-W) & ~1;   /* should be 32-bit (2px) aligned for memset64 */
    int y0c = COERCE(zb_y0_lv - (H>>1), 0, lv->height-H);

    extern int focus_value;
    extern int focus_min_value;
    //~ bmp_printf(FONT_MED, 300, 100, "%d %d ", focus_value, focus_min_value);
    int rawoff = COERCE(80 - focus_value, 0, 100) >> 2;
    if (focus_min_value > 60) rawoff = 1; // out of focus?
    
    // reverse the sign of split when perfect focus is achieved
    static int rev = 0;
    static int poff = 0;
    if (rawoff != 0 && poff == 0) rev = !rev;
    poff = rawoff;
    if (zoom_overlay_split == 1 /* non zerocross */) rev = 0;

    uint16_t* d = lvr + x0c + (y0c + 2) * lv->width;
    uint16_t* s = hdr + (aff_y0_hd - (H/2/X)) * hd->width + (aff_x0_hd - (W/2/X));
    for (y = 2; y < H-2; y++)
    {
        int off = zoom_overlay_split ? (y < H/2 ? rawoff : -rawoff) : 0;
        if (rev) off = -off;
        #ifdef CONFIG_1100D
        if(y%2 == 0) // The 1100D has half-height LCD res so we line-skip one from the sensor
        #endif
        {
            yuvcpy_main((uint32_t*)d, (uint32_t*)(s + off), W, X);
            d += lv->width;
        }
        if (y%X==0) s += hd->width;
    }

    #ifdef CONFIG_1100D
    H /= 2; //LCD res fix (half height)
    #endif

    memset64(lvr + x0c + COERCE(0   + y0c, 0, 720) * lv->width, rawoff ? MZ_BLACK : MZ_GREEN, W<<1);
    memset64(lvr + x0c + COERCE(1   + y0c, 0, 720) * lv->width, rawoff ? MZ_WHITE : MZ_GREEN, W<<1);
    if (!rawoff) {
        memset64(lvr + x0c + COERCE(-2  + y0c, 0, 720) * lv->width, MZ_GREEN, W<<1);
        memset64(lvr + x0c + COERCE(-1  + y0c, 0, 720) * lv->width, MZ_GREEN, W<<1);
        memset64(lvr + x0c + COERCE(H   + y0c, 0, 720) * lv->width, MZ_GREEN, W<<1);
        memset64(lvr + x0c + COERCE(H+1 + y0c, 0, 720) * lv->width, MZ_GREEN, W<<1);
    }
    memset64(lvr + x0c + COERCE(H-2 + y0c, 0, 720) * lv->width, rawoff ? MZ_WHITE : MZ_GREEN, W<<1);
    memset64(lvr + x0c + COERCE(H-1 + y0c, 0, 720) * lv->width, rawoff ? MZ_BLACK : MZ_GREEN, W<<1);
    #ifdef CONFIG_1100D
    H *= 2; // Undo it
    #endif

    if (dirty) bmp_fill(0, LV2BM_X(x0c), LV2BM_Y(y0c), LV2BM_DX(W), LV2BM_DY(H));
    //~ bmp_fill(rawoff ? COLOR_BLACK : COLOR_GREEN1, x0c, y0c, W, 1);
    //~ bmp_fill(rawoff ? COLOR_WHITE : COLOR_GREEN2, x0c+1, y0c, W, 1);
    //~ bmp_fill(rawoff ? COLOR_WHITE : COLOR_GREEN2, x0c, y0c + H - 1, W, 1);
    //~ bmp_fill(rawoff ? COLOR_BLACK : COLOR_GREEN1, x0c, y0c + H, W, 1);
}
#endif // FEATURE_MAGIC_ZOOM

int liveview_display_idle()
{
// Common conditions required across all generations
    if( !DISPLAY_IS_ON
        || !LV_NON_PAUSED
        || !job_state_ready_to_take_pic()
        || menu_active_and_not_hidden()
        || mirror_down
        || gui_state != GUISTATE_IDLE
        || CURRENT_GUI_MODE > 3
        #ifdef CURRENT_GUI_MODE_2
        || CURRENT_GUI_MODE_2 > 3
        #endif
        )
        return 0;

#ifdef CONFIG_DIGIC_678X
/* For Digic 6 and up. Check if LiveViewApp dialog pointer is not null.
 * This is true only in LV.
 * Maybe this can be backported to below Digic 6 - needs research. */
    extern struct dialog* LiveViewApp_dialog;
    return (int)LiveViewApp_dialog;
#else
/* Original checks for Digic 5 and below. Check gui_task_list (one way linked
 * list of dialogs in z-order) to see if top dialog is one we expect in LV.
 *
 * Old method falls apart for new models, as those seem to split functionality
 * between multiple "apps" (already visible for 5d3/6d cases below)
 * and on D6+ models LvApp is not on list at all.
 *
 * As an ridiculous example, EOS R topmost dialog is one for touchbar input(!)
 */
    struct gui_task * current = gui_task_list.current;
    struct dialog * dialog = current->priv;
    extern thunk LiveViewApp_handler;

    #if defined(CONFIG_5D3)
    extern thunk LiveViewLevelApp_handler;
    #elif defined(CONFIG_DIGIC_V)
    extern thunk LiveViewShutterApp_handler;
    #endif

    #if defined(CONFIG_6D)
    extern thunk LiveViewWifiApp_handler;
    #endif

    #if defined(CONFIG_LVAPP_HACK_RELOC)
    extern uintptr_t new_LiveViewApp_handler;
    #endif

    return (
            // dialog handlers that we consider as "LiveView"
            dialog->handler == (dialog_handler_t) &LiveViewApp_handler
            #if defined(CONFIG_LVAPP_HACK_RELOC)
            || dialog->handler == (dialog_handler_t) new_LiveViewApp_handler
            #endif
            #if defined(CONFIG_5D3)
            || dialog->handler == (dialog_handler_t) &LiveViewLevelApp_handler
            #endif
            #if defined(CONFIG_6D)
            || dialog->handler == (dialog_handler_t) &LiveViewWifiApp_handler
            #endif
            #if defined(CONFIG_DIGIC_V) && !defined(CONFIG_5D3)
            || dialog->handler == (dialog_handler_t) &LiveViewShutterApp_handler
            #endif
        );
#endif
}

// when it's safe to draw zebras and other on-screen stuff
int zebra_should_run()
{
    return liveview_display_idle() && get_global_draw() &&
        !is_zoom_mode_so_no_zebras() &&
        !(clearscreen == 1 && (get_halfshutter_pressed() || dofpreview)) &&
        !WAVEFORM_FULLSCREEN;
}

#ifdef FEATURE_OVERLAYS_IN_PLAYBACK_MODE
static int overlays_playback_running = 0;
static void draw_overlays_playback()
{
    overlays_playback_running = 1;

    if (!PLAY_OR_QR_MODE)
    {
        overlays_playback_running = 0;
        return;
    }

    extern int quick_review_allow_zoom;
    if (quick_review_allow_zoom && image_review_time == 0xff)
    {
        // wait for the camera to switch from QR to PLAY before drawing anything
        while (!PLAY_MODE) msleep(100);
        msleep(500);
    }
    while (!DISPLAY_IS_ON) msleep(100);
    if (!PLAY_OR_QR_MODE)
    {
        overlays_playback_running = 0;
        return;
    }
    if (QR_MODE) msleep(300);

    get_yuv422_vram(); // just to refresh VRAM params

    info_led_on();

    if (PLAY_OR_QR_MODE) EngDrvOut(DIGIC_ZEBRA_REGISTER, 0); // disable Canon highlight warning, looks ugly with both on the screen :)

BMP_LOCK(

    bvram_mirror_clear(); // may be filled with liveview cropmark / masking info, not needed in play mode
    clrscr();

    #ifdef FEATURE_CROPMARKS
    cropmark_redraw();
    #endif

    #ifdef FEATURE_DEFISHING_PREVIEW
    extern int defish_preview;
    if (defish_preview)
    {
        /* to refactor with CBR + separate file */
        extern void defish_draw_play();
        defish_draw_play();
    }
    #endif

    #ifdef FEATURE_SPOTMETER
    if (spotmeter_draw)
        spotmeter_step();
    #endif

    draw_histogram_and_waveform(1);

    #ifdef FEATURE_FALSE_COLOR
    if (falsecolor_draw) 
    {
        draw_false_downsampled();
    }
    else
    #endif
    {
        guess_focus_peaking_threshold();
        draw_zebra_and_focus(1,1);
    }

    bvram_mirror_clear(); // may remain filled with playback zebras 
)

    sync_caches(); // to avoid display artifacts

    info_led_off();
    overlays_playback_running = 0;
}
#endif

#if defined(CONFIG_5D4) && defined(FEATURE_HISTOGRAM) && defined(FEATURE_WAVEFORM)
/*
 * GD-D6-ZEBRA27H-A-COMBINED-GRAPH-CACHE
 *
 * Histogram and Waveform already originate from the same
 * hist_build() image scan upstream.
 *
 * Do that expensive scan exactly once, then snapshot BOTH graph
 * products for the READY-driven compositor.
 */
static void
gd5d4_combined_graph_cache_refresh(void)
{
    if (!hist_draw)
        return;

    if (!waveform_draw || waveform_size > 1)
        return;

    if (hist_type >= 2)
        return;

    /*
     * One YUV scan generates both Histogram and Waveform.
     */
    int r24c_measure =
        gd5d4_r24c_stats.samples < GD5D4_R24C_LIMIT;

    uint64_t r24c_t0 =
        r24c_measure ? get_us_clock() : 0;

    hist_build();

    uint64_t r24c_t1 =
        r24c_measure ? get_us_clock() : 0;

    /*
     * Publish Waveform cache.
     */
    if (waveform && gd5d4_waveform_cache)
    {
        int wf_next =
            (gd5d4_waveform_cache_index == 0) ? 1 : 0;

        memcpy(
            gd5d4_waveform_cache[wf_next],
            waveform,
            sizeof(gd5d4_waveform_cache[wf_next])
        );

        __sync_synchronize();
        gd5d4_waveform_cache_index =
            wf_next;
    }

    /*
     * Reuse the Histogram generated by the SAME hist_build().
     * No second YUV scan.
     */
    uint64_t r24c_t2 =
        r24c_measure ? get_us_clock() : 0;

    gd5d4_histogram_use_current_build = 1;

    gd5d4_histogram_cache_refresh();

    gd5d4_histogram_use_current_build = 0;

    if (r24c_measure)
    {
        uint64_t r24c_t3=get_us_clock();
        gd5d4_r24c_push(
            r24c_t0,r24c_t1,r24c_t2,r24c_t3
        );
    }
}
#endif


int should_draw_bottom_graphs()
{
    if (!lv) return 0;
    if (gui_menu_shown()) return 0;
    int screen_layout = get_screen_layout();
    if (screen_layout == SCREENLAYOUT_4_3 && lv_disp_mode == 0) return 1;
    return 0;
}

void draw_histogram_and_waveform(int allow_play)
{
#ifdef CONFIG_5D4
    /* WAVEFORM03: a single analyzer owns Waveform without Histogram,
     * including the short INFO interval with the backend disabled. */
    if (lv_5d4 && ((waveform_draw && !hist_draw) || gd5d4_g04_combined_scope())) return;

    /*
     * GD-D6-ZEBRA27D-WAVEFORM-LIFECYCLE-GUARD
     *
     * When the dedicated 5D4 layer1 backend is active, it already
     * renders Histogram and Small Waveform.
     *
     * Suppress only this duplicate generic graph draw.
     * Do NOT skip livev_lopriority_task itself (Z27C regression).
     *
     * Large and Fullscreen Waveform intentionally remain on the
     * legacy path for this first lifecycle-safe probe.
     */
    extern volatile int lv_5d4;
    extern volatile int test147_5d4_gdraw_active;

    if (
        lv_5d4 &&
        test147_5d4_gdraw_active &&
        (hist_draw || waveform_draw)
    )
    {
#if defined(FEATURE_ZEBRA) && defined(FEATURE_WAVEFORM)
        /*
         * Z27E:
         * with Zebra + Small Waveform, this low-priority call
         * refreshes only the graph cache.
         *
         * XIMR publication remains owned by the dedicated 5D4
         * READY-driven path.
         */
        if (
            zebra_draw &&
            zebra_colorspace == 0 &&
            !hist_draw &&
            waveform_draw &&
            waveform_size <= 1
        )
        {
            /* WAVEFORM03: refresh is now serialized with RGBA render. */
        }
#endif
        return;
    }
#endif

    if (menu_active_and_not_hidden()) return;
    if (!get_global_draw()) return;

    get_yuv422_vram();

#if defined(FEATURE_HISTOGRAM) || defined(FEATURE_WAVEFORM) || defined(FEATURE_VECTORSCOPE)
    if (0
        || hist_draw
        || waveform_draw
    #if defined(FEATURE_VECTORSCOPE)
        || vectorscope_should_draw()
    #endif
        )
    {
        hist_build(); /* also updates waveform and vectorscope */
    }
#endif
    
    if (menu_active_and_not_hidden()) return; // hack: not to draw histo over menu
    if (!get_global_draw()) return;
    if (!liveview_display_idle() && !(PLAY_OR_QR_MODE && allow_play) && !gui_menu_shown()) return;
    if (is_zoom_mode_so_no_zebras()) return;

#if defined(FEATURE_HISTOGRAM) || defined(FEATURE_WAVEFORM)
    int screen_layout = get_screen_layout();
#endif

#ifdef FEATURE_HISTOGRAM
    if( hist_draw && !WAVEFORM_FULLSCREEN)
    {
        extern int console_visible;
        #ifdef CONFIG_4_3_SCREEN
        if (PLAY_OR_QR_MODE)
            BMP_LOCK( hist_draw_image( os.x0 + 500,  1); )
        else
        #endif
        if (should_draw_bottom_graphs())
            BMP_LOCK( hist_draw_image( os.x0 + 50,  480 - hist_height - 1); )
        else if (console_visible)
            BMP_LOCK( hist_draw_image( os.x_max - HIST_WIDTH - 5, os.y0 + 70); )
        else if (screen_layout == SCREENLAYOUT_3_2)
            BMP_LOCK( hist_draw_image( os.x_max - HIST_WIDTH - 2,  os.y_max - (lv ? os.off_169 + 10 : 0) - hist_height - 1); )
        else
            BMP_LOCK( hist_draw_image( os.x_max - HIST_WIDTH - 5, os.y0 + 100); )
    }
#endif

    if (menu_active_and_not_hidden()) return;
    if (!get_global_draw()) return;
    if (!liveview_display_idle() && !(PLAY_OR_QR_MODE && allow_play) && !gui_menu_shown()) return;
    if (is_zoom_mode_so_no_zebras()) return;
        
#ifdef FEATURE_WAVEFORM
    if (waveform_draw)
    {
        #ifdef CONFIG_4_3_SCREEN
        if (PLAY_OR_QR_MODE && WAVEFORM_FACTOR == 1)
            BMP_LOCK( waveform_draw_image( os.x0 + 100,  1, 54); )
        else
        #endif
        if (should_draw_bottom_graphs() && WAVEFORM_FACTOR == 1)
            BMP_LOCK( waveform_draw_image( os.x0 + 250,  480 - 54, 54); )
        else if (screen_layout == SCREENLAYOUT_3_2 && !WAVEFORM_FULLSCREEN)
        {
            if (WAVEFORM_FACTOR == 1)
                BMP_LOCK( waveform_draw_image( os.x0 + 4, os.y_max - (lv ? os.off_169 : 0) - (gui_menu_shown() ? 25 : 0) - 54, 54); )
            else
                BMP_LOCK( waveform_draw_image( os.x_max - WAVEFORM_WIDTH*WAVEFORM_FACTOR - 4, os.y0 + 100, WAVEFORM_HEIGHT*WAVEFORM_FACTOR ); );
        }
        else
            BMP_LOCK( waveform_draw_image( os.x_max - WAVEFORM_WIDTH*WAVEFORM_FACTOR - (WAVEFORM_FULLSCREEN ? 0 : 4), os.y_max - WAVEFORM_HEIGHT*WAVEFORM_FACTOR - WAVEFORM_OFFSET, WAVEFORM_HEIGHT*WAVEFORM_FACTOR ); )
    }
#endif

#ifdef FEATURE_VECTORSCOPE
    vectorscope_redraw();
#endif
}


static void
clearscreen_task( void* unused )
{
    idle_wakeup_reset_counters(0);

    TASK_LOOP
    {
#ifdef FEATURE_CLEAR_OVERLAYS
clearscreen_loop:
#endif
        msleep(100);

        //~ bmp_printf(FONT_MED, 100, 100, "%d %d %d", idle_countdown_display_dim, idle_countdown_display_off, idle_countdown_globaldraw);
        
        /* blink LED if screen is turned off */
        idle_led_blink_step(k);

        if (!lv && !lv_paused) continue;
        
        #ifdef FEATURE_CLEAR_OVERLAYS
        if (clearscreen == 3)
        {
            if (liveview_display_idle() && !gui_menu_shown())
            {
                bmp_off();
            }
            else
            {
                bmp_on();
            }
        }
        
        if (clearscreen == 4)
        {
            if (RECORDING)
            {
                bmp_off();
            }
            else
            {
                bmp_on();
            }
        }

        // clear overlays on shutter halfpress
        if (clearscreen == 1 && (get_halfshutter_pressed() || dofpreview) && !gui_menu_shown())
        {
            BMP_LOCK( clrscr_mirror(); )
            int i;
            for (i = 0; i < (int)clearscreen_delay/20; i++)
            {
                if (i % 10 == 0 && liveview_display_idle()) BMP_LOCK( update_lens_display(1,1); )
                msleep(20);
                if (!(get_halfshutter_pressed() || dofpreview))
                    goto clearscreen_loop;
            }
            bmp_off();
            while ((get_halfshutter_pressed() || dofpreview)) msleep(100);
            bmp_on();
            #ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
            msleep(100);
            if (get_zoom_overlay_trigger_by_halfshutter()) // this long press should not trigger MZ
                zoom_overlay_toggle();
            #endif
        }
        #endif
        
        #ifdef FEATURE_POWERSAVE_LIVEVIEW
        idle_powersave_step();
        #endif
        
        #ifdef FEATURE_CROPMARKS
        // since this task runs at 10Hz, I prefer cropmark redrawing here
        cropmark_step();
        #endif
    }
}

TASK_CREATE( "cls_task", clearscreen_task, 0, 0x1a, 0x2000 );

//~ CONFIG_INT("disable.redraw", disable_redraw, 0);
CONFIG_INT("display.dont.mirror", display_dont_mirror, 1);

// this should be synchronized with
// * graphics code (like zebra); otherwise zebras will remain frozen on screen
// * gui_main_task (to make sure Canon won't call redraw in parallel => crash)
void _redraw_do()
{
    extern int ml_started;
    if (!ml_started) return;
    if (gui_menu_shown()) { menu_redraw(); return; }

BMP_LOCK (

#ifdef CONFIG_VARIANGLE_DISPLAY
    if (display_dont_mirror && display_dont_mirror_dirty)
    {
        if (lcd_position == 1)
        {
            /* Canon stub, usually available only on cameras with variable displays */
            extern void NormalDisplay();
            NormalDisplay();
        }
        display_dont_mirror_dirty = 0;
    }
#endif

#ifdef CONFIG_DIGIC_678X
/**
 * kitor: On D678 apps handlers that are in our interest either doesn't show up
 * on `gui_task_list` at all, or are buried down on the list (would require
 * list search via gui_task->next to find those that do).
 *
 * However I found out that when all apps of our interest are started, dialog
 * struct pointers are saved to other memory locations, and deleted on app close.
 *
 * We don't mess with any font buffers on D6+, as well as so far any flicker
 * kill feature is not implmented, so I skipped those code paths.
 *
 * TODO: Code should probably be expanded by other apps that we want to mess
 *       with (PlayMain, ShootOlcApp, PlayMovieGuideApp?)
 */
    extern struct dialog* LiveViewApp_dialog;

#ifdef CONFIG_5D4
    /*
     * 5D4 uses different Canon OSD/dialog states while cycling
     * shooting displays with INFO.
     *
     * The generic D678 fallback clrscr() must not clear Canon's
     * active RGBA surface outside LiveView.
     */
    if (lv)
    {
        if (LiveViewApp_dialog)
        {
            dialog_redraw(LiveViewApp_dialog);
        }
        else
        {
            clrscr();
        }
    }
#else
    if (LiveViewApp_dialog)
    {
        dialog_redraw(LiveViewApp_dialog); // try to redraw (this has semaphores for winsys)
    }
    else
    {
        clrscr(); // out of luck, fallback
    }
#endif

#else

    //~ if (disable_redraw) 
    //~ {
        //~ clrscr(); // safest possible redraw method :)
    //~ }
    //~ else
    {
        struct gui_task * current = gui_task_list.current;
        struct dialog * dialog = current->priv;

        if (dialog && streq(dialog->type, "DIALOG")) // if dialog seems valid
        {
            // to redraw, we need access to front buffer
            int front_buffer_disabled = canon_gui_front_buffer_disabled();
            if (front_buffer_disabled)
            {
                /* temporarily enable front buffer to allow the redraw */
                canon_gui_enable_front_buffer(0);
            }
            
            dialog_redraw(dialog); // try to redraw (this has semaphores for winsys)
            
            if (front_buffer_disabled)
            {
                /* disable it back */
                
                #ifdef CONFIG_KILL_FLICKER
                idle_kill_flicker();
                #else
                canon_gui_disable_front_buffer();
                #endif
            }
        }
        else
        {
            clrscr(); // out of luck, fallback
        }
    }
#endif //CONFIG_DIGIC_678X
)

    // ask other stuff to redraw
    afframe_set_dirty();

    #ifdef FEATURE_CROPMARKS
    crop_set_dirty(cropmark_cache_is_valid() ? 2 : 10);
    #endif
    
    menu_set_dirty();
    lens_display_set_dirty();
    zoom_overlay_dirty = 1;
}

void redraw()
{
    fake_simple_button(MLEV_REDRAW);
}

#ifdef FEATURE_GHOST_IMAGE
static int transparent_overlay_flag = 0;
void schedule_transparent_overlay()
{
    transparent_overlay_flag = 1;
}
#endif

static int lens_display_dirty = 0;
void lens_display_set_dirty() 
{ 
    lens_display_dirty = 4; 
    if (menu_active_but_hidden()) // in this case, menu will display bottom bar, force a redraw
        menu_set_dirty(); 
}

int is_focus_peaking_enabled()
{
#ifdef FEATURE_FOCUS_PEAK
    return
        focus_peaking &&
        (lv || (QR_MODE && ZEBRAS_IN_QUICKREVIEW))
        && get_global_draw()
        && !should_draw_zoom_overlay()
    ;
#else
    return 0;
#endif
}

static void digic_zebra_cleanup()
{
#ifdef FEATURE_ZEBRA_FAST
    if (zebra_digic_dirty)
    {
        if (!DISPLAY_IS_ON) return;
        EngDrvOut(DIGIC_ZEBRA_REGISTER, 0); 
        clrscr_mirror();
        alter_bitmap_palette_entry(FAST_ZEBRA_GRID_COLOR, FAST_ZEBRA_GRID_COLOR, 256, 256);
        zebra_digic_dirty = 0;
    }
#endif
}

#ifdef FEATURE_SHOW_OVERLAY_FPS
void update_lv_fps() // to be called every 10 seconds
{
    if (show_lv_fps) bmp_printf(FONT_MED, 50, 50, "%d.%d fps ", fps_ticks/10, fps_ticks%10);
    fps_ticks = 0;
}
#endif

// Items which need a high FPS
// Magic Zoom, Focus Peaking, zebra*, spotmeter*, false color*
// * = not really high FPS, but still fluent
static void
livev_hipriority_task( void* unused )
{
    msleep(1000);
    
    #ifdef FEATURE_CROPMARKS
    find_cropmarks();
    #endif
    
    #ifdef FEATURE_LV_DISPLAY_PRESETS
    update_disp_mode_bits_from_params();
    #endif
    
    TASK_LOOP
    {
        //~ vsync(&YUV422_LV_BUFFER_DISPLAY_ADDR);
        fps_ticks++;

        while (is_mvr_buffer_almost_full())
        {
            msleep(100);
        }

        int zd = zebra_draw && (lv_luma_is_accurate() || PLAY_OR_QR_MODE) && (zebra_rec || NOT_RECORDING); // when to draw zebras (should match the one from draw_zebra_and_focus)
        if (!zd) digic_zebra_cleanup();
        
#ifdef CONFIG_RAW_LIVEVIEW
        static int raw_flag = 0;
#endif
        
        if (!zebra_should_run())
        {
            while (clearscreen == 1 && (get_halfshutter_pressed() || dofpreview)) msleep(100);
            while (RECORDING_H264_STARTING) msleep(100);
            if (!zebra_should_run())
            {
                digic_zebra_cleanup();
                if (lv && !gui_menu_shown()) redraw();
                #ifdef CONFIG_ELECTRONIC_LEVEL
                if (lv) disable_electronic_level();
                #endif
                #ifdef CONFIG_RAW_LIVEVIEW
                if (raw_flag) { raw_lv_release(); raw_flag = 0; }
                #endif
                while (!zebra_should_run()) 
                {
                    msleep(100);
                }
                vram_params_set_dirty();
                zoom_overlay_triggered_by_focus_ring_countdown = 0;
                crop_set_dirty(10);
                msleep(500);
            }
            if (!zebra_should_run())
            {
                /* false alarm */
                continue;
            }
        }
        #if 0
        draw_cropmark_area(); // just for debugging
        struct vram_info * lv = get_yuv422_vram();
        struct vram_info * hd = get_yuv422_hd_vram();
        bmp_printf(FONT_MED, 100, 100, "ext:%d%d%d \nlv:%x %dx%d \nhd:%x %dx%d ", EXT_MONITOR_RCA, ext_monitor_hdmi, hdmi_code, lv->vram, lv->width, lv->height, hd->vram, hd->width, hd->height);
        #endif

        #ifdef CONFIG_RAW_LIVEVIEW
        int raw_needed = 0;

        /* if picture quality is raw, switch the LiveView to raw mode (photo, zoom 1x) */
        int raw = pic_quality & 0x60000;
        if (raw && lv_dispsize == 1 && !is_movie_mode())
        {
            /* only raw zebras, raw histogram and raw spotmeter are working in LV raw mode */
            // 70D has problems with RAW zebras
            // TODO: Adjust with appropriate internals-config: CONFIG_NO_RAW_ZEBRAS
            // (is this name good?  We already have FEATURE_RAW_ZEBRAS...  what's the distinction?)
            #if !defined(CONFIG_70D) && defined(FEATURE_RAW_ZEBRAS)
            if (zebra_draw && raw_zebra_enable == 1) raw_needed = 1;        /* raw zebras: always */
            #endif
            #if defined(FEATURE_HISTOGRAM)
            if (hist_draw && RAW_HISTOGRAM_ENABLED) raw_needed = 1;          /* raw hisogram (any kind) */
            #endif
            if (spotmeter_draw && spotmeter_formula == 3) raw_needed = 1;   /* spotmeter, units: raw */
        }

        if (!raw_flag && raw_needed)
        {
            /* do we need any raw overlays? enable LV raw mode if we don't already have it */
            raw_lv_request();
            raw_flag = 1;
        }
        if (raw_flag && !raw_needed)
        {
            /* if we no longer need raw overlays, keep LiveView in normal mode (it does less stuff) */
            raw_lv_release();
            raw_flag = 0;
        }
        #endif

        int mz = should_draw_zoom_overlay();

        _lv_vsync(mz);
        guess_fastrefresh_direction();

        #ifdef FEATURE_MAGIC_ZOOM
        if (mz)
        {
            //~ msleep(k % 50 == 0 ? MIN_MSLEEP : 10);
            if (zoom_overlay_dirty) BMP_LOCK( clrscr_mirror(); )
            draw_zoom_overlay(zoom_overlay_dirty);
            //~ BMP_LOCK( if (lv)  )
            zoom_overlay_dirty = 0;
            //~ crop_set_dirty(10); // don't draw cropmarks while magic zoom is active
            // but redraw them after MZ is turned off
            //~ continue;
        }
        else
        #endif
        {
            if (!zoom_overlay_dirty) { redraw(); msleep(700); } // redraw cropmarks after MZ is turned off
            zoom_overlay_dirty = 1;

            msleep(10);

            #ifdef CONFIG_DISPLAY_FILTERS
            /* to refactor with CBR */
            extern void display_filter_step(int frame_number);
            display_filter_step(k);
            #endif
            
            #ifdef FEATURE_FALSE_COLOR
            if (falsecolor_draw)
            {
                if (k % 4 == 0)
                    BMP_LOCK( if (lv) draw_false_downsampled(); )
            }
            else
            #endif
            {
                BMP_LOCK(
                    if (lv)
                        draw_zebra_and_focus(
                            k % ((focus_peaking ? 5 : 3) * (RECORDING ? 5 : 1)) == 0, /* should redraw zebras? */
                            k % 2 == 1  /* should redraw focus peaking? */
                        ); 
                )
            }
        }

        #ifdef FEATURE_SPOTMETER
        // update spotmeter every second, not more often than that
        static int spotmeter_aux = 0;
        if (spotmeter_draw && should_run_polling_action(1000, &spotmeter_aux))
            BMP_LOCK( if (lv) spotmeter_step(); )
        #endif

        #ifdef CONFIG_ELECTRONIC_LEVEL
        if (electronic_level && k % 2)
            BMP_LOCK( if (lv) show_electronic_level(); )
        #endif

        #ifdef FEATURE_REC_NOTIFY
        /* to refactor with CBR */
        extern void rec_notify_continuous(int called_from_menu);
        if (k % 8 == 7) rec_notify_continuous(0);
        #endif
        
        #ifdef FEATURE_MAGIC_ZOOM
        if (zoom_overlay_triggered_by_focus_ring_countdown)
        {
            zoom_overlay_triggered_by_focus_ring_countdown--;
        }
        #endif
                
        int m = 100;
        if (lens_display_dirty) m = 10;
        if (should_draw_zoom_overlay()) m = 100;
        
        int kmm = k % m;
        if (!gui_menu_shown()) // don't update everything in one step, to reduce magic zoom flicker
        {
            #if defined(CONFIG_550D) || defined(CONFIG_5D2) || defined(CONFIG_50D) || defined(CONFIG_7D)
            if (kmm == 0)
                BMP_LOCK( if (lv) black_bars(); )
            #endif

            if (kmm == 2)
            {
                BMP_LOCK( if (lv) update_lens_display(1,0); );
                if (lens_display_dirty) lens_display_dirty--;
            }

            if (kmm == 8)
            {
                BMP_LOCK( if (lv) update_lens_display(0,1); );
                if (lens_display_dirty) lens_display_dirty--;
            }
        }
    }
}

/*
 * SHOOT05-R25B:
 * Verify the selected producer sleep interval.
 */
#if defined(CONFIG_5D4) && defined(FEATURE_HISTOGRAM) && defined(FEATURE_WAVEFORM)
static volatile uint32_t gd5d4_r25b_sleep33 = 0;
static volatile uint32_t gd5d4_r25b_sleep200 = 0;

/* R25D: gate snapshot, recorded outside ML menu. */
static volatile uint32_t gd5d4_r25d_gate_mask = 0;
static volatile uint32_t gd5d4_r25d_gate_seen = 0;


#endif

static void loprio_sleep()
{
#if defined(CONFIG_5D4) && defined(FEATURE_HISTOGRAM) && defined(FEATURE_WAVEFORM)
    /* GRAPHS05: faster combined graph producer, independent of Zebra.
     * No change to sampling precision, cache geometry or other scopes.
     * 33ms is a sleep interval, not a guaranteed frame/update rate.
     */
    /*
     * R25B: The dedicated 5D4 backend may be active
     * while legacy get_global_draw() is false.
     *
     * Only enable this alternative for the combined
     * Histogram + Waveform producer.
     */
    extern volatile int test147_5d4_gdraw_active;

    /*
     * R25D:
     * Legacy LV and dedicated 5D4 LV are distinct.
     * Preserve the original legacy gate exactly.
     */
    const int r25d_legacy_fast =
        (gd5d4_g04_combined_scope() ||
         gd5d4_g11_waveform_split_scope()) &&
        lv &&
        DISPLAY_IS_ON &&
        !gui_menu_shown() &&
        get_global_draw();

    /*
     * Dedicated combined graph producer.
     * Do not require legacy lv here.
     */
    const int r25d_combined_fast =
        gd5d4_g04_combined_scope() &&
        lv_5d4 &&
        test147_5d4_gdraw_active &&
        (global_draw & 1) &&
        DISPLAY_IS_ON &&
        !gui_menu_shown();

    /*
     * Capture the actual gate conditions during
     * combined mode, before the menu is opened.
     *
     * 1  = legacy lv
     * 2  = lv_5d4
     * 4  = DISPLAY_IS_ON
     * 8  = test147 active
     * 16 = global_draw bit 0
     * 32 = get_global_draw()
     */
    if (gd5d4_g04_combined_scope() && !gui_menu_shown())
    {
        uint32_t m = 0;

        if (lv) m |= 1;
        if (lv_5d4) m |= 2;
        if (DISPLAY_IS_ON) m |= 4;
        if (test147_5d4_gdraw_active) m |= 8;
        if (global_draw & 1) m |= 16;
        if (get_global_draw()) m |= 32;

        gd5d4_r25d_gate_mask = m;

        if (gd5d4_r25d_gate_seen < 1000000U)
            gd5d4_r25d_gate_seen++;
    }

    const int r25b_fast_sleep =
        r25d_legacy_fast || r25d_combined_fast;

    if (r25b_fast_sleep)
    {
        if (gd5d4_r25b_sleep33 < 1000000U)
            gd5d4_r25b_sleep33++;
    }
    else
    {
        if (gd5d4_r25b_sleep200 < 1000000U)
            gd5d4_r25b_sleep200++;
    }

    msleep(r25b_fast_sleep ? 33 : 200);
#else
    msleep(200);
#endif
    while (is_mvr_buffer_almost_full()) msleep(100);
}

#if defined(LV_OVERLAYS_MODE) && defined(CONFIG_COMPOSITOR_DEDICATED_LAYER)
uint32_t last_lv_overlays_mode = 0;
#endif

#if defined(CONFIG_5D4) && defined(FEATURE_HISTOGRAM)

/*
 * GD-D6-HIST3A
 *
 * Timing probe only.
 * Arm a completely transparent dedicated layer1 only after
 * ordinary Canon LiveView has remained stable for 1.5 seconds.
 *
 * No Histogram drawing and no indexed framebuffer publication.
 */
extern volatile int lv_5d4;
extern volatile int test147_5d4_gdraw_active;

extern int test149_5d4_gdraw_begin_rgba(
    uint32_t **buffer,
    uint32_t *pitch,
    uint32_t *ox,
    uint32_t *oy
);
extern int test162_5d4_gdraw_begin_rgba_noclear(
    uint32_t **buffer,
    uint32_t *pitch,
    uint32_t *ox,
    uint32_t *oy
);

extern int test31d_5d4_gdraw_begin_visible_rgba(
    uint32_t **buffer,
    uint32_t *pitch,
    uint32_t *ox,
    uint32_t *oy
);

extern int test31e_5d4_gdraw_execute_visible(void);
extern int test149_5d4_gdraw_present_rgba(void);
extern void test147_5d4_gdraw_disable(void);
extern int test26e_5d4_gdraw_reassert_visible(void);
extern int test26e_5d4_gdraw_clear_both_keepalive(void);

extern int
testfad04a_5d4_gdraw_scale_visible_alpha(
    unsigned int num,
    unsigned int den
);

/*
 * GD-D6-HIST3D
 *
 * Build the real ML YUV histogram into the normal indexed
 * framebuffer, then publish that completed 720x480 surface
 * exclusively through the dedicated 5D4 XIMR layer1.
 */
/*
 * GD-D6-HIST3G
 *
 * Set synchronously by the physical LiveView DELETE handler,
 * before menu_task has actually changed menu_shown.
 *
 * Prevent Global Draw from publishing another layer1 frame
 * during the asynchronous ML-menu ownership transition.
 */

volatile int gd5d4_layer1_menu_entry_pending = 0;

/*
 * GHOST09A-ENTRY-COMMIT-EXIT-FRAME-FADE
 *
 * ENTRY and EXIT are two independent single-flight
 * transactions.
 *
 * exit_pending remains set from physical ML root DELETE until
 * four successful post-menu Zebra publications have completed:
 *
 *      25% -> 50% -> 75% -> 100%
 *
 * Only after the successful 100% frame may DELETE start another
 * LV -> ML transaction.
 */
volatile int gd5d4_z31y_exit_pending = 0;

static volatile unsigned int
gd5d4_z31y_exit_fade_step = 0;

/*
 * GHOST10A:
 * logical z19_reset is not a physical RGBA clear.
 *
 * Zebra normally updates the currently visible surface in-place.
 * Therefore both dedicated buffers must be physically transparent
 * before the first 25% frame after ML.
 */
static volatile int
gd5d4_z31y_exit_buffers_cleared = 0;


/*
 * GHOST10C-EXIT-LIFECYCLE-TRACE
 *
 * RAM-only ML -> LV lifecycle timeline.
 *
 * No file I/O is performed while the transition is running.
 * FIO is permitted only:
 *
 *   - after EXIT has completed and ordinary safe LV is back;
 *   - when DELETE is still blocked >= 300 ms after EXIT_ARM.
 */
/* GHOST10E: RAM-only timestamps; dumped through the existing safe FIO path.
 * phase[0] first step-1 render request, [1] lock acquired,
 * [2..3] clear begin/end, [4] first cleared step-1 execute success,
 * [5..10] alpha 50/75/100 begin/end (after each existing sleep).
 * First lock sample may belong to a failed render; attempts counts retries.
 */
/* GHOST10G: bounded RAM records, one per initialized exit render attempt.
 * active index is owned by the serialized renderer under BMP_LOCK.
 * Pointers/generation are snapshots, not proof of pixel/frame identity.
 */
#define GD5D4_G10G_MAX 8U
struct gd5d4_g10g_record
{
    uint32_t step, request, lock, source, scan, exec0, exec1, render_ret, ret;
    uint32_t ready0, active0, gen0, ready1, active1, gen1, source_addr, rc;
};
static volatile struct gd5d4_g10g_record gd5d4_g10g_rows[GD5D4_G10G_MAX];
static volatile uint32_t gd5d4_g10g_count = 0;
static volatile uint32_t gd5d4_g10g_dropped = 0;
static int gd5d4_g10g_active = -1;
static const char gd5d4_g10g_marker[] __attribute__((used)) =
    "GHOST10G-EXIT-FRAME-TIMING";
static const char gd5d4_g10h_marker[] __attribute__((used)) =
    "GHOST10H-EXIT-ACTIVE-SOURCE";
static const char gd5d4_g10i_marker[] __attribute__((used)) =
    "GHOST10I-EXIT-SPARSE-ALPHA";
/* GHOST10J worker-only RAM events; bounded, no render-time FIO.
 * Codes: 1 loop, 2 safe_lv, 3/4 G1 dump, 5/6 exit dump, 7/8 arm,
 * 9/10 wait, 11/12 retry sleep, 13 renderer, 14/15 clear-both,
 * 16/17 begin-visible, 18/19 state select, 20/21 cleanup, 22 return.
 */
#define GD5D4_G10J_MAX 16U
/* GHOST10P: first 2000ms stay RAM-only; ACTIVE policy stays750ms.
 * A later automatic dump can still stall LV: this is a bounded control,
 * not a permanent nonblocking logging implementation.
 */
#define GD5D4_G10M_WINDOW_MS 2000U
#define GD5D4_G10P_ACTIVE_MS 750U
#define GD5D4_G10P_SAMPLE_MS 90U
static uint32_t gd5d4_g10p_sample_ms;
static const char gd5d4_g10p_marker[] __attribute__((used)) =
    "GHOST10P-BOUNDED-POSTEXIT-TRACE";
static volatile uint32_t gd5d4_g10m_post_ms = 0;
static const char gd5d4_g10m_marker[] __attribute__((used)) =
    "GHOST10M-POSTEXIT-RAM-WINDOW";
static const char gd5d4_g10n_marker[] __attribute__((used)) =
    "GHOST10N-POSTEXIT-ACTIVE-CONTINUITY";
static int gd5d4_g10m_window_active(void)
{
    return gd5d4_g10m_post_ms &&
        (uint32_t)((uint32_t)get_ms_clock() - gd5d4_g10m_post_ms) <
            GD5D4_G10M_WINDOW_MS;
}
static int gd5d4_g10m_capture(void)
{
    return (gd5d4_z31y_exit_pending &&
        gd5d4_z31y_exit_fade_step >= 1 &&
        gd5d4_z31y_exit_fade_step <= 4) || gd5d4_g10m_window_active();
}
struct gd5d4_g10j_event { uint32_t ms, step, code, data; };
static volatile struct gd5d4_g10j_event gd5d4_g10j_events[GD5D4_G10J_MAX];
static volatile uint32_t gd5d4_g10j_count = 0, gd5d4_g10j_dropped = 0;
static const char gd5d4_g10j_marker[] __attribute__((used)) =
    "GHOST10J-EXIT-WORKER-GAP-TRACE";
static const char gd5d4_g10k_marker[] __attribute__((used)) =
    "GHOST10K-EXIT-STALL-GATE";
static const char gd5d4_g10l_marker[] __attribute__((used)) =
    "GHOST10L-EXIT-FULL-ALPHA-CONTROL";
static void gd5d4_g10j_stamp(uint32_t code, uint32_t data)
{
    /* Keep only worker renderer enter/return pairs after release.
     * The omitted event codes are intentional sampling, not event drops. */
    if (!gd5d4_g10m_capture() ||
        (!gd5d4_z31y_exit_pending && code != 13U && code != 22U))
        return;
    uint32_t i = gd5d4_g10j_count;
    if (i >= GD5D4_G10J_MAX) { gd5d4_g10j_dropped++; return; }
    gd5d4_g10j_events[i].ms = (uint32_t)get_ms_clock();
    gd5d4_g10j_events[i].step = gd5d4_z31y_exit_fade_step;
    gd5d4_g10j_events[i].code = code;
    gd5d4_g10j_events[i].data = data;
    gd5d4_g10j_count = i + 1;
}
static volatile uint32_t gd5d4_g10e_phase[11];
static volatile uint32_t gd5d4_g10e_attempts = 0;
static const char gd5d4_g10e_build_marker[] __attribute__((used)) =
    "GHOST10E-EXIT-PAN-TIMING";
static volatile uint32_t gd5d4_g10c_exit_arm_ms = 0;
static volatile uint32_t gd5d4_g10c_menu_drop_ms = 0;
static volatile uint32_t gd5d4_g10c_safe_lv_ms = 0;
static volatile uint32_t gd5d4_g10c_clear_ms = 0;
static volatile uint32_t gd5d4_g10c_postexit_zebra_ms = 0;
static volatile uint32_t gd5d4_g10c_release_ms = 0;
static volatile uint32_t gd5d4_g10c_blocked_ms = 0;

static volatile int gd5d4_g10c_fade_rc = 0x7fffffff;
static volatile int gd5d4_g10c_complete_dumped = 0;
static volatile int gd5d4_g10c_blocked_dumped = 0;

static const char
gd5d4_ghost10c_build_marker[]
__attribute__((used)) =
    "GHOST10C-EXIT-LIFECYCLE-TRACE";

static const char
gd5d4_ghost10a_build_marker[]
__attribute__((used)) =
    "GHOST10A-DETERMINISTIC-EXIT-FADE";

static const char
gd5d4_ghost10b_build_marker[]
__attribute__((used)) =
    "GHOST10B-FROZEN-FRAME-FADEIN";

static const char
gd5d4_ghost09a_build_marker[]
__attribute__((used)) =
    "GHOST09A-ENTRY-COMMIT-EXIT-FRAME-FADE";


/*
 * GD-D6-ZEBRA31Y-B-MENU-LIVE-COMPOSITE
 *
 * One bit per logical Zebra 4x2 cell:
 * 180 * 240 = 43,200 cells = 5,400 bytes.
 */
/*
 * Z31Y-D:
 *
 * One bit per logical Zebra 4x2 cell.
 *
 * 720 / 4 = 180 columns
 * 480 / 2 = 240 rows
 * 180 * 240 = 43200 cells
 * 43200 / 8 = 5400 bytes
 *
 * 32-bit packing gives one word lookup per changed Zebra cell.
 */
#define GD5D4_Z31Y_CELL_COLS       180U
#define GD5D4_Z31Y_CELL_ROWS       240U
#define GD5D4_Z31Y_CELL_COUNT      43200U
#define GD5D4_Z31Y_CELL_MASK_WORDS 1350U

uint32_t
gd5d4_z31y_menu_cell_mask
    [GD5D4_Z31Y_CELL_MASK_WORDS];

volatile uint32_t
gd5d4_z31y_menu_generation = 0;

volatile int
gd5d4_z31y_menu_active = 0;


/*
 * GD-D6-ZEBRA31Y-F1-TRANSITION-BRIDGE
 *
 * Keep READY-driven Zebra alive across the two short ML-menu
 * ownership gaps:
 *
 *   normal LV -> menu host
 *   menu host -> normal LV
 *
 * Zebra only. Histogram/Waveform are deliberately excluded.
 */
static volatile int
gd5d4_z31y_transition_bridge_active = 0;


/*
 * GD-D6-ZEBRA31Y-G6J2Z-LIVE-BRIDGE-CUTOFF
 *
 * Persistent synchronous cutoff for the Z31Y entry bridge.
 *
 * menu.c raises this only after:
 *
 *   CURRENT_GUI_MODE == 0x4A
 *   + G6J2W GraphicSystemFinish completion.
 *
 * From that instant an in-flight Zebra renderer may finish only
 * if it already passed its final guard while owning BMP_LOCK.
 * First ML publication uses the same BMP_LOCK, so it cannot be
 * overtaken by a late Zebra present.
 */
volatile int
gd5d4_z31y_late_handoff_inhibit = 0;


/*
 * FAD05-LIVE-FADE-FRESH-FRAMES
 *
 * 255 = ordinary Zebra opacity.
 *
 * menu.c lowers this only during the short pre-host DELETE
 * transition while late_handoff_inhibit remains zero.
 *
 * A fresh Zebra render therefore follows the current ACTIVE
 * Canon frame while being born already at the requested fade
 * opacity.
 */
volatile unsigned int
gd5d4_fad05_alpha_scale_5d4 = 255U;
/* Only synchronous entry renderer sets this under BMP_LOCK. */
static int gd5d4_g10t_entry_render;
static volatile int gd5d4_g11i_info_busy;
static int gd5d4_g11i_info_render;
static volatile int gd5d4_g11i_info_return_pending;
static volatile uint32_t gd5d4_g11i_info_wait_ms;
static const char gd5d4_g10t_marker[] __attribute__((used)) =
    "GHOST10T-FRESH-FRAME-ENTRY-FADE";

static const char
gd5d4_z31y_f1_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31Y-F1-TRANSITION-BRIDGE";


/*
 * GD-D6-ZEBRA31Y-F2-RESTORE-LEGACY-EXIT
 *
 * Keep the F1 entry experiment.
 *
 * On ML-menu exit, Zebra no longer tries to bridge Canon
 * 0x4A -> 0. It immediately relinquishes logical ownership
 * and leaves the existing menu.c handoff untouched.
 */
static const char
gd5d4_z31y_f2_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31Y-F2-RESTORE-LEGACY-EXIT";

static const char
gd5d4_z31y_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31Y-B-MENU-LIVE-COMPOSITE";


static const char
gd5d4_z31y_d_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31Y-D-CELLMASK-5400";





static inline int
gd5d4_z31y_menu_cell_covered(
    int x,
    int y
)
{
    if (
        (unsigned)x >= 720 ||
        (unsigned)y >= 480
    )
        return 0;

    const uint32_t cx =
        ((uint32_t)x) >> 2;

    const uint32_t cy =
        ((uint32_t)y) >> 1;

    const uint32_t cell =
        cy * GD5D4_Z31Y_CELL_COLS +
        cx;

    return
        (
            gd5d4_z31y_menu_cell_mask[
                cell >> 5
            ] >>
            (cell & 31)
        ) & 1U;
}


/*
 * GD-D6-ZEBRA31P-R2-COMMIT-DRIVEN-ONESHOT
 *
 * Canon 5D4.133 DispVram one-shot completion callback.
 *
 * Static RE:
 *   DispVram +0x48 = one-shot callback
 *   DispVram +0x4C = callback argument
 *
 * FE1196F2 performs READY -> ACTIVE first, then invokes this
 * callback and stores its return value back into +0x48.
 *
 * Therefore returning zero lets Canon retire the one-shot.
 *
 * Absolutely no rendering, XIMR access, menu work or allocation
 * is allowed from this callback.
 */
static const char
gd5d4_z31p_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31P-R2-COMMIT-DRIVEN-ONESHOT";


static const char
gd5d4_z31q_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31Q-READY-ONLY-COMMIT";


static const char
gd5d4_z31r_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31R-READY-FULLFRAME-COMMIT";


static const char
gd5d4_z31s_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31S-READY-FULLFRAME-DELTA";


static const char
gd5d4_z31t_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31T-READY-FULLFRAME-Y6";


static const char
gd5d4_z31u_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31U-READY-Y6-CLASSIC-FILL";


static const char
gd5d4_z31v_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31V-ADAPTIVE-EDGE-Y2";


static const char
gd5d4_z31w_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31W-Y246-ALPHA98-FEATHER";

/*
 * GD-D6-ZEBRA31W
 *
 * OVER presentation states:
 *
 *   0 = transparent
 *   1 = threshold feather
 *   2 = normal Zebra
 *
 * State 1 is exactly the first luma code above threshold.
 * No extra YUV read is required.
 */
static inline uint8_t
gd5d4_z31w_over_state(
    int Y,
    int zlh
)
{
    if (Y <= zlh)
        return 0;

    if (Y == zlh + 1)
        return 1;

    return 2;
}

static const char
gd5d4_z31x_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31X-OVER-UNDER";

/*
 * GD-D6-ZEBRA31X
 *
 * Combined Luma Zebra state.
 *
 * zlh already becomes 255 when OVER is disabled.
 * zll already becomes 0 when UNDER is disabled.
 *
 * Therefore no per-sample configuration branches are needed.
 *
 * State:
 *   0 = transparent
 *   1 = OVER feather
 *   2 = OVER normal
 *   3 = UNDER normal
 */
/* GHOST11E: spatial UYVY pair average from the current frame only.
 * Same aligned word load; no frame history, new buffers or waits.
 * Identical adjacent luminances keep the original classification.
 */
static inline int gd5d4_g11e_pair_luma(uint32_t word)
{
    return (((word >> 8) & 0xFFU) + (word >> 24) + 1U) >> 1;
}

static inline uint8_t
gd5d4_z31x_luma_state(
    int Y,
    int zlh,
    int zll
)
{
    const uint8_t over =
        gd5d4_z31w_over_state(
            Y,
            zlh
        );

    if (over)
        return over;

    if (Y < zll)
        return 3;

    return 0;
}


/*
 * Collapse presentation states into threshold classes
 * for adaptive Y2 edge detection:
 *
 *   0 = no Zebra
 *   1 = OVER
 *   2 = UNDER
 *
 * OVER feather/full therefore do not trigger extra YUV reads.
 */
static inline uint8_t
gd5d4_z31x_state_class(
    uint8_t state
)
{
    if (state == 3)
        return 2;

    if (state != 0)
        return 1;

    return 0;
}


static struct semaphore *
gd5d4_z31p_commit_sem = 0;

static volatile uint32_t
gd5d4_z31p_commit_generation = 0;


/*
 * GD-D6-ZEBRA31Y-G1-ENTRY-COMMIT-TIMELINE
 *
 * Diagnostic only.
 *
 * Capture the LV -> ML-menu transition entirely in RAM.
 * No FIO is permitted while the transition is active.
 *
 * Commit samples are written only by the Canon READY->ACTIVE
 * completion callback.  Milestones are written from normal
 * menu/task context.
 *
 * The trace is dumped to card only after ML has closed and
 * ordinary LiveView is stable again.
 */
#define GD5D4_G1_MAX_COMMITS 96U

static volatile int
gd5d4_g1_session = 0;

static volatile int
gd5d4_g1_commit_capture = 0;

static volatile int
gd5d4_g1_exit_seen = 0;

static volatile int
gd5d4_g1_dumped = 0;

static volatile uint32_t
gd5d4_g1_run = 0;

static volatile uint32_t
gd5d4_g1_entry_ms = 0;

static volatile uint32_t
gd5d4_g1_entry_gen = 0;

static volatile uint32_t
gd5d4_g1_entry_gui = 0;

/*
 * G6J3H-R6:
 * measure the actual SetGUIRequestMode(0x4A) call interval.
 */
static volatile uint32_t
gd5d4_g1_raw4a_pre_ms = 0;

static volatile uint32_t
gd5d4_g1_raw4a_post_ms = 0;

/*
 * G6J3H-R9-GS-EXACT-TIMELINE
 *
 * Diagnostic only.
 *
 * Observe the Canon GraphicSystemFinish gate independently
 * from the existing lifecycle decision:
 *
 *   first CURRENT_GUI_MODE == 0x4A
 *   first generation != pre-request snapshot
 *   first generation-changed + busy == 0
 *   actual entry into the existing handoff branch
 *
 * No rendering/lifecycle policy change.
 */
static volatile uint32_t
gd5d4_g1_gui4a_seen_ms = 0;

static volatile uint32_t
gd5d4_g1_gs_gen_changed_ms = 0;

static volatile uint32_t
gd5d4_g1_gs_busy_zero_ms = 0;

static volatile uint32_t
gd5d4_g1_gs_handoff_ms = 0;

static volatile uint32_t
gd5d4_g1_gs_gen_before = 0;

static volatile uint32_t
gd5d4_g1_gs_gen_at_change = 0;

static volatile uint32_t
gd5d4_g1_gs_busy_at_change = 0;

static volatile uint32_t
gd5d4_g1_gs_gen_at_busy_zero = 0;

static volatile uint32_t
gd5d4_g1_gs_gen_at_handoff = 0;

static volatile uint32_t
gd5d4_g1_gs_busy_at_handoff = 0;


static volatile uint32_t
gd5d4_g1_mode4a_ms = 0;

static volatile uint32_t
gd5d4_g1_mode4a_gen = 0;

static volatile uint32_t
gd5d4_g1_menu_shown_ms = 0;

static volatile uint32_t
gd5d4_g1_menu_shown_gen = 0;

static volatile uint32_t
gd5d4_g1_menu_active_ms = 0;

static volatile uint32_t
gd5d4_g1_menu_active_gen = 0;

static volatile uint32_t
gd5d4_g1_menu_generation = 0;

static volatile uint32_t
gd5d4_g1_exit_ms = 0;

static volatile uint32_t
gd5d4_g1_exit_gen = 0;

static volatile uint32_t
gd5d4_g1_commit_count = 0;

static volatile uint32_t
gd5d4_g1_commit_dropped = 0;

static volatile uint32_t
gd5d4_g1_commit_ms[GD5D4_G1_MAX_COMMITS];

static volatile uint32_t
gd5d4_g1_commit_gen[GD5D4_G1_MAX_COMMITS];


/*
 * GD-D6-ZEBRA31Y-G2-ARM-SLOT-TIMELINE
 *
 * Diagnostic only.
 *
 * Distinguish:
 *
 *   Canon READY/commit pause
 *
 * from:
 *
 *   ML one-shot callback not being rearmed
 *
 * or:
 *
 *   +0x48 ownership changing during LV -> ML entry.
 *
 * RAM only during the transition.
 */
#define GD5D4_G2_MAX_ARMS 96U

static volatile uint32_t
gd5d4_g2_arm_count = 0;

static volatile uint32_t
gd5d4_g2_arm_dropped = 0;

static volatile uint32_t
gd5d4_g2_arm_ms[GD5D4_G2_MAX_ARMS];

static volatile uint32_t
gd5d4_g2_arm_gen[GD5D4_G2_MAX_ARMS];

static volatile uint32_t
gd5d4_g2_arm_before[GD5D4_G2_MAX_ARMS];

static volatile uint32_t
gd5d4_g2_arm_after[GD5D4_G2_MAX_ARMS];

static volatile uint32_t
gd5d4_g2_arm_result[GD5D4_G2_MAX_ARMS];

static volatile uint32_t
gd5d4_g2_mode4a_slot = 0;

static volatile uint32_t
gd5d4_g2_menu_shown_slot = 0;

static volatile uint32_t
gd5d4_g2_menu_active_slot = 0;

static const char
gd5d4_g2_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31Y-G2-ARM-SLOT-TIMELINE";


/*
 * GD-D6-ZEBRA31Y-G3-BMP-LOCK-TIMELINE
 *
 * RAM-only timing around the shared BMP_LOCK used by:
 *
 *   - READY-driven Zebra rendering
 *   - first ML-menu layer1 publication
 *
 * No lifecycle/render policy change.
 */
static const char
gd5d4_g3_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31Y-G3-BMP-LOCK-TIMELINE";

static volatile uint32_t
gd5d4_g3_serial_enter_ms = 0;

static volatile uint32_t
gd5d4_g3_serial_lock_ms = 0;

static volatile uint32_t
gd5d4_g3_render_return_ms = 0;

static volatile uint32_t
gd5d4_g3_serial_return_ms = 0;

static volatile uint32_t
gd5d4_g3_serial_rc = 0xFFFFFFFF;

static volatile uint32_t
gd5d4_g3_zebra_enter_ms = 0;

static volatile uint32_t
gd5d4_g3_begin_done_ms = 0;

static volatile uint32_t
gd5d4_g3_begin_rc = 0xFFFFFFFF;

static volatile uint32_t
gd5d4_g3_before_execute_ms = 0;

static volatile uint32_t
gd5d4_g3_after_execute_ms = 0;

static volatile uint32_t
gd5d4_g3_execute_rc = 0xFFFFFFFF;

static volatile uint32_t
gd5d4_g3_menu_wait_ms = 0;

static volatile uint32_t
gd5d4_g3_menu_lock_ms = 0;

static volatile uint32_t
gd5d4_g3_menu_publish_return_ms = 0;

static volatile uint32_t
gd5d4_g3_menu_unlock_ms = 0;

static volatile uint32_t
gd5d4_g3_menu_publish_rc = 0xFFFFFFFF;


/*
 * GD-D6-ZEBRA31Y-G4-PER-RENDER-LOCK-TIMELINE
 *
 * G3 used one timestamp per stage for the whole transition.
 * That is insufficient when several READY-driven render calls
 * occur before first ML-menu publication.
 *
 * G4 stores each serialized render invocation independently.
 */
#define GD5D4_G4_MAX_RENDER_CALLS 16U

static const char
gd5d4_g4_build_marker[]
__attribute__((used)) =
    "Z31Y-G4";

static volatile uint32_t
gd5d4_g4_count = 0;

static volatile uint32_t
gd5d4_g4_dropped = 0;

static volatile uint32_t
gd5d4_g4_enter_ms[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_lock_ms[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_render_ret_ms[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_return_ms[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_gen[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_gui[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_menu_shown[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_menu_active[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_rc[GD5D4_G4_MAX_RENDER_CALLS];


/*
 * GD-D6-ZEBRA31Y-G6J3C-PER-RENDER-PHASE-TIMELINE
 *
 * Diagnostic only.
 *
 * Split each G4 render into:
 *
 *   BMP lock
 *     -> begin_visible done
 *     -> state/full-clear prep done
 *     -> Zebra Y6/Y2 + delta writes done
 *     -> final fence / pre-XIMR
 *     -> post-XIMR
 *
 * Also count the amount of real Zebra work so a long render can
 * be distinguished from a large delta-update burst.
 */
static const char
gd5d4_g6j3c_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31Y-G6J3C-PER-RENDER-PHASE-TIMELINE";

static volatile uint32_t
gd5d4_g4_active_index = 0xFFFFFFFFU;

static volatile uint32_t
gd5d4_g4_begin_done_ms[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_prep_done_ms[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_scan_done_ms[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_pre_exec_ms[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_post_exec_ms[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_full_clear[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_refined_cells[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_changed_cells[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_changed_pairs[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_rearm_calls[GD5D4_G4_MAX_RENDER_CALLS];

static volatile uint32_t
gd5d4_g4_rearm_ms[GD5D4_G4_MAX_RENDER_CALLS];

/*
 * GD-D6-ZEBRA31Y-G6J3D-R5-SCAN-XIMR-STALL-SPLIT
 *
 * Diagnostic only.
 *
 * b0..b7 = first timestamp of eight dynamic
 *           bands across the existing Y6 scan.
 *
 * s0 = immediately before sync_caches()
 * s1 = immediately after sync_caches()
 * sx = immediately after XimrExe(ctx)
 */
/*
 * G6J3D-R6:
 * Increase diagnostic scan resolution from 8 to 16 bands.
 * Rendering algorithm itself is unchanged.
 */
#define GD5D4_G4_SCAN_BANDS 16U


static volatile uint32_t
gd5d4_g4_scan_band_ms[
    GD5D4_G4_MAX_RENDER_CALLS
][GD5D4_G4_SCAN_BANDS];

static volatile uint32_t
gd5d4_g4_sync0_ms[
    GD5D4_G4_MAX_RENDER_CALLS
];

static volatile uint32_t
gd5d4_g4_sync1_ms[
    GD5D4_G4_MAX_RENDER_CALLS
];

static volatile uint32_t
gd5d4_g4_ximr_ms[
    GD5D4_G4_MAX_RENDER_CALLS
];


void
gd5d4_g4_compositor_stamp(
    int phase
)
{
    uint32_t i =
        gd5d4_g4_active_index;

    if (i >= GD5D4_G4_MAX_RENDER_CALLS)
        return;

    uint32_t now =
        (uint32_t)get_ms_clock();

    if (phase == 0)
        gd5d4_g4_sync0_ms[i] = now;
    else if (phase == 1)
        gd5d4_g4_sync1_ms[i] = now;
    else if (phase == 2)
        gd5d4_g4_ximr_ms[i] = now;
}

static inline void
gd5d4_g4_phase_stamp(
    volatile uint32_t *slots
)
{
    uint32_t i =
        gd5d4_g4_active_index;

    if (i < GD5D4_G4_MAX_RENDER_CALLS)
        slots[i] =
            (uint32_t)get_ms_clock();
}



static inline int
gd5d4_g3_trace_active(void)
{
    return
        gd5d4_g1_session &&
        gd5d4_layer1_menu_entry_pending;
}


void
gd5d4_g3_menu_lock_wait_start(void)
{
    if (
        gd5d4_g3_trace_active() &&
        !gd5d4_g3_menu_wait_ms
    )
    {
        gd5d4_g3_menu_wait_ms =
            (uint32_t)get_ms_clock();
    }
}


void
gd5d4_g3_menu_lock_acquired(void)
{
    if (
        gd5d4_g3_trace_active() &&
        !gd5d4_g3_menu_lock_ms
    )
    {
        gd5d4_g3_menu_lock_ms =
            (uint32_t)get_ms_clock();
    }
}


void
gd5d4_g3_menu_publish_return(int rc)
{
    if (
        gd5d4_g3_trace_active() &&
        !gd5d4_g3_menu_publish_return_ms
    )
    {
        gd5d4_g3_menu_publish_return_ms =
            (uint32_t)get_ms_clock();

        gd5d4_g3_menu_publish_rc =
            (uint32_t)rc;
    }
}


void
gd5d4_g3_menu_lock_released(void)
{
    if (
        gd5d4_g1_session &&
        !gd5d4_g3_menu_unlock_ms
    )
    {
        gd5d4_g3_menu_unlock_ms =
            (uint32_t)get_ms_clock();
    }
}



static uint32_t
gd5d4_g2_read_commit_slot(void)
{
    uint32_t base =
        DISP_VRAM_STRUCT_PTR;

    if (!base)
        return 0xFFFFFFFF;

    return
        *(volatile uint32_t *)
            (base + 0x48);
}



/*
 * GHOST03-AB-PRESENT-SEQUENCE-PROBE
 * RAM state lives in compositor.c.
 */
extern volatile uint32_t gd5d4_ghost03_present_seq_5d4;

extern volatile uint32_t gd5d4_ghost03_clear_seq_5d4;
extern volatile uint32_t gd5d4_ghost03_clear_disp_5d4;
extern volatile uint32_t gd5d4_ghost03_clear_vis_5d4;

extern volatile uint32_t gd5d4_ghost03_begin_seq_5d4;
extern volatile uint32_t gd5d4_ghost03_begin_disp_5d4;
extern volatile uint32_t gd5d4_ghost03_begin_buf_5d4;

extern volatile uint32_t gd5d4_ghost03_pre_seq_5d4;
extern volatile uint32_t gd5d4_ghost03_pre_disp_5d4;
extern volatile uint32_t gd5d4_ghost03_pre_back_5d4;

extern volatile uint32_t gd5d4_ghost03_post_seq_5d4;
extern volatile uint32_t gd5d4_ghost03_post_disp_5d4;
extern volatile uint32_t gd5d4_ghost03_post_rc_5d4;

extern volatile uint32_t gd5d4_ghost03_flags_5d4;

extern volatile uint32_t gd5d4_ghost04_seq_5d4;
extern volatile uint32_t gd5d4_ghost04_kind_5d4;
extern volatile uint32_t gd5d4_ghost04_caller_5d4;


void
gd5d4_g1_start_entry_trace(void)
{
    /*
     * get_ms_clock() is taken before masking IRQ/FIQ.
     *
     * The critical section only resets/publishes RAM state so the
     * completion callback can never observe a half-reset trace.
     */
    uint32_t now =
        (uint32_t)get_ms_clock();

    uint32_t old_irq =
        cli();

    gd5d4_g1_commit_capture = 0;

    gd5d4_g1_run++;

    if (gd5d4_g1_run == 0)
        gd5d4_g1_run = 1;

    gd5d4_g1_entry_ms = now;
    gd5d4_g1_entry_gen =
        gd5d4_z31p_commit_generation;
    gd5d4_g1_entry_gui =
        CURRENT_GUI_MODE;

    gd5d4_g1_raw4a_pre_ms = 0;
    gd5d4_g1_raw4a_post_ms = 0;

    gd5d4_g1_gui4a_seen_ms = 0;
    gd5d4_g1_gs_gen_changed_ms = 0;
    gd5d4_g1_gs_busy_zero_ms = 0;
    gd5d4_g1_gs_handoff_ms = 0;

    gd5d4_g1_gs_gen_before = 0;
    gd5d4_g1_gs_gen_at_change = 0;
    gd5d4_g1_gs_busy_at_change = 0;
    gd5d4_g1_gs_gen_at_busy_zero = 0;
    gd5d4_g1_gs_gen_at_handoff = 0;
    gd5d4_g1_gs_busy_at_handoff = 0;

    gd5d4_g1_mode4a_ms = 0;
    gd5d4_g1_mode4a_gen = 0;

    gd5d4_g1_menu_shown_ms = 0;
    gd5d4_g1_menu_shown_gen = 0;

    gd5d4_g1_menu_active_ms = 0;
    gd5d4_g1_menu_active_gen = 0;
    gd5d4_g1_menu_generation = 0;

    gd5d4_g1_exit_ms = 0;
    gd5d4_g1_exit_gen = 0;

    gd5d4_g1_commit_count = 0;
    gd5d4_g1_commit_dropped = 0;

    gd5d4_g2_arm_count = 0;
    gd5d4_g2_arm_dropped = 0;

    gd5d4_g2_mode4a_slot = 0;
    gd5d4_g2_menu_shown_slot = 0;
    gd5d4_g2_menu_active_slot = 0;

    gd5d4_g3_serial_enter_ms = 0;
    gd5d4_g3_serial_lock_ms = 0;
    gd5d4_g3_render_return_ms = 0;
    gd5d4_g3_serial_return_ms = 0;
    gd5d4_g3_serial_rc = 0xFFFFFFFF;

    gd5d4_g3_zebra_enter_ms = 0;
    gd5d4_g3_begin_done_ms = 0;
    gd5d4_g3_begin_rc = 0xFFFFFFFF;
    gd5d4_g3_before_execute_ms = 0;
    gd5d4_g3_after_execute_ms = 0;
    gd5d4_g3_execute_rc = 0xFFFFFFFF;

    gd5d4_g3_menu_wait_ms = 0;
    gd5d4_g3_menu_lock_ms = 0;
    gd5d4_g3_menu_publish_return_ms = 0;
    gd5d4_g3_menu_unlock_ms = 0;
    gd5d4_g3_menu_publish_rc = 0xFFFFFFFF;

    gd5d4_g4_count = 0;
    gd5d4_g4_dropped = 0;
    gd5d4_g4_active_index = 0xFFFFFFFFU;

    gd5d4_g1_exit_seen = 0;
    gd5d4_g1_dumped = 0;

    gd5d4_g1_session = 1;
    gd5d4_g1_commit_capture = 1;

    sei(old_irq);
}


void
gd5d4_g1_mark_raw4a(uint32_t post)
{
    if (!gd5d4_g1_session)
        return;

    if (post)
    {
        if (!gd5d4_g1_raw4a_post_ms)
            gd5d4_g1_raw4a_post_ms =
                (uint32_t)get_ms_clock();
    }
    else
    {
        if (!gd5d4_g1_raw4a_pre_ms)
            gd5d4_g1_raw4a_pre_ms =
                (uint32_t)get_ms_clock();
    }
}

void
gd5d4_g1_mark_gs_poll(
    uint32_t gui,
    uint32_t gen_before,
    uint32_t gen_now,
    uint32_t busy
)
{
    if (!gd5d4_g1_session)
        return;

    uint32_t now =
        (uint32_t)get_ms_clock();

    gd5d4_g1_gs_gen_before =
        gen_before;

    if (
        !gd5d4_g1_gui4a_seen_ms &&
        gui == 0x4A
    )
    {
        gd5d4_g1_gui4a_seen_ms =
            now;
    }

    if (
        !gd5d4_g1_gs_gen_changed_ms &&
        gen_now != gen_before
    )
    {
        gd5d4_g1_gs_gen_changed_ms =
            now;

        gd5d4_g1_gs_gen_at_change =
            gen_now;

        gd5d4_g1_gs_busy_at_change =
            busy;
    }

    if (
        !gd5d4_g1_gs_busy_zero_ms &&
        gen_now != gen_before &&
        busy == 0
    )
    {
        gd5d4_g1_gs_busy_zero_ms =
            now;

        gd5d4_g1_gs_gen_at_busy_zero =
            gen_now;
    }
}


void
gd5d4_g1_mark_gs_handoff(
    uint32_t gen_before,
    uint32_t gen_now,
    uint32_t busy
)
{
    if (
        !gd5d4_g1_session ||
        gd5d4_g1_gs_handoff_ms
    )
        return;

    gd5d4_g1_gs_handoff_ms =
        (uint32_t)get_ms_clock();

    gd5d4_g1_gs_gen_before =
        gen_before;

    gd5d4_g1_gs_gen_at_handoff =
        gen_now;

    gd5d4_g1_gs_busy_at_handoff =
        busy;
}


void
gd5d4_g1_mark_mode4a(void)
{
    if (
        !gd5d4_g1_session ||
        gd5d4_g1_mode4a_ms
    )
        return;

    gd5d4_g1_mode4a_ms =
        (uint32_t)get_ms_clock();

    gd5d4_g1_mode4a_gen =
        gd5d4_z31p_commit_generation;

    gd5d4_g2_mode4a_slot =
        gd5d4_g2_read_commit_slot();
}


void
gd5d4_g1_mark_menu_shown(void)
{
    if (
        !gd5d4_g1_session ||
        gd5d4_g1_menu_shown_ms
    )
        return;

    gd5d4_g1_menu_shown_ms =
        (uint32_t)get_ms_clock();

    gd5d4_g1_menu_shown_gen =
        gd5d4_z31p_commit_generation;

    gd5d4_g2_menu_shown_slot =
        gd5d4_g2_read_commit_slot();
}


void
gd5d4_g1_mark_menu_active(void)
{
    if (
        !gd5d4_g1_session ||
        gd5d4_g1_menu_active_ms
    )
        return;

    gd5d4_g1_menu_active_ms =
        (uint32_t)get_ms_clock();

    gd5d4_g1_menu_active_gen =
        gd5d4_z31p_commit_generation;

    gd5d4_g1_menu_generation =
        gd5d4_z31y_menu_generation;

    gd5d4_g2_menu_active_slot =
        gd5d4_g2_read_commit_slot();

    /*
     * Entry question answered.
     *
     * Stop collecting READY callbacks now; leaving the ML menu open
     * must not fill the diagnostic buffer.
     */
    gd5d4_g1_commit_capture = 0;
}


static void
gd5d4_g1_mark_exit(void)
{
    if (
        !gd5d4_g1_session ||
        gd5d4_g1_exit_seen
    )
        return;

    gd5d4_g1_exit_ms =
        (uint32_t)get_ms_clock();

    gd5d4_g1_exit_gen =
        gd5d4_z31p_commit_generation;

    gd5d4_g1_exit_seen = 1;
}


/* GHOST10R: isolate diagnostic file I/O as an observer-effect control.
 * Keep bounded RAM capture and all source/render/lifecycle policies intact.
 * No automatic or blocked-DELETE diagnostic writes in this build.
 */
#define GD5D4_G10R_DIAG_FIO 0
static const char gd5d4_g10s_marker[] __attribute__((used)) =
    "GHOST10S";
static const char gd5d4_g10r_marker[] __attribute__((used)) =
    "GHOST10R-NO-DIAGNOSTIC-FIO";


/* R61: three timestamps, reuse the existing G1 capture array. */
void gd5d4_r61_stamp(unsigned int slot)
{
    if (gd5d4_g1_session && slot < 3U &&
        gd5d4_g1_commit_count < GD5D4_G1_MAX_COMMITS - 3U)
        gd5d4_g1_commit_ms[GD5D4_G1_MAX_COMMITS - 3U + slot] =
            (uint32_t)get_ms_clock();
}

static void
gd5d4_g1_dump_if_stable(int safe_lv)
{
#if defined(CONFIG_5D4)
    /*
     * R54 — G1-only, minimal one-shot trace.
     * No new persistent state or diagnostic arrays.
     * Existing transition safety callsite remains unchanged.
     */
    if (!safe_lv || !gd5d4_g1_session ||
        !gd5d4_g1_exit_seen || gd5d4_g1_dumped)
        return;

    gd5d4_g1_dumped = 1;

#if GD5D4_G10R_DIAG_FIO
    FILE *r54_file =
        FIO_CreateFileOrAppend("ML/LOGS/Z31YG1.TXT");

    if (r54_file)
    {
        my_fprintf(
            r54_file,
            "R61PH run=%08x e=%08x p=%08x "
            "f=%08x l=%08x c=%08x\n",
            gd5d4_g1_run,
            gd5d4_g1_entry_ms,
            gd5d4_g1_raw4a_pre_ms,
            gd5d4_g1_commit_ms[GD5D4_G1_MAX_COMMITS - 3U],
            gd5d4_g1_commit_ms[GD5D4_G1_MAX_COMMITS - 2U],
            gd5d4_g1_commit_ms[GD5D4_G1_MAX_COMMITS - 1U]
        );
        FIO_CloseFile(r54_file);
    }

#endif
    gd5d4_g1_session = 0;
    return;
#else

    if (!GD5D4_G10R_DIAG_FIO) return;

    if (
        !safe_lv ||
        !gd5d4_g1_session ||
        !gd5d4_g1_exit_seen ||
        gd5d4_g1_dumped
    )
        return;

    /*
     * From this point we are back in stable ordinary LiveView.
     * FIO is now deliberately allowed.
     */
    gd5d4_g1_dumped = 1;

    uint32_t dump_ms =
        (uint32_t)get_ms_clock();

    uint32_t dump_gen =
        gd5d4_z31p_commit_generation;

    FILE *f =
        FIO_CreateFileOrAppend(
            "ML/LOGS/Z31YG4.TXT"
        );

    if (!f)
    {
        gd5d4_g1_session = 0;
        return;
    }

    my_fprintf(
        f,
        "\n"
        "========================================\n"
        " Z31Y-G1 RUN %08x\n"
        "========================================\n"
        "ENTRY       ms=%08x gen=%08x gui=%08x\n"
        "RAW_4A      pre=%08x post=%08x dur=%08x\n"
        "GS_GATE     gui4a=%08x genchg=%08x busy0=%08x handoff=%08x\n"
        "GS_DATA     before=%08x genchg=%08x busy_gen=%08x gen_busy0=%08x hand_gen=%08x hand_busy=%08x\n"
        "MODE_4A     ms=%08x gen=%08x\n"
        "MENU_SHOWN  ms=%08x gen=%08x\n"
        "MENU_ACTIVE ms=%08x gen=%08x menugen=%08x\n"
        "EXIT        ms=%08x gen=%08x\n"
        "DUMP        ms=%08x gen=%08x\n"
        "COMMITS     count=%08x dropped=%08x\n",
        gd5d4_g1_run,
        gd5d4_g1_entry_ms,
        gd5d4_g1_entry_gen,
        gd5d4_g1_entry_gui,
        gd5d4_g1_raw4a_pre_ms,
        gd5d4_g1_raw4a_post_ms,
        gd5d4_g1_raw4a_post_ms >= gd5d4_g1_raw4a_pre_ms
            ? gd5d4_g1_raw4a_post_ms - gd5d4_g1_raw4a_pre_ms
            : 0,
        gd5d4_g1_gui4a_seen_ms,
        gd5d4_g1_gs_gen_changed_ms,
        gd5d4_g1_gs_busy_zero_ms,
        gd5d4_g1_gs_handoff_ms,
        gd5d4_g1_gs_gen_before,
        gd5d4_g1_gs_gen_at_change,
        gd5d4_g1_gs_busy_at_change,
        gd5d4_g1_gs_gen_at_busy_zero,
        gd5d4_g1_gs_gen_at_handoff,
        gd5d4_g1_gs_busy_at_handoff,
        gd5d4_g1_mode4a_ms,
        gd5d4_g1_mode4a_gen,
        gd5d4_g1_menu_shown_ms,
        gd5d4_g1_menu_shown_gen,
        gd5d4_g1_menu_active_ms,
        gd5d4_g1_menu_active_gen,
        gd5d4_g1_menu_generation,
        gd5d4_g1_exit_ms,
        gd5d4_g1_exit_gen,
        dump_ms,
        dump_gen,
        gd5d4_g1_commit_count,
        gd5d4_g1_commit_dropped
    );

    my_fprintf(
        f,
        "GHOST03 AB "
        "seq_now=%08x "
        "clear(seq=%08x disp=%08x vis=%08x) "
        "begin(seq=%08x disp=%08x buf=%08x) "
        "pre(seq=%08x disp=%08x back=%08x) "
        "post(seq=%08x disp=%08x rc=%08x) "
        "flags=%08x\n",
        gd5d4_ghost03_present_seq_5d4,
        gd5d4_ghost03_clear_seq_5d4,
        gd5d4_ghost03_clear_disp_5d4,
        gd5d4_ghost03_clear_vis_5d4,
        gd5d4_ghost03_begin_seq_5d4,
        gd5d4_ghost03_begin_disp_5d4,
        gd5d4_ghost03_begin_buf_5d4,
        gd5d4_ghost03_pre_seq_5d4,
        gd5d4_ghost03_pre_disp_5d4,
        gd5d4_ghost03_pre_back_5d4,
        gd5d4_ghost03_post_seq_5d4,
        gd5d4_ghost03_post_disp_5d4,
        gd5d4_ghost03_post_rc_5d4,
        gd5d4_ghost03_flags_5d4
    );

    my_fprintf(
        f,
        "GHOST04 ORIGIN "
        "seq=%08x kind=%08x caller=%08x\n",
        gd5d4_ghost04_seq_5d4,
        gd5d4_ghost04_kind_5d4,
        gd5d4_ghost04_caller_5d4
    );


    uint32_t count =
        gd5d4_g1_commit_count;

    if (count > GD5D4_G1_MAX_COMMITS)
        count = GD5D4_G1_MAX_COMMITS;

    uint32_t prev =
        gd5d4_g1_entry_ms;

    for (
        uint32_t i = 0;
        i < count;
        i++
    )
    {
        uint32_t t =
            gd5d4_g1_commit_ms[i];

        uint32_t gen =
            gd5d4_g1_commit_gen[i];

        my_fprintf(
            f,
            "C%02x ms=%08x d_entry=%08x d_prev=%08x gen=%08x\n",
            i,
            t,
            t - gd5d4_g1_entry_ms,
            t - prev,
            gen
        );

        prev = t;
    }

    my_fprintf(
        f,
        "SLOTS mode4a=%08x menu_shown=%08x menu_active=%08x\n"
        "ARMS count=%08x dropped=%08x\n",
        gd5d4_g2_mode4a_slot,
        gd5d4_g2_menu_shown_slot,
        gd5d4_g2_menu_active_slot,
        gd5d4_g2_arm_count,
        gd5d4_g2_arm_dropped
    );

    uint32_t g2_count =
        gd5d4_g2_arm_count;

    if (g2_count > GD5D4_G2_MAX_ARMS)
        g2_count = GD5D4_G2_MAX_ARMS;

    for (
        uint32_t i = 0;
        i < g2_count;
        i++
    )
    {
        my_fprintf(
            f,
            "A%02x ms=%08x d_entry=%08x gen=%08x "
            "before=%08x after=%08x result=%08x\n",
            i,
            gd5d4_g2_arm_ms[i],
            gd5d4_g2_arm_ms[i] -
                gd5d4_g1_entry_ms,
            gd5d4_g2_arm_gen[i],
            gd5d4_g2_arm_before[i],
            gd5d4_g2_arm_after[i],
            gd5d4_g2_arm_result[i]
        );
    }

    my_fprintf(
        f,
        "G3 SERIAL enter=%08x lock=%08x render_ret=%08x "
        "return=%08x rc=%08x\n",
        gd5d4_g3_serial_enter_ms,
        gd5d4_g3_serial_lock_ms,
        gd5d4_g3_render_return_ms,
        gd5d4_g3_serial_return_ms,
        gd5d4_g3_serial_rc
    );

    my_fprintf(
        f,
        "G3 ZEBRA enter=%08x begin_done=%08x begin_rc=%08x "
        "pre_exec=%08x post_exec=%08x exec_rc=%08x\n",
        gd5d4_g3_zebra_enter_ms,
        gd5d4_g3_begin_done_ms,
        gd5d4_g3_begin_rc,
        gd5d4_g3_before_execute_ms,
        gd5d4_g3_after_execute_ms,
        gd5d4_g3_execute_rc
    );

    my_fprintf(
        f,
        "G3 MENU wait=%08x lock=%08x publish_ret=%08x "
        "unlock=%08x rc=%08x\n",
        gd5d4_g3_menu_wait_ms,
        gd5d4_g3_menu_lock_ms,
        gd5d4_g3_menu_publish_return_ms,
        gd5d4_g3_menu_unlock_ms,
        gd5d4_g3_menu_publish_rc
    );

    my_fprintf(
        f,
        "G4 CALLS count=%08x dropped=%08x\n",
        gd5d4_g4_count,
        gd5d4_g4_dropped
    );

    uint32_t g4_count =
        gd5d4_g4_count;

    if (g4_count > GD5D4_G4_MAX_RENDER_CALLS)
        g4_count =
            GD5D4_G4_MAX_RENDER_CALLS;

    for (
        uint32_t i = 0;
        i < g4_count;
        i++
    )
    {
        uint32_t enter =
            gd5d4_g4_enter_ms[i];

        uint32_t lock =
            gd5d4_g4_lock_ms[i];

        uint32_t render_ret =
            gd5d4_g4_render_ret_ms[i];

        uint32_t ret =
            gd5d4_g4_return_ms[i];

        my_fprintf(
            f,
            "R%02x "
            "enter=%08x d_entry=%08x "
            "lock=%08x wait=%08x "
            "render_ret=%08x work=%08x "
            "return=%08x total=%08x "
            "gen=%08x gui=%08x shown=%08x active=%08x "
            "rc=%08x\n",
            i,
            enter,
            enter - gd5d4_g1_entry_ms,
            lock,
            lock ? lock - enter : 0xFFFFFFFF,
            render_ret,
            (render_ret && lock)
                ? render_ret - lock
                : 0xFFFFFFFF,
            ret,
            ret ? ret - enter : 0xFFFFFFFF,
            gd5d4_g4_gen[i],
            gd5d4_g4_gui[i],
            gd5d4_g4_menu_shown[i],
            gd5d4_g4_menu_active[i],
            gd5d4_g4_rc[i]
        );

        my_fprintf(
            f,
            "P%02x "
            "bd=%08x prep=%08x scan=%08x "
            "x0=%08x x1=%08x "
            "fc=%08x ref=%08x cell=%08x pair=%08x "
            "ra=%08x rms=%08x\\n",
            i,
            gd5d4_g4_begin_done_ms[i],
            gd5d4_g4_prep_done_ms[i],
            gd5d4_g4_scan_done_ms[i],
            gd5d4_g4_pre_exec_ms[i],
            gd5d4_g4_post_exec_ms[i],
            gd5d4_g4_full_clear[i],
            gd5d4_g4_refined_cells[i],
            gd5d4_g4_changed_cells[i],
            gd5d4_g4_changed_pairs[i],
            gd5d4_g4_rearm_calls[i],
            gd5d4_g4_rearm_ms[i]
        );
    
        my_fprintf(
            f,
            "D%02x "
            "b0=%08x b1=%08x b2=%08x b3=%08x "
            "b4=%08x b5=%08x b6=%08x b7=%08x "
            "b8=%08x b9=%08x b10=%08x b11=%08x "
            "b12=%08x b13=%08x b14=%08x b15=%08x "
            "s0=%08x s1=%08x sx=%08x\\n",
            i,
            gd5d4_g4_scan_band_ms[i][0],
            gd5d4_g4_scan_band_ms[i][1],
            gd5d4_g4_scan_band_ms[i][2],
            gd5d4_g4_scan_band_ms[i][3],
            gd5d4_g4_scan_band_ms[i][4],
            gd5d4_g4_scan_band_ms[i][5],
            gd5d4_g4_scan_band_ms[i][6],
            gd5d4_g4_scan_band_ms[i][7],
            gd5d4_g4_scan_band_ms[i][8],
            gd5d4_g4_scan_band_ms[i][9],
            gd5d4_g4_scan_band_ms[i][10],
            gd5d4_g4_scan_band_ms[i][11],
            gd5d4_g4_scan_band_ms[i][12],
            gd5d4_g4_scan_band_ms[i][13],
            gd5d4_g4_scan_band_ms[i][14],
            gd5d4_g4_scan_band_ms[i][15],
            gd5d4_g4_sync0_ms[i],
            gd5d4_g4_sync1_ms[i],
            gd5d4_g4_ximr_ms[i]
        );
}

    FIO_CloseFile(f);

    gd5d4_g1_session = 0;

#endif /* R54 G1-only exporter */
}



static inline int
gd5d4_z31p_sem_valid(void)
{
    uint32_t sem =
        (uint32_t)gd5d4_z31p_commit_sem;

    return
        sem != 0 &&
        !(sem & 1);
}


static uint32_t
gd5d4_z31p_commit_callback(uint32_t arg)
{
    (void)arg;

    /*
     * Single writer: Canon callback context.
     * Worker is read-only.
     */
    gd5d4_z31p_commit_generation++;

    /*
     * GD-D6-ZEBRA31Y-G1-ENTRY-COMMIT-TIMELINE
     *
     * RAM only.
     * No FIO, XIMR, allocation or menu work from this callback.
     */
    if (gd5d4_g1_commit_capture)
    {
        uint32_t i =
            gd5d4_g1_commit_count;

        if (i < GD5D4_G1_MAX_COMMITS)
        {
            gd5d4_g1_commit_ms[i] =
                (uint32_t)get_ms_clock();

            gd5d4_g1_commit_gen[i] =
                gd5d4_z31p_commit_generation;

            gd5d4_g1_commit_count =
                i + 1;
        }
        else
        {
            gd5d4_g1_commit_dropped++;
        }
    }

    /*
     * DryOS give_semaphore() is explicitly documented
     * as interrupt-context safe.
     */
    if (gd5d4_z31p_sem_valid())
        give_semaphore(gd5d4_z31p_commit_sem);

    /*
     * FE1196F2 stores callback return value into +0x48.
     * Zero retires this one-shot.
     */
    return 0;
}


static int
gd5d4_z31p_arm_commit_callback(void)
{
    uint32_t base =
        DISP_VRAM_STRUCT_PTR;

    if (!base)
        return 0;

    volatile uint32_t *slot_cb =
        (volatile uint32_t *)
            (base + 0x48);

    volatile uint32_t *slot_arg =
        (volatile uint32_t *)
            (base + 0x4C);

    const uint32_t our_cb =
        (uint32_t)
            gd5d4_z31p_commit_callback;

    /*
     * G2:
     * take timestamp outside the IRQ/FIQ critical section.
     */
    uint32_t g2_ms =
        gd5d4_g1_commit_capture
            ? (uint32_t)get_ms_clock()
            : 0;

    uint32_t old_irq =
        cli();

    uint32_t g2_before =
        *slot_cb;

    /*
     * result:
     *
     *   1 = our callback was already installed
     *   2 = empty slot; installed our callback now
     *   3 = slot occupied by another callback
     */
    uint32_t g2_result = 3;

    int armed = 0;

    if (*slot_cb == our_cb)
    {
        armed = 1;
        g2_result = 1;
    }
    else if (*slot_cb == 0)
    {
        *slot_arg = 0;
        *slot_cb = our_cb;

        armed = 1;
        g2_result = 2;
    }

    uint32_t g2_after =
        *slot_cb;

    /*
     * RAM-only transition trace.
     */
    if (gd5d4_g1_commit_capture)
    {
        uint32_t i =
            gd5d4_g2_arm_count;

        if (i < GD5D4_G2_MAX_ARMS)
        {
            gd5d4_g2_arm_ms[i] =
                g2_ms;

            gd5d4_g2_arm_gen[i] =
                gd5d4_z31p_commit_generation;

            gd5d4_g2_arm_before[i] =
                g2_before;

            gd5d4_g2_arm_after[i] =
                g2_after;

            gd5d4_g2_arm_result[i] =
                g2_result;

            gd5d4_g2_arm_count =
                i + 1;
        }
        else
        {
            gd5d4_g2_arm_dropped++;
        }
    }

    sei(old_irq);

    return armed;
}


/*
 * GD-D6-ZEBRA31Y-G6E-EARLY-ONESHOT-REARM
 *
 * G6D HW trace showed that the long first entry-bridge render
 * prevents the worker from rearming Canon's one-shot until that
 * render has completed.
 *
 * Rearm before rendering, but ONLY during the strict Z31Y entry
 * bridge.
 *
 * Callback context remains state-only:
 * generation++ and give_semaphore().
 *
 * If Canon owns +0x48, gd5d4_z31p_arm_commit_callback() simply
 * refuses to replace it, preserving the existing safety rule.
 */
static const char
gd5d4_z31y_g6e_build_marker[]
__attribute__((used)) =
    "Z31Y-G6E";


/*
 * GD-D6-ZEBRA31Y-G6F-OPPORTUNISTIC-REARM
 *
 * Return whether our callback is now installed/already installed.
 * A Canon-owned slot still returns false and is never replaced.
 */
static inline int
gd5d4_z31y_g6e_early_rearm(void)
{
    if (
        !gd5d4_z31y_late_handoff_inhibit &&
        gd5d4_z31y_transition_bridge_active &&
        gd5d4_layer1_menu_entry_pending &&
        !gd5d4_z31y_menu_active &&
        test147_5d4_gdraw_active &&
        (
            CURRENT_GUI_MODE == 0 ||
            CURRENT_GUI_MODE == 0x4A
        )
    )
    {
        return
            gd5d4_z31p_arm_commit_callback();
    }

    return 0;
}


/*
 * GD-D6-ZEBRA19-DIRTYRUN
 *
 * Store horizontal Zebra runs instead of every 4x2 block.
 */
#define GD5D4_Z19_MAX_RUNS 8192

struct gd5d4_z19_run
{
    uint8_t y2;
    uint8_t x0;
    uint8_t x1;
};

#define GD5D4_Z29A_MASK_W 180
#define GD5D4_Z29A_MASK_H 80

struct gd5d4_z19_state
{
    uint32_t *dst;
    struct gd5d4_z19_run runs[GD5D4_Z19_MAX_RUNS];
    uint32_t count;
    int full_clear;

    /*
     * GD-D6-ZEBRA29A-DELTA-CELL
     *
     * Exact Zebra classification already stored in THIS XIMR
     * backbuffer:
     *
     *   0 = transparent
     *   1 = overexposure / red
     *   2 = underexposure / blue
     *
     * The state belongs to the physical backbuffer, not to the
     * currently visible frame.
     */
    uint8_t delta_state
        [GD5D4_Z29A_MASK_H]
        [GD5D4_Z29A_MASK_W];

    int delta_valid;

    /*
     * GD-D6-ZEBRA31S-READY-FULLFRAME-DELTA
     *
     * Exact ON/OFF state already represented in this XIMR surface.
     * One byte per logical 4x2 cell.
     */
    uint8_t z31s_delta[240][180];
    int z31s_delta_valid;

    /*
     * Z31Y-B:
     * ML-menu generation currently represented by this
     * dedicated XIMR surface.
     */
    uint32_t z31y_menu_generation;
    int md24_step;

};

static struct gd5d4_z19_state gd5d4_z19_a;
static struct gd5d4_z19_state gd5d4_z19_b;
static volatile int gd5d4_z19_reset = 1;


/*
 * GHOST09A:
 * authoritative end of LV -> ML ENTRY.
 *
 * Called only after the real ML layer1 present succeeded.
 * Preserve the Z29B invalidation that previously happened
 * later from polling.
 */
void
gd5d4_z31y_menu_entry_committed(void)
{
    if (!gd5d4_layer1_menu_entry_pending)
        return;

    gd5d4_z19_reset = 1;

    gd5d4_layer1_menu_entry_pending = 0;
    gd5d4_z31y_late_handoff_inhibit = 0;
}


/*
 * GHOST09A:
 * physical root DELETE starts ML -> LV EXIT.
 *
 * Do not start the alpha ramp yet: ML is still visible.
 * Zebra starts at 25% only when menu visibility really drops.
 */
/* GHOST10Q: two bounded scalar snapshots, no new trace arrays.
 * Stages1 handler arrival,2 reject ENTRY,3 reject EXIT,4 gates passed.
 * Flags: bit0 LV,1 menu shown,2 menu active,3 entry pending,4 exit pending,
 * 5 paused,6 display on,7 bridge,8 late inhibit,9 dedicated layer active.
 * Worker flags bit0 owned,bit1 safe; ms is heartbeat, not task liveness proof.
 * GUI input is sole writer. Sequence prevents dumping partial input records.
 */
struct gd5d4_g10q_snapshot
{
    uint32_t ms, stage, flags, gui, gui_state, worker_ms, worker_flags;
    uint32_t gen, ready, active, job_ready;
};
static volatile struct gd5d4_g10q_snapshot gd5d4_g10q_last, gd5d4_g10q_rejected;
static volatile uint32_t gd5d4_g10q_seq, gd5d4_g10q_rejects;
static uint32_t gd5d4_g10q_dump_seq;
static volatile uint32_t gd5d4_g10q_worker_ms, gd5d4_g10q_worker_flags;
static const char gd5d4_g10q_marker[] __attribute__((used)) =
    "GHOST10Q-DELETE-REJECTION-SNAPSHOT";
void gd5d4_g10q_delete_snapshot(uint32_t stage)
{
    struct gd5d4_g10q_snapshot d;
    d.ms = (uint32_t)get_ms_clock(); d.stage = stage;
    d.flags = (lv_5d4 ? 1U : 0U) | (gui_menu_shown() ? 2U : 0U) |
        (gd5d4_z31y_menu_active ? 4U : 0U) |
        (gd5d4_layer1_menu_entry_pending ? 8U : 0U) |
        (gd5d4_z31y_exit_pending ? 16U : 0U) | (lv_paused ? 32U : 0U) |
        (DISPLAY_IS_ON ? 64U : 0U) |
        (gd5d4_z31y_transition_bridge_active ? 128U : 0U) |
        (gd5d4_z31y_late_handoff_inhibit ? 256U : 0U) |
        (test147_5d4_gdraw_active ? 512U : 0U);
    d.gui = CURRENT_GUI_MODE; d.gui_state = gui_state;
    d.worker_ms = gd5d4_g10q_worker_ms;
    d.worker_flags = gd5d4_g10q_worker_flags;
    d.gen = gd5d4_z31p_commit_generation;
    d.ready = DV_VRAM_READY; d.active = DV_VRAM_ACTIVE;
    d.job_ready = job_state_ready_to_take_pic();
    gd5d4_g10q_seq++;
    gd5d4_g10q_last = d;
    if (stage == 2U || stage == 3U)
    {
        gd5d4_g10q_rejected = d;
        gd5d4_g10q_rejects++;
    }
    gd5d4_g10q_seq++;
}
static void gd5d4_g10q_dump_if_quiet(void)
{
    if (!GD5D4_G10R_DIAG_FIO) return;

    uint32_t seq = gd5d4_g10q_seq;
    if (!seq || (seq & 1U) || seq == gd5d4_g10q_dump_seq ||
        (uint32_t)((uint32_t)get_ms_clock() - gd5d4_g10q_last.ms) < 3000U ||
        !lv_5d4 || !DISPLAY_IS_ON || gui_menu_shown() ||
        gd5d4_z31y_menu_active || gd5d4_z31y_exit_pending ||
        CURRENT_GUI_MODE != 0 || gd5d4_g10m_window_active())
        return;
    struct gd5d4_g10q_snapshot last = gd5d4_g10q_last;
    struct gd5d4_g10q_snapshot rejected = gd5d4_g10q_rejected;
    uint32_t rejects = gd5d4_g10q_rejects;
    if (seq != gd5d4_g10q_seq) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/Z31YG4.TXT");
    if (!f) return;
    my_fprintf(f, "GHOST10Q-DELETE-REJECTION-SNAPSHOT seq=%08x rejects=%08x dump_ms=%08x\n",
        seq, rejects, (uint32_t)get_ms_clock());
    for (unsigned i = 0; i < 2; i++)
    {
        struct gd5d4_g10q_snapshot *d = i ? &rejected : &last;
        my_fprintf(f, "GHOST10Q kind=%08x ms=%08x stage=%08x flags=%08x gui=%08x state=%08x worker_ms=%08x worker_flags=%08x gen=%08x ready=%08x active=%08x job=%08x\n",
            i, d->ms, d->stage, d->flags, d->gui, d->gui_state,
            d->worker_ms, d->worker_flags, d->gen, d->ready, d->active, d->job_ready);
    }
    FIO_CloseFile(f);
    gd5d4_g10q_dump_seq = seq;
}

static void
gd5d4_g10c_write_exit_diag(const char *reason)
{
    if (!GD5D4_G10R_DIAG_FIO) return;

    FILE *f =
        FIO_CreateFileOrAppend(
            "ML/LOGS/Z31YG4.TXT"
        );

    if (!f)
        return;

    uint32_t now =
        (uint32_t)get_ms_clock();

    my_fprintf(
        f,
        "GHOST10C %-14s "
        "arm=%08x drop=%08x safe=%08x clear=%08x "
        "zebra=%08x release=%08x blocked=%08x now=%08x "
        "fade_rc=%08x pending=%08x step=%08x clearflag=%08x "
        "alpha=%08x gui=%08x shown=%08x menuactive=%08x "
        "entrypend=%08x layer1=%08x lv=%08x\\n",
        reason,
        gd5d4_g10c_exit_arm_ms,
        gd5d4_g10c_menu_drop_ms,
        gd5d4_g10c_safe_lv_ms,
        gd5d4_g10c_clear_ms,
        gd5d4_g10c_postexit_zebra_ms,
        gd5d4_g10c_release_ms,
        gd5d4_g10c_blocked_ms,
        now,
        (uint32_t)gd5d4_g10c_fade_rc,
        (uint32_t)gd5d4_z31y_exit_pending,
        (uint32_t)gd5d4_z31y_exit_fade_step,
        (uint32_t)gd5d4_z31y_exit_buffers_cleared,
        (uint32_t)gd5d4_fad05_alpha_scale_5d4,
        (uint32_t)CURRENT_GUI_MODE,
        (uint32_t)(gui_menu_shown() ? 1 : 0),
        (uint32_t)gd5d4_z31y_menu_active,
        (uint32_t)gd5d4_layer1_menu_entry_pending,
        (uint32_t)test147_5d4_gdraw_active,
        (uint32_t)(lv_5d4 ? 1 : 0)
    );

    my_fprintf(f,
        "\nGHOST10F-LIVE-FRAME-EXIT-FADE arm=%08x attempts=%08x "
        "request=%08x lock=%08x clear0=%08x clear1=%08x first25=%08x "
        "a50_0=%08x a50_1=%08x a75_0=%08x a75_1=%08x "
        "a100_0=%08x a100_1=%08x release=%08x rc=%08x\n",
        gd5d4_g10c_exit_arm_ms, gd5d4_g10e_attempts,
        gd5d4_g10e_phase[0], gd5d4_g10e_phase[1],
        gd5d4_g10e_phase[2], gd5d4_g10e_phase[3], gd5d4_g10e_phase[4],
        gd5d4_g10e_phase[5], gd5d4_g10e_phase[6],
        gd5d4_g10e_phase[7], gd5d4_g10e_phase[8],
        gd5d4_g10e_phase[9], gd5d4_g10e_phase[10],
        gd5d4_g10c_release_ms, (uint32_t)gd5d4_g10c_fade_rc);
    uint32_t g10g_n = gd5d4_g10g_count;
    if (g10g_n > GD5D4_G10G_MAX)
        g10g_n = GD5D4_G10G_MAX;
    my_fprintf(f, "GHOST10Q-DELETE-REJECTION-SNAPSHOT arm=%08x count=%08x dropped=%08x\n",
        gd5d4_g10c_exit_arm_ms, g10g_n, gd5d4_g10g_dropped);
    for (uint32_t i = 0; i < g10g_n; i++)
    {
        volatile struct gd5d4_g10g_record *d = &gd5d4_g10g_rows[i];
        my_fprintf(f,
            "GHOST10G row=%08x step=%08x req=%08x lock=%08x src=%08x scan=%08x "
            "x0=%08x x1=%08x rr=%08x ret=%08x r0=%08x a0=%08x g0=%08x "
            "r1=%08x a1=%08x g1=%08x yuv=%08x rc=%08x\n",
            i, d->step, d->request, d->lock, d->source, d->scan,
            d->exec0, d->exec1, d->render_ret, d->ret,
            d->ready0, d->active0, d->gen0,
            d->ready1, d->active1, d->gen1, d->source_addr, d->rc);
    }
    my_fprintf(f, "GHOST10M post_start=%08x window_ms=%08x\n",
        gd5d4_g10m_post_ms, GD5D4_G10M_WINDOW_MS);
    my_fprintf(f, "GHOST10P active_ms=%08x sample_ms=%08x post_event_codes=13,22\n",
        GD5D4_G10P_ACTIVE_MS, GD5D4_G10P_SAMPLE_MS);
    uint32_t n = gd5d4_g10j_count;
    if (n > GD5D4_G10J_MAX) n = GD5D4_G10J_MAX;
    my_fprintf(f, "GHOST10J events=%08x dropped=%08x\n", n, gd5d4_g10j_dropped);
    for (uint32_t i = 0; i < n; i++)
    {
        volatile struct gd5d4_g10j_event *e = &gd5d4_g10j_events[i];
        my_fprintf(f, "GHOST10J event=%08x ms=%08x step=%08x code=%08x data=%08x\n",
            i, e->ms, e->step, e->code, e->data);
    }
    FIO_CloseFile(f);
}


static void
gd5d4_g10c_dump_exit_diag_if_complete(int safe_lv)
{
    if (
        !safe_lv ||
        !gd5d4_g10c_exit_arm_ms ||
        gd5d4_z31y_exit_pending ||
        !gd5d4_g10c_release_ms ||
        gd5d4_g10c_complete_dumped
    )
        return;

    gd5d4_g10c_complete_dumped = 1;

    gd5d4_g10c_write_exit_diag(
        "COMPLETE"
    );
}


void
gd5d4_g10c_dump_exit_diag_if_blocked(void)
{
    if (
        !gd5d4_z31y_exit_pending ||
        gd5d4_g10c_blocked_dumped
    )
        return;

    uint32_t now =
        (uint32_t)get_ms_clock();

    /*
     * Never perform FIO during the expected short fade/teardown.
     *
     * If ARM was somehow never recorded, dump immediately because
     * that itself is an important inconsistent state.
     */
    if (
        gd5d4_g10c_exit_arm_ms &&
        (uint32_t)(
            now - gd5d4_g10c_exit_arm_ms
        ) < 300U
    )
        return;

    gd5d4_g10c_blocked_ms = now;
    gd5d4_g10c_blocked_dumped = 1;

    gd5d4_g10c_write_exit_diag(
        "BLOCKED_DELETE"
    );
}


void
gd5d4_z31y_menu_exit_arm(void)
{
    /* GRAPHS08: an explicit root CLOSE supersedes unfinished ENTRY.
     * Caller is menu.c's physical root DELETE with menu_shown true.
     * Retire it under the render lock before arming the EXIT transaction.
     */
    BMP_LOCK(
        if (gui_menu_shown() && gd5d4_layer1_menu_entry_pending)
        {
            gd5d4_layer1_menu_entry_pending = 0;
            gd5d4_z31y_late_handoff_inhibit = 0;
            gd5d4_z31y_transition_bridge_active = 0;
            gd5d4_z19_reset = 1;
        }
    )

    if (gd5d4_z31y_exit_pending)
        return;

    gd5d4_g10c_exit_arm_ms =
        (uint32_t)get_ms_clock();

    for (unsigned i = 0; i < 11; i++)
        gd5d4_g10e_phase[i] = 0;
    gd5d4_g10e_attempts = 0;
    gd5d4_g10m_post_ms = 0;
    gd5d4_g10p_sample_ms = 0;
    gd5d4_g10j_count = 0;
    gd5d4_g10j_dropped = 0;
    gd5d4_g10g_count = 0;
    gd5d4_g10g_dropped = 0;
    gd5d4_g10c_menu_drop_ms = 0;
    gd5d4_g10c_safe_lv_ms = 0;
    gd5d4_g10c_clear_ms = 0;
    gd5d4_g10c_postexit_zebra_ms = 0;
    gd5d4_g10c_release_ms = 0;
    gd5d4_g10c_blocked_ms = 0;

    gd5d4_g10c_fade_rc = 0x7fffffff;
    gd5d4_g10c_complete_dumped = 0;
    gd5d4_g10c_blocked_dumped = 0;

    gd5d4_z31y_exit_pending = 1;
    gd5d4_z31y_exit_fade_step = 0;
    gd5d4_z31y_exit_buffers_cleared = 0;
}


/*
 * Advance only after one successful Zebra XIMR execute.
 *
 * step 1 frame was 25%  -> next frame 50%
 * step 2 frame was 50%  -> next frame 75%
 * step 3 frame was 75%  -> next frame 100%
 * step 4 frame was 100% -> EXIT transaction complete
 */
/*
 * GHOST10F-LIVE-FRAME-EXIT-FADE
 * Advance on successful freshly analysed/rendered frames, without sleeping
 * or scaling the old surface. Invalid steps retain the GHOST10D latch.
 */
static const char gd5d4_g10f_build_marker[] __attribute__((used)) =
    "GHOST10F-LIVE-FRAME-EXIT-FADE";
/* GHOST10U: each successful freshly analysed execute advances one level.
 * Invalid/mismatched states retain the single-flight latch. No sleeps or FIO.
 * GRAPHS12: all four exit fade frames64/128/192/255 useREADY.
 */
static const char gd5d4_g11c_marker[] __attribute__((used)) =
    "GHOST11C-DYNAMIC-FEATURE-EXIT";
static const char gd5d4_g11b_marker[] __attribute__((used)) =
    "GHOST11B-GRAPH-CADENCE-MENU";
static const char gd5d4_g11a_marker[] __attribute__((used)) =
    "GHOST11A-GLOBALDRAW-GRAPH-LIFECYCLE";
static const char gd5d4_g10u_marker[] __attribute__((used)) =
    "GHOST10U-FRESH-FRAME-EXIT-FADE";
static void
 gd5d4_z31y_exit_fade_presented(void)
{
    if (!gd5d4_z31y_exit_pending ||
        !gd5d4_z31y_exit_buffers_cleared || gd5d4_z31y_menu_active)
        return;
    unsigned int step = gd5d4_z31y_exit_fade_step;
    if (step < 1U || step > 4U) return;
    unsigned int expected = step == 4U ? 255U : step * 64U;
    if (gd5d4_fad05_alpha_scale_5d4 != expected) return;
    gd5d4_g10c_fade_rc = 0;
    if (step < 4U)
    {
        gd5d4_z31y_exit_fade_step = step + 1U;
        gd5d4_fad05_alpha_scale_5d4 = step == 3U ? 255U : (step + 1U) * 64U;
        return;
    }
    gd5d4_fad05_alpha_scale_5d4 = 255U;
    gd5d4_z31y_exit_fade_step = 0;
    gd5d4_z31y_exit_buffers_cleared = 0;
    gd5d4_g10m_post_ms = (uint32_t)get_ms_clock();
    gd5d4_z31y_exit_pending = 0;
}

static const char
gd5d4_z21a_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA21A-COLORONLY-STORES";


static const char
gd5d4_z22a_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA22B-SPARSE-Y6";

static const char
gd5d4_z23a_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA23A-HOST-GUI-RELEASE";

static const char
gd5d4_z24a_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA24A-LUMA-RANGE-CAL";

static const char
gd5d4_z24b_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA24B-FAST-NONLV-RELEASE";

static const char
gd5d4_z24c_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA24C-FAST-LV-ARM";

static const char
gd5d4_z25a_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA25A-SEAMLESS-MENU-HANDOFF";

static const char
gd5d4_z25c_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA25C-GLOBALDRAW-REENABLE";


static const char
gd5d4_z25d_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA25D-REMOVE-STALE-LV-WARNING";


static const char
gd5d4_z25e_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA25E-5D4-DEPENDENCY";


static const char
gd5d4_z26b_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA26B-WHEEL1TO1";


static const char
gd5d4_z26e_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA26E-XIMR-REASSERT-CLEAR-BOTH";


static const char
gd5d4_z26f_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA26F-FULL-LAYER1-REASSERT";


static const char
gd5d4_z26v_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA26V-LUMA-THRESHOLD-UNIFY";


static const char
gd5d4_z26w_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA26W-100PCT-Y245";


static const char
gd5d4_z26x_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA26X-HIGHLIGHT-CURVE";


static const char
gd5d4_z26y_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA26Y-SUBMENU-CALIBRATED-Y";


static const char
gd5d4_z26y_r3_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA26Y-R3-MENU-VARARG-PAD";


static const char
gd5d4_z27b_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA27B-COMBINED-SPARSE-Y6";


static const char
gd5d4_z27d_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA27D-WAVEFORM-LIFECYCLE-GUARD";

static const char
gd5d4_z27e_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA27E-SMALL-WAVEFORM-SPLIT-CADENCE";

static const char
gd5d4_z27f_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA27F-LOWPRIO-WAVEFORM-CACHE";

static const char
gd5d4_z27g_r2_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA27G-R2-HISTOGRAM-SPLIT-CADENCE";

static const char
gd5d4_z27g_r3_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA27G-R3-HISTOGRAM-CONDITIONAL-CLEAR";

static const char
gd5d4_z27g_r4_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA27G-R4-HISTOGRAM-ANALYSIS-ONLY";

static const char
gd5d4_z27g_r5_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA27G-R5-HISTOGRAM-PRERENDER-TILE";

static const char
gd5d4_z27h_a_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA27H-A-COMBINED-GRAPH-CACHE";

static const char
gd5d4_z27i_a_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA27I-A-LARGE-WAVEFORM-FASTPATH";

static const char
gd5d4_z27j_a_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA27J-A-FULLSCREEN-XIMR";

static const char
gd5d4_z27k_a_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA27K-A-LARGE-HISTOGRAM";

static const char
gd5d4_z28b_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA28B-CLASSIC-DIAGONAL";

static const char
gd5d4_z28d_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA28D-CLASSIC-Y6-ANALYSIS";

static const char
gd5d4_z29a_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA29A-DELTA-CELL";

static const char
gd5d4_z29b_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA29B-DELTA-LIFECYCLE";

static const char
gd5d4_z29j_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA29J-MAP900-ALPHA60";

static const char
gd5d4_z29k_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA29K-SPARSE-DIAGONAL";

static const char
gd5d4_z29l_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA29L-ALPHA85";

static const char
gd5d4_z29m_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA29M-CONTINUOUS-FEATHER-ALPHA93";

static const char
gd5d4_z29n_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA29N-MID-SPACING-HYSTERESIS";


static const char
gd5d4_z29r_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA29R-BOTH-BLUE";


static const char
gd5d4_z29t_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA29T-ACTIVE-DIRECT";


static const char
gd5d4_z31a_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31A-NATIVE-LUMA-PORT";


static const char
gd5d4_z31b_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31B-LOW-LOAD-STRIP";


static const char
gd5d4_z31d_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31D-VISIBLE-INPLACE";


static const char
gd5d4_z31e_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31E-VISIBLE-EXECUTE-ONLY";


static const char
gd5d4_z31f_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31F-WIDE-STRIP";


static const char
gd5d4_z31g_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31G-R2-MAP900";


static const char
gd5d4_z31h_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31H-READY-ACTIVE-DUAL";


static const char
gd5d4_z31i_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA31I-READY-ACTIVE-HIGHCONTRAST";


static const char
gd5d4_z26j_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA26J-CANON-OVERLAY-GATING";


static const char
gd5d4_z26k_build_marker[]
__attribute__((unused)) /* FOCUS01: historical source-only marker. */ =
    "GD-D6-ZEBRA26K-PROP-LV-OUTPUT-READ-FIX";





static struct gd5d4_z19_state *
gd5d4_z19_select(uint32_t *dst)
{
    if (gd5d4_z19_reset)
    {
        memset(&gd5d4_z19_a, 0, sizeof(gd5d4_z19_a));
        memset(&gd5d4_z19_b, 0, sizeof(gd5d4_z19_b));

        gd5d4_z19_a.full_clear = 1;
        gd5d4_z19_b.full_clear = 1;

        gd5d4_z19_reset = 0;
    }

    if (gd5d4_z19_a.dst == dst)
        return &gd5d4_z19_a;

    if (gd5d4_z19_b.dst == dst)
        return &gd5d4_z19_b;

    if (!gd5d4_z19_a.dst)
    {
        gd5d4_z19_a.dst = dst;
        gd5d4_z19_a.full_clear = 1;
        return &gd5d4_z19_a;
    }

    if (!gd5d4_z19_b.dst)
    {
        gd5d4_z19_b.dst = dst;
        gd5d4_z19_b.full_clear = 1;
        return &gd5d4_z19_b;
    }

    gd5d4_z19_reset = 1;
    return gd5d4_z19_select(dst);
}


static void
gd5d4_z19_add_run(
    struct gd5d4_z19_state *st,
    int y,
    int x0,
    int x1
)
{
    if (!st || st->full_clear || x1 <= x0)
        return;

    if (st->count >= GD5D4_Z19_MAX_RUNS)
    {
        st->count = 0;
        st->full_clear = 1;
        return;
    }

    struct gd5d4_z19_run *r =
        &st->runs[st->count++];

    r->y2 = (uint8_t)(y >> 1);
    r->x0 = (uint8_t)x0;
    r->x1 = (uint8_t)x1;
}



/*
 * GD-D6-GDCORE1
 *
 * Generic 5D4 indexed -> dedicated RGBA layer1 publisher.
 *
 * Caller owns BMP_LOCK and supplies ML's normal indexed
 * 720x480 surface. Canon layer0 is never modified.
 */
static inline uint32_t gd5d4_graph_fade_rgba(uint32_t px)
{
    unsigned int scale = gd5d4_fad05_alpha_scale_5d4;
    if (scale >= 255U) return px;
    return (px & 0x00ffffffU) | ((((px >> 24) * scale + 127U) / 255U) << 24);
}
static int gd5d4_graph_entry_allowed(void)
{
    return !gd5d4_z31y_late_handoff_inhibit &&
        (gd5d4_z31y_transition_bridge_active || gd5d4_g10t_entry_render);
}

static int
gd5d4_publish_indexed_layer1_locked(uint8_t *src)
{
    if (!src)
        return -1;

    if (gd5d4_layer1_menu_entry_pending && !gd5d4_graph_entry_allowed())
        return -20;

    uint32_t *dst = 0;
    uint32_t pitch = 0;
    uint32_t ox = 0;
    uint32_t oy = 0;

    int rc =
        test149_5d4_gdraw_begin_rgba(
            &dst,
            &pitch,
            &ox,
            &oy
        );

    if (rc != 0 || !dst)
        return rc ? rc : -1;

    for (uint32_t y = 0; y < 480; y++)
    {
        uint8_t *in =
            src + BM(0, y);

        uint32_t *out =
            dst + (oy + y) * pitch + ox;

        for (uint32_t x = 0; x < 720; x++)
            out[x] = gd5d4_graph_fade_rgba(indexed2rgb(in[x]));
    }

    /*
     * DELETE may arrive while the frame is being converted.
     * Never commit a late Global Draw frame after ownership has
     * synchronously moved to the ML-menu lifecycle.
     */
    if (gd5d4_layer1_menu_entry_pending && !gd5d4_graph_entry_allowed())
        return -20;

    return test149_5d4_gdraw_present_rgba();
}


/*
 * Current GDCORE1 renderer.
 *
 * Histogram remains the only enabled real Global Draw feature.
 * Rendering policy and 10 Hz task timing are intentionally
 * unchanged from hardware-validated HIST3G.
 */
/*
 * GD-D6-ZEBRA1-LUMA
 *
 * 5D4-safe Zebra renderer for GDCORE1.
 *
 * Reads Canon YUV using the existing BM->LV mapping, but writes
 * only into the isolated ML indexed framebuffer supplied by the
 * GDCORE renderer.
 *
 * Deliberately does NOT use:
 * - bmp_vram_real()
 * - bvram_mirror
 * - DIGIC_ZEBRA_REGISTER
 * - legacy draw_zebras()/draw_zebra_and_focus()
 *
 * First hardware test supports Luma Zebra only.
 */
#ifdef FEATURE_ZEBRA
/*
 * GD-D6-ZEBRA29J-MAP900-ALPHA60
 *
 * Correct per-pixel UYVY luminance selection.
 */
static inline int
gd5d4_z29j_luma_at(
    const uint32_t *row,
    int lv_x
)
{
    const uint32_t uyvy =
        row[lv_x >> 1];

    return
        (uyvy >> ((lv_x & 1) ? 24 : 8)) &
        0xFF;
}


/*
 * Z29J diagnostic Zebra opacity.
 *
 * indexed2rgb() returns RGBA with A=0xFF.
 * Preserve RGB and use approximately 93% source alpha.
 */
#define GD5D4_Z29J_ZEBRA_ALPHA 0xED

static inline uint32_t
gd5d4_z29j_apply_alpha(uint32_t rgba)
{
    return
        (rgba & 0x00FFFFFF) |
        ((uint32_t)GD5D4_Z29J_ZEBRA_ALPHA << 24);
}


static void
gd5d4_draw_zebra_luma_locked(uint8_t *dst)
{
    if (!dst)
        return;

    if (!zebra_draw)
        return;

    if (zebra_colorspace != 0)
        return;

    if (!lv_luma_is_accurate())
        return;

    if (!(zebra_rec || NOT_RECORDING))
        return;

    struct vram_info *lv_info = get_yuv422_vram();

    if (!lv_info || !lv_info->vram)
        return;

    uint8_t *lvram = lv_info->vram;

    const int zlh =
        gd5d4_zebra_luma_hi_from_percent(
            zebra_level_hi
        );

    const int zll =
        gd5d4_zebra_luma_lo_from_percent(
            zebra_level_lo
        );

    /*
     * Keep the first test independent from legacy `lv`-based
     * get_y_skip_offset_for_overlays().
     *
     * Use the complete logical ML overlay area.
     */
    /*
     * GD-D6-ZEBRA28B-CLASSIC-DIAGONAL
     *
     * Restore the classic Magic Lantern Zebra density.
     *
     * zebra_color_word_row() supplies the native four-row diagonal
     * phase:
     *
     *   row 0: CC..
     *   row 1: .CC.
     *   row 2: ..CC
     *   row 3: C..C
     *
     * Process every 2-row pair exactly like the legacy Luma Zebra.
     * Threshold mapping, YUV mapping and publisher are unchanged.
     */
    for (int y = os.y0;
         y < os.y_max - 1;
         y += 2)
    {
        const uint32_t gd5d4_z_over0 =
            zebra_color_word_row(COLOR_RED, y);

        const uint32_t gd5d4_z_under0 =
            zebra_color_word_row(COLOR_BLUE, y);

        const uint32_t gd5d4_z_over1 =
            zebra_color_word_row(COLOR_RED, y + 1);

        const uint32_t gd5d4_z_under1 =
            zebra_color_word_row(COLOR_BLUE, y + 1);

        uint32_t *v_row =
            (uint32_t *)(lvram + BM2LV_R(y));

        uint32_t *b_row =
            (uint32_t *)(dst + BM_R(y));

        uint32_t *b_row2 =
            (uint32_t *)(dst + BM_R(y + 1));

        for (int x = os.x0;
             x < os.x_max;
             x += 4)
        {
            /*
             * GD-D6-ZEBRA2-MAP920:
             * TEST122 observed a 928-pixel row pitch, but the
             * active image was suspected to be about 920 pixels.
             *
             * Probe horizontal active width locally without
             * changing the global BM2LV mapping.
             */
            const int gd5d4_lv_x =
                (x * 900) / 720;

            const int Y =
                gd5d4_z29j_luma_at(
                    v_row,
                    gd5d4_lv_x
                );

            uint32_t c1 = 0;
            uint32_t c2 = 0;

            if (zebra_level_hi <= 100 &&
                unlikely(Y > zlh))
            {
                c1 = gd5d4_z_over0;
                c2 = gd5d4_z_over1;
            }
            else if (zebra_level_lo > 0 &&
                     unlikely(Y < zll))
            {
                c1 = gd5d4_z_under0;
                c2 = gd5d4_z_under1;
            }

            b_row[x >> 2] = c1;
            b_row2[x >> 2] = c2;
        }
    }
}
#endif


#ifdef FEATURE_WAVEFORM
/*
 * Z27E direct-RGBA Small Waveform compositor.
 *
 * Geometry matches the hardware-tested Z27D Small Waveform:
 * x=360, y=80, logical source 180x120, displayed height 54.
 */
static void
gd5d4_clear_small_waveform_rgba_region(
    uint32_t *dst,
    uint32_t pitch,
    uint32_t ox,
    uint32_t oy
)
{
    if (!dst)
        return;

    const int x0 = 359;
    const int y0 = 79;
    const int w = 182;
    const int h = 56;

    for (int y = 0; y < h; y++)
    {
        memset(
            dst + (oy + y0 + y) * pitch + ox + x0,
            0,
            w * sizeof(uint32_t)
        );
    }
}


/* WAVEFORM03: one palette for all Waveform sizes, under BMP_LOCK. */
static uint32_t gd5d4_waveform_rgba_lut[256];
static int gd5d4_waveform_rgba_ready;
static void gd5d4_waveform_palette_init(void)
{
    if (gd5d4_waveform_rgba_ready) return;
    for (int i = 0; i < 256; i++) gd5d4_waveform_rgba_lut[i] = indexed2rgb(i);
    gd5d4_waveform_rgba_ready = 1;
}

static void
gd5d4_draw_small_waveform_rgba_cached(
    uint32_t *dst,
    uint32_t pitch,
    uint32_t ox,
    uint32_t oy
)
{
    if (!dst)
        return;

    if (!waveform_draw || waveform_size != 0)
        return;

    int cache_index =
        gd5d4_waveform_cache_index;

    if (cache_index < 0 || !gd5d4_waveform_cache)
        return;

    const uint8_t *wf =
        gd5d4_waveform_cache[cache_index];

    /*
     * Convert indexed ML palette entries once.
     * This avoids thousands of indexed2rgb() calls per Zebra frame.
     */
    gd5d4_waveform_palette_init();


    const int x_origin = 360;
    const int y_origin = 80;
    const int height = 54;

    /*
     * Reproduce waveform_draw_image() for WAVEFORM_FACTOR == 1.
     * The cached analysis changes at low cadence; composition onto
     * the current Zebra frame is cheap and READY-driven.
     */
    for (int y = WAVEFORM_HEIGHT - 1; y >= 0; y--)
    {
        int y_bmp =
            y_origin +
            y * height / WAVEFORM_HEIGHT;

        if (y_bmp < 0 || y_bmp >= 480)
            continue;

        /* GRAPHS09: descending y overwrites earlier rows mapped to the
         * same output line. Render only the final owner, pixel-identically.
         */
        if (y > 0 && (y - 1) * height / WAVEFORM_HEIGHT ==
            y * height / WAVEFORM_HEIGHT)
            continue;

        uint32_t *out =
            dst +
            (oy + y_bmp) * pitch +
            ox +
            x_origin;

        for (int x = 0; x < WAVEFORM_WIDTH; x++)
        {
            uint32_t count =
                wf[
                    x +
                    (WAVEFORM_HEIGHT - y - 1) *
                    WAVEFORM_WIDTH
                ];

            /*
             * Keep the same small-Waveform scaling behavior
             * as the legacy renderer.
             */
            if (height < WAVEFORM_HEIGHT)
                count += count;

            count = (count * 42) >> 7;

            int pal;

            if (count > 42 - 5)
            {
                pal = COLOR_RED;
            }
            else if (count > 0)
            {
                pal = count + 38 + 5;
            }
            else if (y == (WAVEFORM_HEIGHT * 1) >> 2)
            {
                pal = COLOR_BLUE;
            }
            else if (y == (WAVEFORM_HEIGHT * 2) >> 2)
            {
                pal = 0xE;
            }
            else if (y == (WAVEFORM_HEIGHT * 3) >> 2)
            {
                pal = COLOR_BLUE;
            }
            else
            {
                pal = waveform_bg;
            }

            out[x] =
                gd5d4_graph_fade_rgba(gd5d4_waveform_rgba_lut[pal & 0xFF]);
        }
    }

    /*
     * Border corresponding to bmp_draw_rect(60,...).
     */
    const uint32_t border =
        gd5d4_graph_fade_rgba(gd5d4_waveform_rgba_lut[60]);

    const int bx0 = x_origin - 1;
    const int by0 = y_origin - 1;
    const int bx1 = x_origin + WAVEFORM_WIDTH;
    const int by1 = y_origin + height;

    uint32_t *top =
        dst + (oy + by0) * pitch + ox;

    uint32_t *bottom =
        dst + (oy + by1) * pitch + ox;

    for (int x = bx0; x <= bx1; x++)
    {
        top[x] = border;
        bottom[x] = border;
    }

    for (int y = by0; y <= by1; y++)
    {
        uint32_t *row =
            dst + (oy + y) * pitch + ox;

        row[bx0] = border;
        row[bx1] = border;
    }
}


/*
 * GD-D6-ZEBRA27I-A-LARGE-WAVEFORM-FASTPATH
 *
 * Large Waveform uses the same 180x120 low-priority analysis cache
 * as Small, but reproduces the legacy factor=2 presentation:
 *
 *   width  = 180 * 2 = 360
 *   height = 120 * 2 = 240
 *
 * On the 5D4 3:2 logical overlay this corresponds to the legacy
 * placement near the right side at x=356, y=100.
 *
 * This first candidate intentionally performs the RGBA expansion
 * in the READY path so hardware can tell us whether pre-rendering
 * is actually necessary.
 */
static void
gd5d4_draw_large_waveform_rgba_cached(
    uint32_t *dst,
    uint32_t pitch,
    uint32_t ox,
    uint32_t oy
)
{
    if (!dst)
        return;

    if (!waveform_draw || waveform_size != 1)
        return;

    int cache_index =
        gd5d4_waveform_cache_index;

    if (cache_index < 0 || !gd5d4_waveform_cache)
        return;

    const uint8_t *wf =
        gd5d4_waveform_cache[cache_index];

    gd5d4_waveform_palette_init();


    const int factor = 2;
    const int width =
        WAVEFORM_WIDTH * factor;
    const int height =
        WAVEFORM_HEIGHT * factor;

    const int x_origin =
        os.x_max - width - 4;

    const int y_origin =
        os.y0 + 100;

    for (int y = WAVEFORM_HEIGHT - 1; y >= 0; y--)
    {
        const int src_row = WAVEFORM_HEIGHT - y - 1;
        const int y_bmp = y_origin + y * factor;
        if (y_bmp < 0 || y_bmp + factor > 480) continue;
        uint32_t *out = dst + (oy + y_bmp) * pitch + ox + x_origin;
        for (int x = 0; x < WAVEFORM_WIDTH; x++)
        {
                uint32_t count =
                    wf[
                        x +
                        src_row * WAVEFORM_WIDTH
                    ];

                count =
                    (count * 42) >> 7;

                int pal;

                if (count > 42 - 5)
                {
                    pal = COLOR_RED;
                }
                else if (count > 0)
                {
                    pal = count + 38 + 5;
                }
                else if (
                    y ==
                    (WAVEFORM_HEIGHT * 1) >> 2
                )
                {
                    pal = COLOR_BLUE;
                }
                else if (
                    y ==
                    (WAVEFORM_HEIGHT * 2) >> 2
                )
                {
                    pal = 0xE;
                }
                else if (
                    y ==
                    (WAVEFORM_HEIGHT * 3) >> 2
                )
                {
                    pal = COLOR_BLUE;
                }
                else
                {
                    pal = waveform_bg;
                }

            uint32_t px = gd5d4_graph_fade_rgba(gd5d4_waveform_rgba_lut[pal & 0xFF]);
            for (int kx = 0; kx < factor; kx++) out[x * factor + kx] = px;
        }
        for (int ky = 1; ky < factor; ky++)
            memcpy(out + ky * pitch, out, width * sizeof(uint32_t));
    }

    const uint32_t border =
        gd5d4_graph_fade_rgba(gd5d4_waveform_rgba_lut[60]);

    const int bx0 = x_origin - 1;
    const int by0 = y_origin - 1;
    const int bx1 = x_origin + width;
    const int by1 = y_origin + height;

    uint32_t *top =
        dst + (oy + by0) * pitch + ox;

    uint32_t *bottom =
        dst + (oy + by1) * pitch + ox;

    for (int x = bx0; x <= bx1; x++)
    {
        top[x] = border;
        bottom[x] = border;
    }

    for (int y = by0; y <= by1; y++)
    {
        uint32_t *row =
            dst + (oy + y) * pitch + ox;

        row[bx0] = border;
        row[bx1] = border;
    }
}
#endif


#ifdef FEATURE_HISTOGRAM

static int
gd5d4_hist_rgb_color(
    int y,
    int sizeR,
    int sizeG,
    int sizeB
)
{
    switch (
        (y > sizeR ? 0 : 1) |
        (y > sizeG ? 0 : 2) |
        (y > sizeB ? 0 : 4)
    )
    {
        case 0: return COLOR_ALMOST_BLACK;
        case 1: return COLOR_RED;
        case 2: return COLOR_GREEN2;
        case 4: return COLOR_LIGHT_BLUE;
        case 3: return COLOR_YELLOW;
        case 6: return COLOR_CYAN;
        case 5: return COLOR_MAGENTA;
        case 7: return COLOR_WHITE;
    }

    return 0;
}


static void
gd5d4_clear_histogram_rgba_region(
    uint32_t *dst,
    uint32_t pitch,
    uint32_t ox,
    uint32_t oy
)
{
    if (!dst)
        return;

    /*
     * GD-D6-ZEBRA27G-R3-HISTOGRAM-CONDITIONAL-CLEAR
     *
     * Do not clear the Histogram rectangle on every READY-driven
     * Zebra frame while Histogram is disabled.
     *
     * If a cached Histogram existed previously, clear the region
     * exactly once and invalidate the cache so stale graph pixels
     * cannot survive an ON -> OFF transition.
     */
    if (hist_draw)
        return;

    if (gd5d4_histogram_cache_index < 0)
        return;

    gd5d4_histogram_cache_index = -1;

    const int w =
        HIST_WIDTH + 2;

    const int h =
        hist_height + 2;

    /*
     * Small / standard dedicated location.
     */
    const int x0_small = 559;
    const int y0_small = 79;

    /*
     * Large-Waveform legacy-compatible Histogram location.
     */
    const int hist_x_large =
        os.x_max -
        HIST_WIDTH -
        2;

    const int hist_y_large =
        os.y_max -
        (lv ? os.off_169 + 10 : 0) -
        hist_height -
        1;

    const int x0_large =
        hist_x_large - 1;

    const int y0_large =
        hist_y_large - 1;

    for (int y = 0; y < h; y++)
    {
        memset(
            dst +
                (oy + y0_small + y) *
                    pitch +
                ox +
                x0_small,
            0,
            w * sizeof(uint32_t)
        );

        memset(
            dst +
                (oy + y0_large + y) *
                    pitch +
                ox +
                x0_large,
            0,
            w * sizeof(uint32_t)
        );
    }
}


static void
gd5d4_draw_histogram_rgba_cached(
    uint32_t *dst,
    uint32_t pitch,
    uint32_t ox,
    uint32_t oy
)
{
    if (!dst)
        return;

    if (!hist_draw || waveform_draw)
        return;

    if (hist_type >= 2)
        return;

    int ci = gd5d4_histogram_cache_index;

    if (ci < 0)
        return;

    const struct Histogram *h =
        &gd5d4_histogram_cache[ci];

    if (h->is_raw)
        return;

    uint32_t hmax = h->max ? h->max : 1;
    uint32_t log_max = log_length(hmax);

    if (!log_max)
        log_max = 1;

    static uint32_t rgba_lut[256];
    static int rgba_lut_ready = 0;

    if (!rgba_lut_ready)
    {
        for (int i = 0; i < 256; i++)
            rgba_lut[i] = indexed2rgb(i);

        rgba_lut_ready = 1;
    }

    const int x_origin = 560;
    const int y_origin = 80;

    for (int x = 0; x < HIST_WIDTH; x++)
    {
        uint32_t size =
            hist_log
                ? log_length(h->hist[x]) *
                    hist_height / log_max
                : h->hist[x] *
                    hist_height / hmax;

        uint32_t sizeR =
            hist_log
                ? log_length(h->hist_r[x]) *
                    hist_height / log_max
                : h->hist_r[x] *
                    hist_height / hmax;

        uint32_t sizeG =
            hist_log
                ? log_length(h->hist_g[x]) *
                    hist_height / log_max
                : h->hist_g[x] *
                    hist_height / hmax;

        uint32_t sizeB =
            hist_log
                ? log_length(h->hist_b[x]) *
                    hist_height / log_max
                : h->hist_b[x] *
                    hist_height / hmax;

        for (int row = 0; row < hist_height; row++)
        {
            int level = hist_height - row;
            int pal;

            if (h->is_rgb)
            {
                pal =
                    gd5d4_hist_rgb_color(
                        level,
                        sizeR,
                        sizeG,
                        sizeB
                    );
            }
            else
            {
                if (level > (int)size)
                {
                    pal = COLOR_BG;
                }
                else
                {
#ifdef FEATURE_FALSE_COLOR
                    pal =
                        falsecolor_fordraw(
                            ((x << 8) / HIST_WIDTH) &
                            0xFF
                        );
#else
                    pal = COLOR_WHITE;
#endif
                }
            }

            dst[
                (oy + y_origin + row) * pitch +
                ox +
                x_origin +
                x
            ] = rgba_lut[pal & 0xFF];
        }
    }

    const uint32_t border =
        rgba_lut[60];

    const int bx0 = x_origin - 1;
    const int by0 = y_origin - 1;
    const int bx1 = x_origin + HIST_WIDTH;
    const int by1 = y_origin + hist_height;

    uint32_t *top =
        dst + (oy + by0) * pitch + ox;

    uint32_t *bottom =
        dst + (oy + by1) * pitch + ox;

    for (int x = bx0; x <= bx1; x++)
    {
        top[x] = border;
        bottom[x] = border;
    }

    for (int y = by0; y <= by1; y++)
    {
        uint32_t *row =
            dst + (oy + y) * pitch + ox;

        row[bx0] = border;
        row[bx1] = border;
    }
}


static void
gd5d4_copy_histogram_rgba_cached(
    uint32_t *dst,
    uint32_t pitch,
    uint32_t ox,
    uint32_t oy
)
{
    if (!dst)
        return;

    if (!hist_draw)
        return;

    if (hist_type >= 2)
        return;

    int ci =
        gd5d4_histogram_cache_index;

    if (ci < 0 || !gd5d4_histogram_rgba_cache)
        return;

    const uint32_t *tile =
        gd5d4_histogram_rgba_cache[ci];

    int x0 = 559;
    int y0 = 79;

#ifdef FEATURE_WAVEFORM
    if (
        waveform_draw &&
        waveform_size == 1
    )
    {
        const int hist_x =
            os.x_max -
            HIST_WIDTH -
            2;

        const int hist_y =
            os.y_max -
            (lv ? os.off_169 + 10 : 0) -
            hist_height -
            1;

        /*
         * Tile includes the one-pixel border.
         */
        x0 = hist_x - 1;
        y0 = hist_y - 1;
    }
#endif

    /*
     * No Histogram math in the READY path.
     * Just 56 short row copies (~29 KiB total).
     */
    for (int y = 0; y < GD5D4_HIST_TILE_H; y++)
    {
        uint32_t *out = dst + (oy + y0 + y) * pitch + ox + x0;
        const uint32_t *in = tile + y * GD5D4_HIST_TILE_W;
        if (gd5d4_fad05_alpha_scale_5d4 == 255U)
            memcpy(out, in, GD5D4_HIST_TILE_W * sizeof(uint32_t));
        else
            for (unsigned x = 0; x < GD5D4_HIST_TILE_W; x++)
                out[x] = gd5d4_graph_fade_rgba(in[x]);
    }
}
#endif


/*
 * GD-D6-ZEBRA5-DIRECT-RGBA
 *
 * Fast 5D4 Luma Zebra path.
 *
 * Unlike Histogram/Waveform, Zebra does not build the complete
 * indexed 720x480 surface and then convert every pixel to RGBA.
 *
 * begin_rgba() already gives us a transparent layer1 frame.
 * Draw only Zebra pixels directly into that RGBA surface.
 */
#ifdef FEATURE_ZEBRA

/*
 * GD-D6-ZEBRA29A-DELTA-CELL
 *
 * Write the exact six-row classic ML Zebra pattern into one 4x6
 * display cell. Passing color=0 erases only the pixels which can
 * belong to this pattern.
 */
static inline void
gd5d4_z29a_write_classic6(
    uint32_t *out[6],
    int x,
    int y,
    uint32_t color
)
{
    /*
     * GD-D6-ZEBRA29N-MID-SPACING-HYSTERESIS
     *
     * Continuous 45-degree Zebra bands.
     *
     *   band width : 2 pixels
     *   period     : 6 pixels
     *   clear gap  : 4 pixels
     *
     * Absolute x/y phase keeps each diagonal continuous across
     * 4x6 DELTA-CELL boundaries.
     */
    for (int yy = 0; yy < 6; yy++)
    {
        uint32_t *row = out[yy];

        for (int xx = 0; xx < 4; xx++)
        {
            const int phase =
                (
                    x + xx +
                    1024 -
                    (y + yy)
                ) % 6;

            if (phase < 2)
                row[x + xx] = color;
        }
    }
}



/*
 * GD-D6-ZEBRA29M-CONTINUOUS-FEATHER-ALPHA93
 *
 * Four-level threshold feather.
 */
static inline uint8_t
gd5d4_z29m_level_from_distance(int d)
{
    if (d <= 2)
        return 1;

    if (d <= 4)
        return 2;

    if (d <= 6)
        return 3;

    return 4;
}


static inline uint8_t
gd5d4_z29m_classify_y(
    int Y,
    int zlh,
    int zll
)
{
    if (
        zebra_level_hi <= 100 &&
        unlikely(Y > zlh)
    )
    {
        return
            gd5d4_z29m_level_from_distance(
                Y - zlh
            );
    }

    if (
        zebra_level_lo > 0 &&
        unlikely(Y < zll)
    )
    {
        return
            (uint8_t)(
                4 +
                gd5d4_z29m_level_from_distance(
                    zll - Y
                )
            );
    }

    return 0;
}


/*
 * Z29N temporal hysteresis for DELTA-CELL.
 *
 * old_level:
 *   0 = transparent
 *   1..4 = previous feather level
 *
 * This deliberately uses the existing delta_state byte instead of
 * introducing another per-cell history buffer.
 */
static inline uint8_t
gd5d4_z29n_level_hysteresis(
    int distance,
    uint8_t old_level
)
{
    uint8_t raw = 0;

    if (distance > 0)
        raw =
            gd5d4_z29m_level_from_distance(
                distance
            );

    if (old_level == 0)
        return raw;

    /*
     * ON/OFF dead-band:
     *
     * once level 1 is active, allow Y to fall to one code value
     * below the nominal threshold before removing Zebra.
     */
    if (old_level == 1)
    {
        if (distance < -1)
            return 0;

        if (distance <= 3)
            return 1;

        return raw;
    }

    /*
     * 30 <-> 50% boundary.
     * Raw transition is between distance 2 and 3.
     */
    if (old_level == 2)
    {
        if (distance <= 1)
            return raw;

        if (distance <= 5)
            return 2;

        return raw;
    }

    /*
     * 50 <-> 70% boundary.
     * Raw transition is between distance 4 and 5.
     */
    if (old_level == 3)
    {
        if (distance <= 3)
            return raw;

        if (distance <= 7)
            return 3;

        return raw;
    }

    /*
     * 70 <-> 93% boundary.
     * Raw transition is between distance 6 and 7.
     */
    if (old_level == 4)
    {
        if (distance <= 5)
            return raw;

        return 4;
    }

    return raw;
}


static inline uint8_t
gd5d4_z29n_classify_y(
    int Y,
    int zlh,
    int zll,
    uint8_t old_state
)
{
    /*
     * OVEREXPOSURE:
     * states 1..4
     */
    if (zebra_level_hi <= 100)
    {
        const uint8_t old_over =
            old_state >= 1 &&
            old_state <= 4
                ? old_state
                : 0;

        const int d =
            Y - zlh;

        if (d > 0 || old_over)
        {
            const uint8_t level =
                gd5d4_z29n_level_hysteresis(
                    d,
                    old_over
                );

            if (level)
                return level;
        }
    }

    /*
     * UNDEREXPOSURE:
     * states 5..8
     */
    if (zebra_level_lo > 0)
    {
        const uint8_t old_under =
            old_state >= 5 &&
            old_state <= 8
                ? old_state - 4
                : 0;

        const int d =
            zll - Y;

        if (d > 0 || old_under)
        {
            const uint8_t level =
                gd5d4_z29n_level_hysteresis(
                    d,
                    old_under
                );

            if (level)
                return
                    (uint8_t)(4 + level);
        }
    }

    return 0;
}



static inline uint8_t
gd5d4_z29m_alpha_from_level(uint8_t level)
{
    switch (level)
    {
        case 1:
            return 0x4D;   /* ~30% */

        case 2:
            return 0x80;   /* ~50% */

        case 3:
            return 0xB3;   /* ~70% */

        default:
            return 0xED;   /* ~93% */
    }
}


static inline uint32_t
gd5d4_z29m_color_for_state(
    uint8_t state,
    uint32_t red,
    uint32_t blue
)
{
    if (!state)
        return 0;

    const int under =
        state > 4;

    const uint8_t level =
        under
            ? state - 4
            : state;

    const uint32_t rgb =
        under
            ? blue
            : red;

    const uint8_t alpha =
        gd5d4_z29m_alpha_from_level(level);

    return
        (rgb & 0x00FFFFFF) |
        ((uint32_t)alpha << 24);
}


/*
 * GD-D6-ZEBRA31A-NATIVE-LUMA-PORT
 *
 * RGBA equivalent of the ordinary ML
 * zebra_color_word_row() geometry.
 */
static inline void
gd5d4_z31a_write_native_row(
    uint32_t *row,
    int x,
    int y,
    uint32_t color
)
{
    switch (y & 3)
    {
        case 0:
            row[x + 0] = color;
            row[x + 1] = color;
            break;

        case 1:
            row[x + 1] = color;
            row[x + 2] = color;
            break;

        case 2:
            row[x + 2] = color;
            row[x + 3] = color;
            break;

        default:
            row[x + 3] = color;
            row[x + 0] = color;
            break;
    }
}



/*
 * GD-D6-ZEBRA31Y-G6J1-ACTIVE-FULLFRAME-SNAPSHOT
 *
 * G6J1:
 *
 * G6F keeps the last Zebra layer visible during LV -> ML menu
 * transition, while LiveView underneath may continue moving.
 *
 * During a pan this creates the visible relative displacement.
 *
 * Freeze one COMPLETE visual frame instead:
 *
 *     displayed LiveView (DV_VRAM_ACTIVE)
 *       + current Canon GUI layer0
 *       + exact currently-visible G6F Zebra
 *
 * into opaque dedicated layer1.
 *
 * NO fake menu.
 * NO UILOCK.
 * NO wheel/input routing changes.
 * F2 unchanged.
 */
volatile int
gd5d4_g6j1_snapshot_active = 0;


static inline uint32_t
gd5d4_g6j1_flatten_rgba(
    uint32_t bg,
    uint32_t fg
)
{
    const uint32_t a =
        fg >> 24;

    if (a == 0)
        return bg;

    if (a >= 255)
    {
        return
            0xFF000000U |
            (fg & 0x00FFFFFFU);
    }

    const uint32_t ia =
        255U - a;

    const uint32_t br =
        (bg >> 16) & 0xFFU;

    const uint32_t bgc =
        (bg >> 8) & 0xFFU;

    const uint32_t bb =
        bg & 0xFFU;

    const uint32_t fr =
        (fg >> 16) & 0xFFU;

    const uint32_t fgc =
        (fg >> 8) & 0xFFU;

    const uint32_t fb =
        fg & 0xFFU;

    const uint32_t r =
        (fr * a + br * ia + 127U) / 255U;

    const uint32_t g =
        (fgc * a + bgc * ia + 127U) / 255U;

    const uint32_t b =
        (fb * a + bb * ia + 127U) / 255U;

    return
        0xFF000000U |
        (r << 16) |
        (g << 8) |
        b;
}


/*
 * Retire the frozen snapshot immediately before the real
 * TESTLV6 menu publisher replaces it.
 *
 * No XimrExe here.
 * The real menu publisher performs the next display commit.
 */
void
gd5d4_g6j1_retire_snapshot(void)
{
    if (!gd5d4_g6j1_snapshot_active)
        return;

    uint32_t *dst = 0;
    uint32_t pitch = 0;
    uint32_t ox = 0;
    uint32_t oy = 0;

    int rc =
        test31d_5d4_gdraw_begin_visible_rgba(
            &dst,
            &pitch,
            &ox,
            &oy
        );

    if (rc == 0 && dst)
    {
        for (uint32_t y = 0; y < 480; y++)
        {
            memset(
                dst +
                    (oy + y) * pitch +
                    ox,
                0,
                720U * sizeof(uint32_t)
            );
        }
    }

    gd5d4_g6j1_snapshot_active = 0;
}


/*
 * Caller holds BMP_LOCK.
 */

/*
 * GD-D6-ZEBRA31Y-G6J2A-EARLY-YUV-FREEZE
 *
 * Hardware research candidate.
 *
 * Goal:
 *
 *   DELETE
 *     -> stop Zebra publication
 *     -> very quickly duplicate currently displayed ACTIVE YUV
 *     -> redirect DV_VRAM_ACTIVE to that frozen copy
 *     -> build existing G6J1 full RGBA composite
 *        while background is already static
 *     -> restore Canon YUV ownership
 *     -> continue existing 0x4A / ML menu lifecycle
 *
 * Current 5D4 YUV geometry:
 *
 *     physical pitch = 928 * 2 bytes
 *     height         = 600
 *     bytes          = 1,113,600
 *
 * Buffer is allocated once during ordinary Zebra operation,
 * never at DELETE time.
 *
 * This is intentionally independent from
 * CONFIG_CAN_REDIRECT_DISPLAY_BUFFER_EASILY, which is not enabled
 * on the current 5D4 build.
 */

#define GD5D4_G6J2_YUV_PITCH   (928U * 2U)
#define GD5D4_G6J2_YUV_HEIGHT  600U
#define GD5D4_G6J2_YUV_BYTES   \
    (GD5D4_G6J2_YUV_PITCH * GD5D4_G6J2_YUV_HEIGHT)

static uint8_t *
gd5d4_g6j2_yuv_raw = 0;

static uint8_t *
gd5d4_g6j2_yuv_draw = 0;

static volatile int
gd5d4_g6j2_yuv_alloc_attempted = 0;

static volatile int
gd5d4_g6j2_yuv_freeze_active = 0;

static volatile uint32_t
gd5d4_g6j2_saved_active = 0;


/*
 * Allocate once outside the DELETE critical path.
 *
 * Same general policy as the dedicated 5D4 RGBA backend:
 * allocate persistent display memory once and retain it.
 */
static int
gd5d4_g6j2_prepare_yuv_buffer(void)
{
    if (gd5d4_g6j2_yuv_draw)
        return 0;

    if (gd5d4_g6j2_yuv_alloc_attempted)
        return -910;

    gd5d4_g6j2_yuv_alloc_attempted = 1;

    gd5d4_g6j2_yuv_raw =
        malloc(
            GD5D4_G6J2_YUV_BYTES +
            0x100
        );

    if (!gd5d4_g6j2_yuv_raw)
        return -911;

    gd5d4_g6j2_yuv_draw =
        (uint8_t *)
        (
            (
                (uintptr_t)
                    gd5d4_g6j2_yuv_raw +
                0xFFU
            ) &
            ~((uintptr_t)0xFFU)
        );

    memset(
        gd5d4_g6j2_yuv_draw,
        0,
        GD5D4_G6J2_YUV_BYTES
    );

    sync_caches();

    return 0;
}


/*
 * Start YUV freeze.
 *
 * IMPORTANT:
 * this function does NOT wait for another frame.
 *
 * It copies the ACTIVE buffer that is on screen when DELETE is
 * handled, publishes the copy through DV_VRAM_ACTIVE and returns.
 */
/*
 * GD-D6-ZEBRA31Y-G6J2B-EARLY-ACTIVE-PIN
 *
 * G6J2A copied ~1.1 MB before redirecting the display and HW
 * proved that this still allowed visible Zebra/background
 * separation before the freeze.
 *
 * G6J2B performs NO COPY in the critical DELETE path.
 *
 * Capture the address of the frame that is on screen right now
 * and pin pActive to that exact Canon buffer.
 *
 * This should take only a few CPU instructions.
 */
int
gd5d4_g6j2_yuv_freeze_begin(void)
{
    if (
        !lv_5d4 ||
        !DISPLAY_IS_ON ||
        CURRENT_GUI_MODE != 0 ||
        gd5d4_g6j2_yuv_freeze_active
    )
    {
        return -920;
    }

    uint32_t active =
        DV_VRAM_ACTIVE;

    if (
        !active ||
        active == 0x01000000
    )
    {
        return -922;
    }

    gd5d4_g6j2_saved_active =
        active;

    gd5d4_g6j2_yuv_freeze_active =
        1;

    /*
     * Intentionally write back the exact address already being
     * displayed.
     *
     * Subsequent keepalive calls prevent Canon's normal ACTIVE
     * rotation from becoming visible during the short transition.
     */
    DV_VRAM_ACTIVE =
        gd5d4_g6j2_saved_active;

    return 0;
}


/*
 * Canon may rewrite pActive at frame boundaries.
 *
 * Reassert our frozen pointer during G6J1 construction.
 * This write is cheap and bounded to the short transition window.
 */
static inline void
gd5d4_g6j2_yuv_freeze_keepalive(void)
{
    if (
        gd5d4_g6j2_yuv_freeze_active &&
        gd5d4_g6j2_saved_active
    )
    {
        DV_VRAM_ACTIVE =
            gd5d4_g6j2_saved_active;
    }
}


/*
 * Relinquish YUV ownership.
 *
 * Prefer Canon READY if it is valid and different from our
 * private freeze buffer. Otherwise restore the ACTIVE address
 * saved before redirect.
 */
void
gd5d4_g6j2_yuv_freeze_end(void)
{
    if (!gd5d4_g6j2_yuv_freeze_active)
        return;

    uint32_t resume =
        DV_VRAM_READY;

    if (
        !resume ||
        resume == 0x01000000
    )
    {
        resume =
            gd5d4_g6j2_saved_active;
    }

    /*
     * Drop software ownership before returning Canon's current
     * READY frame to display.
     */
    gd5d4_g6j2_yuv_freeze_active =
        0;

    if (
        resume &&
        resume != 0x01000000
    )
    {
        DV_VRAM_ACTIVE =
            resume;
    }

    gd5d4_g6j2_saved_active =
        0;
}


int
gd5d4_g6j1_present_snapshot(void)
{
    if (
        !lv_5d4 ||
        !DISPLAY_IS_ON ||
        CURRENT_GUI_MODE != 0 ||
        !test147_5d4_gdraw_active
    )
    {
        return -900;
    }

    /*
     * Refresh BM -> LV geometry.
     */
    struct vram_info *lv_info =
        get_yuv422_vram();

    const uint32_t active_addr =
        DV_VRAM_ACTIVE;

    if (!lv_info || !active_addr)
        return -901;

    /*
     * ACTIVE is intentional:
     * this is the LiveView frame actually displayed underneath
     * the Zebra when DELETE is pressed.
     */
    uint8_t *lvram =
        (uint8_t *)CACHEABLE(active_addr);


    /*
     * Exact Zebra surface currently visible to the user.
     */
    uint32_t *zebra_src = 0;
    uint32_t zebra_pitch = 0;
    uint32_t zebra_ox = 0;
    uint32_t zebra_oy = 0;

    int rc =
        test31d_5d4_gdraw_begin_visible_rgba(
            &zebra_src,
            &zebra_pitch,
            &zebra_ox,
            &zebra_oy
        );

    if (rc != 0 || !zebra_src)
        return rc ? rc : -902;


    /*
     * Reacquire current Canon GUI layer0.
     *
     * Same geometry convention already used by the existing
     * hardware-tested 5D4 curtain code:
     *
     *     960x540 -> visible 720x480 at +120,+30
     */
    uint8_t *canon_buf =
        rgb_vram_preinit();

    struct MARV *canon =
        rgb_vram_info;

    const uint32_t *canon_src = 0;

    uint32_t canon_w = 0;
    uint32_t canon_h = 0;
    uint32_t canon_ox = 0;
    uint32_t canon_oy = 0;

    if (
        canon_buf &&
        canon &&
        canon->bitmap_data &&
        canon->width &&
        canon->height
    )
    {
        canon_w = canon->width;
        canon_h = canon->height;

        canon_ox =
            canon_w >= 960 ? 120U : 0U;

        canon_oy =
            canon_h >= 540 ? 30U : 0U;

        if (
            canon_w >= canon_ox + 720U &&
            canon_h >= canon_oy + 480U
        )
        {
            canon_src =
                (const uint32_t *)
                    canon->bitmap_data;
        }
    }


    /*
     * Acquire inactive dedicated layer1 surface.
     *
     * noclear is intentional: every output pixel is overwritten.
     */
    uint32_t *dst = 0;
    uint32_t pitch = 0;
    uint32_t ox = 0;
    uint32_t oy = 0;

    rc =
        test162_5d4_gdraw_begin_rgba_noclear(
            &dst,
            &pitch,
            &ox,
            &oy
        );

    if (rc != 0 || !dst)
        return rc ? rc : -903;

    if (dst == zebra_src)
        return -904;


    /*
     * Build opaque 720x480 snapshot.
     *
     * Current hardware-tuned G6F mapping is MAP900.
     *
     * One RGB conversion is used for each UYVY pixel pair.
     * This is a short transition curtain, not the realtime Zebra
     * renderer; minimizing DELETE latency is preferred here.
     */
    for (int y = 0; y < 480; y++)
    {
        /*
         * G6J2A:
         * Canon may refresh pActive asynchronously.
         * Keep the YUV curtain asserted while G6J1 performs the
         * expensive RGB/alpha construction.
         */
        gd5d4_g6j2_yuv_freeze_keepalive();

        uint32_t *vrow =
            (uint32_t *)
                (lvram + BM2LV_R(y));

        uint32_t *out =
            dst +
            (oy + (uint32_t)y) *
                pitch +
            ox;

        const uint32_t *zrow =
            zebra_src +
            (zebra_oy + (uint32_t)y) *
                zebra_pitch +
            zebra_ox;

        const uint32_t *crow = 0;

        if (canon_src)
        {
            crow =
                canon_src +
                (canon_oy + (uint32_t)y) *
                    canon_w +
                canon_ox;
        }

        for (int x = 0; x < 720; x += 2)
        {
            const int lv_x =
                (x * 900) / 720;

            const uint32_t uyvy =
                vrow[lv_x >> 1];

            int Y;
            int R;
            int G;
            int B;

            COMPUTE_UYVY2YRGB(
                uyvy,
                Y,
                R,
                G,
                B
            );

            (void)Y;

            const uint32_t base =
                0xFF000000U |
                (((uint32_t)R & 0xFFU) << 16) |
                (((uint32_t)G & 0xFFU) << 8) |
                ((uint32_t)B & 0xFFU);

            for (int dx = 0; dx < 2; dx++)
            {
                const int px =
                    x + dx;

                uint32_t composite =
                    base;

                if (crow)
                {
                    composite =
                        gd5d4_g6j1_flatten_rgba(
                            composite,
                            crow[px]
                        );
                }

                composite =
                    gd5d4_g6j1_flatten_rgba(
                        composite,
                        zrow[px]
                    );

                out[px] =
                    composite;
            }
        }
    }


    rc =
        test149_5d4_gdraw_present_rgba();

    if (rc == 0)
        gd5d4_g6j1_snapshot_active = 1;

    return rc;
}


#define GD5D4_G12C_MAX 128U
struct gd5d4_g12c_row {
    uint32_t start, begin, clear, raster, end;
    uint32_t source, ready_end, active_end, gen_start, gen_end;
    uint32_t wf0, wf1, exec0, config;
    int rc;
};
static struct gd5d4_g12c_row *gd5d4_g12c_rows;
static unsigned gd5d4_g12c_count;
static int gd5d4_g12c_armed;
static void gd5d4_g12c_store(const struct gd5d4_g12c_row *row)
{
    if (!gd5d4_g12c_armed || !gd5d4_g12c_rows || gd5d4_g12c_count >= GD5D4_G12C_MAX) return;
    gd5d4_g12c_rows[gd5d4_g12c_count++] = *row;
    if (gd5d4_g12c_count == GD5D4_G12C_MAX) gd5d4_g12c_armed = 0;
}

static int
gd5d4_render_zebra_luma_rgba_locked(void)
{
    gd5d4_g10j_stamp(13, 0);

    /*
     * G6J2B:
     * no private YUV copy is required in the critical path.
     * The displayed Canon ACTIVE buffer itself is pinned.
     */


    /*
     * G6J1:
     * frozen full visual frame owns layer1 until real ML menu
     * publication begins.
     */
    if (gd5d4_g6j1_snapshot_active)
        return -34;

    if (
        gd5d4_g3_trace_active() &&
        !gd5d4_g3_zebra_enter_ms
    )
    {
        gd5d4_g3_zebra_enter_ms =
            (uint32_t)get_ms_clock();
    }

    if (
        gd5d4_layer1_menu_entry_pending &&
        (
            gd5d4_z31y_late_handoff_inhibit ||
            (!gd5d4_z31y_transition_bridge_active && !gd5d4_g10t_entry_render)
        )
    )
        return -20;

    /*
     * GHOST10A-DETERMINISTIC-EXIT-FADE
     *
     * First post-ML Zebra frame:
     *
     *   1. Canon is back in ordinary LV (GUI mode 0);
     *   2. make BOTH dedicated RGBA buffers transparent;
     *   3. invalidate logical delta state;
     *   4. build a completely fresh visible Zebra frame at 25%.
     *
     * This removes the old overexposure-edge ghosts before the
     * fade-in becomes visible.
     *
     * Caller already owns BMP_LOCK.
     */
    uint32_t *dst = 0;
    uint32_t pitch = 0;
    uint32_t ox = 0;
    uint32_t oy = 0;

    /* GRAPHS14: bounded manual RAM capture; caller owns BMP_LOCK.
     * First16 completed frames, then transition frames only.
     * No allocation or file I/O here; early-return attempts are omitted.
     */
    const int phase_capture = 0 && gd5d4_g12c_armed &&
        (gd5d4_g12c_count < 16U || gd5d4_fad05_alpha_scale_5d4 < 255U ||
         gd5d4_z31y_exit_pending || gd5d4_g11i_info_render);
    struct gd5d4_g12c_row phase = {0};
    if (phase_capture) {
        phase.start = get_ms_clock();
        phase.gen_start = gd5d4_z31p_commit_generation;
        phase.config = (gd5d4_fad05_alpha_scale_5d4 & 255U) |
            ((waveform_draw ? waveform_size + 1U : 0U) << 8) |
            (hist_draw << 10) | (gd5d4_z31y_exit_pending << 11) |
            (gd5d4_layer1_menu_entry_pending << 12) |
            (gd5d4_g11i_info_render << 13) | (zebra_draw << 15);
    }
    gd5d4_g10j_stamp(16, 0);
    int rc =
        test31d_5d4_gdraw_begin_visible_rgba(
            &dst,
            &pitch,
            &ox,
            &oy
        );
    gd5d4_g10j_stamp(17, (uint32_t)rc);
    if (phase_capture) phase.begin = get_ms_clock();

    if (
        gd5d4_g3_trace_active() &&
        !gd5d4_g3_begin_done_ms
    )
    {
        gd5d4_g3_begin_done_ms =
            (uint32_t)get_ms_clock();

        gd5d4_g3_begin_rc =
            (uint32_t)rc;
    }

    if (rc != 0 || !dst)
        return rc ? rc : -1;
    if (!zebra_draw)
    {
        for (unsigned y = 0; y < 480U; y++)
            memset(dst + (oy + y) * pitch + ox, 0, 720U * sizeof(uint32_t));
        gd5d4_z19_reset = 1;
    }


    gd5d4_g4_phase_stamp(
        gd5d4_g4_begin_done_ms
    );

    /*
     * GD-D6-ZEBRA31E-VISIBLE-EXECUTE-ONLY
     *
     * Diagnostic purpose:
     * drastically reduce CPU analysis/render workload while keeping
     * the exact same YUV source and XIMR publication path.
     *
     * Active diagnostic band:
     *
     *     y = 216 .. 263
     *
     * 160 / 480 rows = 33% of the normal vertical workload.
     */
    /*
     * GD-D6-ZEBRA31R-READY-FULLFRAME-COMMIT
     *
     * Keep Z31Q timing/source/render semantics unchanged,
     * but remove the 160-row diagnostic restriction.
     */
    const int strip_y0 = os.y0;
    const int strip_y1 = os.y_max;

    /*
     * Reuse the existing per-XIMR-buffer identity state only to
     * guarantee that each dedicated backbuffer receives one complete
     * cleanup before we begin strip-only updates.
     *
     * No DELTA Zebra state/classification is used.
     */
    gd5d4_g10j_stamp(18, 0);
    struct gd5d4_z19_state *z19 =
        gd5d4_z19_select(dst);
    gd5d4_g10j_stamp(19, 0);

    const int z31y_menu_live =
        gd5d4_z31y_menu_active &&
        gui_menu_shown();

    const uint32_t z31y_menu_generation =
        gd5d4_z31y_menu_generation;

    /*
     * TESTLV6 already supplied a clean menu-only RGBA frame.
     *
     * Start Zebra logical state from OFF, without clearing
     * that menu frame.
     */
    if (
        z31y_menu_live &&
        z19->z31y_menu_generation !=
            z31y_menu_generation
    )
    {
        memset(
            z19->z31s_delta,
            0,
            sizeof(z19->z31s_delta)
        );

        z19->z31s_delta_valid = 1;
        z19->full_clear = 0;
        z19->count = 0;

        z19->z31y_menu_generation =
            z31y_menu_generation;
    }

    if (
        z31y_menu_live &&
        (
            z19->full_clear ||
            !z19->z31s_delta_valid
        )
    )
    {
        memset(
            z19->z31s_delta,
            0,
            sizeof(z19->z31s_delta)
        );

        z19->z31s_delta_valid = 1;
        z19->full_clear = 0;
        z19->count = 0;

        z19->z31y_menu_generation =
            z31y_menu_generation;
    }

    /*
     * Menu closed: return to ordinary Z31X clean state.
     */
    if (
        !z31y_menu_live &&
        z19->z31y_menu_generation != 0
    )
    {
        z19->z31y_menu_generation = 0;
        z19->z31s_delta_valid = 0;
        z19->full_clear = 1;
    }

    /*
     * GD-D6-ZEBRA31S-READY-FULLFRAME-DELTA
     *
     * Full framebuffer clear only on ownership/surface invalidation.
     *
     * Do NOT clear 720x480 RGBA on every commit.
     * Steady-state cells remain in place and only changed cells
     * are rewritten below.
     */
    /* MD24: per-surface retirement. Invalidate once, so unchanged
     * Zebra cells under the former outline are rebuilt too. */
    extern int md24_guide_step(void);
    extern void md24_paint(uint32_t *, unsigned);
    int guide = 0;
    if (md24_guide_step() && !z31y_menu_live && !gui_menu_shown() &&
        !gd5d4_layer1_menu_entry_pending && !gd5d4_z31y_exit_pending &&
        !gd5d4_g10t_entry_render && !gd5d4_z31y_transition_bridge_active &&
        !gd5d4_g11i_info_render && LV_OVERLAYS_MODE == LV_OVERLAYS_MODE_CLEAN &&
        (global_draw & 1) && lv_5d4 && !lv_paused && CURRENT_GUI_MODE == 0 &&
        (!waveform_draw || waveform_size == 0) && (!hist_draw || hist_type == 0) &&
        (!zebra_draw || zebra_colorspace == 0) && pitch >= 720 && ox <= pitch-720)
        guide = md24_guide_step();
    if (z19->md24_step && z19->md24_step != guide && !z31y_menu_live)
        z19->full_clear = 1;
    z19->md24_step = guide;
    gd5d4_g10j_stamp(20, (uint32_t)z19->full_clear);
    if (
        !z31y_menu_live &&
        (
            z19->full_clear ||
            !z19->z31s_delta_valid
        )
    )
    {
        uint32_t g4_i =
            gd5d4_g4_active_index;

        if (g4_i < GD5D4_G4_MAX_RENDER_CALLS)
            gd5d4_g4_full_clear[g4_i] = 1;

        for (uint32_t cy = 0; cy < 480; cy++)
        {
            memset(
                dst + (oy + cy) * pitch + ox,
                0,
                720 * sizeof(uint32_t)
            );
        }

        memset(
            z19->z31s_delta,
            0,
            sizeof(z19->z31s_delta)
        );

        z19->z31s_delta_valid = 1;
        z19->full_clear = 0;
        z19->count = 0;
    }


    if (phase_capture) phase.clear = get_ms_clock();
    gd5d4_g10j_stamp(21, 0);
    gd5d4_g4_phase_stamp(
        gd5d4_g4_prep_done_ms
    );

    /*
     * GD-D6-ZEBRA31V-ADAPTIVE-EDGE-Y2
     *
     * Hardware checkpoint Z31U established that:
     *
     *   READY + commit-driven wake + Y6 (~14,400 samples/frame)
     *
     * gives near-zero perceived motion lag.
     *
     * Keep that coarse analysis budget.
     *
     * Refine only a 4x6 cell whose coarse state differs from
     * the next 4x6 cell vertically.  In that case only, read
     * y+2 and y+4 to resolve the threshold boundary at Y2
     * granularity.
     *
     * Normal flat regions:
     *     1 Y read per 4x6 cell.
     *
     * Vertical threshold transition:
     *     3 Y reads for that 4x6 cell.
     *
     * Presentation remains classic ML diagonal Zebra.
     */
    if (
        zebra_draw &&
        zebra_colorspace == 0 &&
        lv_luma_is_accurate() &&
        (zebra_rec || NOT_RECORDING)
    )
    {
        struct vram_info *lv_info =
            get_yuv422_vram();

        /*
         * GD-D6-ZEBRA31Y-G6J3A-R2-BRIDGE-ACTIVE-SOURCE
         *
         * Normal LiveView keeps the established READY source.
         *
         * During the Z31Y entry bridge the worker is awakened by
         * Canon's READY -> ACTIVE commit.  ACTIVE is then the
         * current displayed YUV surface, while READY may already
         * refer to Canon's next producer surface.
         *
         * Use ACTIVE only during this short transition.
         */
        const int gd5d4_g6j3a_bridge_active_source =
            (gd5d4_z31y_transition_bridge_active || gd5d4_g10t_entry_render ||
             gd5d4_g11i_info_render == 1) &&
            !gd5d4_z31y_late_handoff_inhibit;

        /* GRAPHS12: exit fade uses ordinary-LV READY from its first
         * frame. Entry/INFO fade-out keep their established ACTIVE bridge.
         * No alpha, cadence or ownership changes.
         */
        const uint32_t ready_addr =
            gd5d4_g6j3a_bridge_active_source
                ? DV_VRAM_ACTIVE
                : DV_VRAM_READY;
        if (phase_capture) phase.source = ready_addr;

        if (gd5d4_g10g_active >= 0)
        {
            volatile struct gd5d4_g10g_record *d =
                &gd5d4_g10g_rows[gd5d4_g10g_active];
            d->source = (uint32_t)get_ms_clock();
            d->source_addr = ready_addr;
            d->ready0 = DV_VRAM_READY;
            d->active0 = DV_VRAM_ACTIVE;
            d->gen0 = gd5d4_z31p_commit_generation;
        }
        if (
            lv_info &&
            ready_addr
        )
        {
            uint8_t *ready_vram =
                (uint8_t *)CACHEABLE(
                    ready_addr
                );

            const int zlh =
                gd5d4_zebra_luma_hi_from_percent(
                    zebra_level_hi
                );


            const int zll =
                gd5d4_zebra_luma_lo_from_percent(
                    zebra_level_lo
                );

            /*
             * GD-D6-ZEBRA31W-ALPHA98-FEATHER
             *
             * Main Zebra:
             *     250 / 255 = 98.0%
             *
             * Threshold feather:
             *     235 / 255 = 92.2%
             */
            const uint32_t red_rgba =
                indexed2rgb(COLOR_RED);

            /*
             * FAD05-LIVE-FADE-FRESH-FRAMES
             *
             * Snapshot the fade factor ONCE per render so every
             * Zebra pixel in this frame uses the same opacity.
             *
             * Ordinary operation stays exactly 255/255.
             */
            /* Alpha changes require repainting unchanged classifications too. */
            const int gd5d4_g10f_repaint_alpha =
                gd5d4_g11i_info_render || /* GRAPHS15: refresh INFO alpha too. */
                (gd5d4_z31y_exit_pending &&
                 gd5d4_z31y_exit_fade_step >= 1 &&
                 gd5d4_z31y_exit_fade_step <= 4) ||
                (gd5d4_layer1_menu_entry_pending &&
                 !gd5d4_z31y_late_handoff_inhibit &&
                 gd5d4_fad05_alpha_scale_5d4 < 255U);
            unsigned int gd5d4_fad05_scale =
                gd5d4_fad05_alpha_scale_5d4;

            if (gd5d4_fad05_scale > 255U)
                gd5d4_fad05_scale = 255U;

            const uint32_t gd5d4_fad05_main_alpha =
                (
                    0xFAU * gd5d4_fad05_scale +
                    127U
                ) / 255U;

            const uint32_t gd5d4_fad05_edge_alpha =
                (
                    0xEBU * gd5d4_fad05_scale +
                    127U
                ) / 255U;

            const uint32_t ready_color =
                (red_rgba & 0x00FFFFFF) |
                (gd5d4_fad05_main_alpha << 24);

            const uint32_t edge_color =
                (red_rgba & 0x00FFFFFF) |
                (gd5d4_fad05_edge_alpha << 24);


            const uint32_t blue_rgba =
                indexed2rgb(COLOR_BLUE);

            const uint32_t under_color =
                (blue_rgba & 0x00FFFFFF) |
                (gd5d4_fad05_main_alpha << 24);

            const int off =
                get_y_skip_offset_for_overlays();

            int y_start =
                os.y0 + off;

            int y_end =
                os.y_max - off;

            if (y_start < strip_y0)
                y_start = strip_y0;

            if (y_end > strip_y1)
                y_end = strip_y1;

            /*
             * 720 logical pixels / 4 = 180 analysis columns.
             *
             * Static scratch keeps worker stack usage tiny.
             * Arrays are completely overwritten before use.
             */
            static uint16_t
                gd5d4_z31v_xmap[180];

            static uint8_t
                gd5d4_z31v_coarse_a[180];

            static uint8_t
                gd5d4_z31v_coarse_b[180];

            int x_cells =
                (os.x_max - os.x0) / 4;

            if (x_cells > 180)
                x_cells = 180;

            /*
             * Only 180 MAP900 divisions/frame.
             *
             * Z31U performed this mapping in every 4x6 cell.
             * This gives adaptive refinement some CPU headroom
             * without changing sampling geometry.
             */
            for (
                int mx = 0;
                mx < x_cells;
                mx++
            )
            {
                const int x =
                    os.x0 + mx * 4;

                gd5d4_z31v_xmap[mx] =
                    (uint16_t)(
                        (x * 900) / 720
                    );
            }

            if (y_start < y_end - 5)
            {
                /*
                 * Prime first coarse Y6 row.
                 */
                uint32_t *ready_coarse_row =
                    (uint32_t *)(
                        ready_vram +
                        BM2LV_R(y_start)
                    );

                for (
                    int mx = 0;
                    mx < x_cells;
                    mx++
                )
                {
                    const int lv_x =
                        gd5d4_z31v_xmap[mx];

                    const uint32_t word =
                        ready_coarse_row[
                            lv_x >> 1
                        ];

                    const int Y =
                        gd5d4_g11e_pair_luma(word);

                    gd5d4_z31v_coarse_a[mx] =
                        gd5d4_z31x_luma_state(Y, zlh, zll);
                }

                uint8_t *coarse_cur =
                    gd5d4_z31v_coarse_a;

                uint8_t *coarse_next =
                    gd5d4_z31v_coarse_b;

                int my = 0;

                /*
                 * G6F:
                 * G6E proved early rearm works, but the first attempt
                 * may race a Canon-owned +0x48 callback.
                 *
                 * Retry opportunistically while the Zebra scan is
                 * already consuming CPU.  There is no wait here.
                 */
                int gd5d4_g6f_rearm_done = 0;

/*
 * G6J3D-R5:
 * Number of iterations of the existing Y6 loop.
 */
const int gd5d4_g4_scan_iters =
    (y_end - y_start) / 6;


                for (
                    int y = y_start;
                    y < y_end - 5;
                    y += 6, my++
                )
                {
                    /*
                     * G6J3D-R5:
                     * timestamp first iteration of each
                     * dynamic scan band.
                     *
                     * No additional YUV read.
                     * No wait.
                     */
                    if (gd5d4_g4_scan_iters > 0)
                    {
                        uint32_t g4_i =
                            gd5d4_g4_active_index;

                        if (
                            g4_i <
                            GD5D4_G4_MAX_RENDER_CALLS
                        )
                        {
                            int band =
                                (
                                    my *
                                    (int)GD5D4_G4_SCAN_BANDS
                                ) /
                                gd5d4_g4_scan_iters;

                            if (
                                band >=
                                (int)GD5D4_G4_SCAN_BANDS
                            )
                                band =
                                    (int)GD5D4_G4_SCAN_BANDS - 1;

                            if (
                                my == 0 ||
                                band !=
                                (
                                    ((my - 1) *
                                     (int)GD5D4_G4_SCAN_BANDS) /
                                    gd5d4_g4_scan_iters
                                )
                            )
                            {
                                gd5d4_g4_scan_band_ms[
                                    g4_i
                                ][band] =
                                    (uint32_t)get_ms_clock();
                            }
                        }
                    }
                    if (
                        !gd5d4_g6f_rearm_done &&
                        my != 0 &&
                        ((my & 7) == 0)
                    )
                    {
                        uint32_t g4_i =
                            gd5d4_g4_active_index;

                        uint32_t rearm_start_ms =
                            0;

                        if (
                            g4_i <
                            GD5D4_G4_MAX_RENDER_CALLS
                        )
                        {
                            rearm_start_ms =
                                (uint32_t)get_ms_clock();
                        }

                        gd5d4_g6f_rearm_done =
                            gd5d4_z31y_g6e_early_rearm();

                        if (
                            g4_i <
                            GD5D4_G4_MAX_RENDER_CALLS
                        )
                        {
                            uint32_t rearm_end_ms =
                                (uint32_t)get_ms_clock();

                            gd5d4_g4_rearm_calls[g4_i]++;

                            gd5d4_g4_rearm_ms[g4_i] +=
                                rearm_end_ms -
                                rearm_start_ms;
                        }
                    }

                    const int has_next =
                        (y + 6 < y_end);

                    /*
                     * Sample the next coarse Y6 row once.
                     *
                     * Across the entire frame this still totals
                     * ~14,400 coarse Y reads, exactly the Z31T/U
                     * base budget.
                     */
                    if (has_next)
                    {
                        uint32_t *next_row =
                            (uint32_t *)(
                                ready_vram +
                                BM2LV_R(y + 6)
                            );

                        for (
                            int mx = 0;
                            mx < x_cells;
                            mx++
                        )
                        {
                            const int lv_x =
                                gd5d4_z31v_xmap[mx];

                            const uint32_t word =
                                next_row[
                                    lv_x >> 1
                                ];

                            const int Y =
                                gd5d4_g11e_pair_luma(word);

                            coarse_next[mx] =
                                gd5d4_z31x_luma_state(Y, zlh, zll);
                        }
                    }

                    uint32_t *out_base =
                        dst +
                        (oy + y) * pitch +
                        ox;

                    /*
                     * y+2/y+4 pointers are prepared once per
                     * coarse row. They are only dereferenced for
                     * cells whose coarse state changes vertically.
                     */
                    uint32_t *ready_row2 =
                        (uint32_t *)(
                            ready_vram +
                            BM2LV_R(y + 2)
                        );

                    uint32_t *ready_row4 =
                        (uint32_t *)(
                            ready_vram +
                            BM2LV_R(y + 4)
                        );

                    for (
                        int mx = 0;
                        mx < x_cells;
                        mx++
                    )
                    {
                        const int x =
                            os.x0 + mx * 4;

                        const int lv_x =
                            gd5d4_z31v_xmap[mx];

                        uint8_t p0 =
                            coarse_cur[mx];

                        uint8_t p1 = p0;
                        uint8_t p2 = p0;

                        /*
                         * Adaptive edge refinement.
                         *
                         * If the two neighbouring Y6 coarse
                         * samples agree, the complete 4x6 cell
                         * stays uniform and costs no extra Y read.
                         *
                         * If they disagree, inspect y+2/y+4.
                         */
                        if (
                            has_next &&
                            gd5d4_z31x_state_class(p0) !=
                            gd5d4_z31x_state_class(
                                coarse_next[mx]
                            )
                        )
                        {
                            uint32_t g4_i =
                                gd5d4_g4_active_index;

                            if (
                                g4_i <
                                GD5D4_G4_MAX_RENDER_CALLS
                            )
                            {
                                gd5d4_g4_refined_cells[g4_i]++;
                            }

                            const uint32_t word2 =
                                ready_row2[
                                    lv_x >> 1
                                ];

                            const uint32_t word4 =
                                ready_row4[
                                    lv_x >> 1
                                ];

                            const int Y2 =
                                gd5d4_g11e_pair_luma(word2);

                            const int Y4 =
                                gd5d4_g11e_pair_luma(word4);

                            p1 =
                                gd5d4_z31x_luma_state(Y2, zlh, zll);

                            p2 =
                                gd5d4_z31x_luma_state(Y4, zlh, zll);
                        }

                        /*
                         * Two bits per 4x2 subcell.
                         *
                         * Z31X two-bit pair state:
                         *   0 = transparent
                         *   1 = OVER feather
                         *   2 = OVER normal
                         *   3 = UNDER normal
                         */
                        const uint8_t packed =
                            (uint8_t)(
                                p0 |
                                (p1 << 2) |
                                (p2 << 4)
                            );

                        const uint8_t old_packed =
                            z19->z31s_delta[my][mx];

                        if (
                            packed ==
                            old_packed &&
                            (!gd5d4_g10f_repaint_alpha || packed == 0)
                        )
                            continue;

                        {
                            uint32_t g4_i =
                                gd5d4_g4_active_index;

                            if (
                                g4_i <
                                GD5D4_G4_MAX_RENDER_CALLS
                            )
                            {
                                gd5d4_g4_changed_cells[g4_i]++;
                            }
                        }

                        z19->z31s_delta[my][mx] =
                            packed;

                        /*
                         * Update only 4x2 subcells whose state
                         * actually changed.
                         */
                        for (
                            int pair = 0;
                            pair < 3;
                            pair++
                        )
                        {
                            const uint8_t old_state =
                                (
                                    old_packed >>
                                    (pair * 2)
                                ) & 3;

                            const uint8_t new_state =
                                (
                                    packed >>
                                    (pair * 2)
                                ) & 3;

                            if (
                                old_state ==
                                new_state &&
                                (!gd5d4_g10f_repaint_alpha || new_state == 0)
                            )
                                continue;

                            {
                                uint32_t g4_i =
                                    gd5d4_g4_active_index;

                                if (
                                    g4_i <
                                    GD5D4_G4_MAX_RENDER_CALLS
                                )
                                {
                                    gd5d4_g4_changed_pairs[g4_i]++;
                                }
                            }

                            const int py =
                                y + pair * 2;

                            /*
                             * Menu wins over Zebra.
                             *
                             * Do not modify a 4x2 Zebra cell if
                             * any pixel in that cell belongs to
                             * the current ML menu.
                             */
                            if (
                                z31y_menu_live &&
                                gd5d4_z31y_menu_cell_covered(
                                    x,
                                    py
                                )
                            )
                                continue;

                            uint32_t *row0 =
                                out_base +
                                (pair * 2) * pitch;

                            uint32_t *row1 =
                                row0 + pitch;

                            /*
                             * Changed pair: retire any old
                             * pattern completely first.
                             */
                            /* GHOST10I: unchanged nontransparent geometry
                             * needs only its colored pixels refreshed for alpha.
                             * Changed geometry still retires the entire old pair.
                             */
                            if (old_state != new_state)
                            {
                                row0[x + 0] = 0;
                                row0[x + 1] = 0;
                                row0[x + 2] = 0;
                                row0[x + 3] = 0;

                                row1[x + 0] = 0;
                                row1[x + 1] = 0;
                                row1[x + 2] = 0;
                                row1[x + 3] = 0;
                            }

                            if (new_state != 0)
                            {
                                const uint32_t draw_color =
                                    (new_state == 1)
                                        ? edge_color
                                        : (
                                            (new_state == 3)
                                                ? under_color
                                                : ready_color
                                          );

                                /*
                                 * Classic ML diagonal phase.
                                 */
                                switch (py & 3)
                                {
                                    case 0:
                                        row0[x + 0] =
                                            draw_color;
                                        row0[x + 1] =
                                            draw_color;
                                        break;

                                    case 1:
                                        row0[x + 1] =
                                            draw_color;
                                        row0[x + 2] =
                                            draw_color;
                                        break;

                                    case 2:
                                        row0[x + 2] =
                                            draw_color;
                                        row0[x + 3] =
                                            draw_color;
                                        break;

                                    default:
                                        row0[x + 3] =
                                            draw_color;
                                        row0[x + 0] =
                                            draw_color;
                                        break;
                                }

                                switch ((py + 1) & 3)
                                {
                                    case 0:
                                        row1[x + 0] =
                                            draw_color;
                                        row1[x + 1] =
                                            draw_color;
                                        break;

                                    case 1:
                                        row1[x + 1] =
                                            draw_color;
                                        row1[x + 2] =
                                            draw_color;
                                        break;

                                    case 2:
                                        row1[x + 2] =
                                            draw_color;
                                        row1[x + 3] =
                                            draw_color;
                                        break;

                                    default:
                                        row1[x + 3] =
                                            draw_color;
                                        row1[x + 0] =
                                            draw_color;
                                        break;
                                }
                            }
                        }
                    }

                    if (has_next)
                    {
                        uint8_t *tmp =
                            coarse_cur;

                        coarse_cur =
                            coarse_next;

                        coarse_next =
                            tmp;
                    }
                }
            }
        }
    }

    if (phase_capture) phase.raster = get_ms_clock();
    if (gd5d4_g10g_active >= 0)
        gd5d4_g10g_rows[gd5d4_g10g_active].scan = (uint32_t)get_ms_clock();
    gd5d4_g4_phase_stamp(
        gd5d4_g4_scan_done_ms
    );

#ifdef FEATURE_HISTOGRAM
    gd5d4_copy_histogram_rgba_cached(
        dst,
        pitch,
        ox,
        oy
    );
#endif

    if (phase_capture) phase.wf0 = get_ms_clock();
#ifdef FEATURE_WAVEFORM
    gd5d4_draw_small_waveform_rgba_cached(
        dst,
        pitch,
        ox,
        oy
    );
    gd5d4_draw_large_waveform_rgba_cached(dst, pitch, ox, oy);
#endif
    if (guide && !gd5d4_layer1_menu_entry_pending && !gui_menu_shown())
        md24_paint(dst + oy*pitch + ox, pitch);
    if (phase_capture) phase.wf1 = get_ms_clock();

    if (
        gd5d4_layer1_menu_entry_pending &&
        (
            gd5d4_z31y_late_handoff_inhibit ||
            (!gd5d4_z31y_transition_bridge_active && !gd5d4_g10t_entry_render)
        )
    )
        return -20;

    /*
     * Z31D:
     * do NOT swap A/B.
     *
     * Flush the cached writes and ask XIMR to re-render the same
     * surface already selected as layer1 input.
     */
    gd5d4_g4_phase_stamp(
        gd5d4_g4_pre_exec_ms
    );

    if (
        gd5d4_g3_trace_active() &&
        !gd5d4_g3_before_execute_ms
    )
    {
        gd5d4_g3_before_execute_ms =
            (uint32_t)get_ms_clock();
    }

    if (gd5d4_z31y_exit_pending &&
        gd5d4_z31y_exit_fade_step >= 2 &&
        gd5d4_z31y_exit_fade_step <= 4)
        gd5d4_g10e_phase[5 + (gd5d4_z31y_exit_fade_step - 2) * 2] =
            (uint32_t)get_ms_clock();
    if (gd5d4_g10g_active >= 0)
        gd5d4_g10g_rows[gd5d4_g10g_active].exec0 = (uint32_t)get_ms_clock();
    if (phase_capture) phase.exec0 = get_ms_clock();
    int g3_execute_rc =
        test31e_5d4_gdraw_execute_visible();
    if (phase_capture) {
        phase.end = get_ms_clock();
        phase.ready_end = DV_VRAM_READY; phase.active_end = DV_VRAM_ACTIVE;
        phase.gen_end = gd5d4_z31p_commit_generation; phase.rc = g3_execute_rc;
        gd5d4_g12c_store(&phase);
    }
    if (gd5d4_g10g_active >= 0)
    {
        volatile struct gd5d4_g10g_record *d =
            &gd5d4_g10g_rows[gd5d4_g10g_active];
        d->exec1 = (uint32_t)get_ms_clock();
        d->ready1 = DV_VRAM_READY;
        d->active1 = DV_VRAM_ACTIVE;
        d->gen1 = gd5d4_z31p_commit_generation;
    }

    gd5d4_g4_phase_stamp(
        gd5d4_g4_post_exec_ms
    );

    if (
        gd5d4_g3_trace_active() &&
        !gd5d4_g3_after_execute_ms
    )
    {
        gd5d4_g3_after_execute_ms =
            (uint32_t)get_ms_clock();

        gd5d4_g3_execute_rc =
            (uint32_t)g3_execute_rc;
    }

    /*
     * GHOST09A:
     * frame-driven post-ML fade.
     *
     * No timer and no sleeps. Failed XIMR executes do not advance
     * the lifecycle and therefore cannot prematurely unlock DELETE.
     */
    return g3_execute_rc;
}
#endif


#ifdef FEATURE_WAVEFORM
/*
 * GD-D6-ZEBRA27J-A-FULLSCREEN-XIMR
 *
 * Fullscreen Waveform keeps upstream's exclusive semantics:
 * Zebra is not composited while Fullscreen is selected.
 *
 * Avoid an additional ~1.4 MiB RGBA cache.  hist_build() already
 * produces the compact 180x120 Waveform analysis buffer; expand
 * that directly into the inactive dedicated layer1 backbuffer.
 */
static int
gd5d4_render_fullscreen_waveform_rgba_locked(void)
{
    if (!waveform_draw || waveform_size != 2)
        return -30;

    if (gd5d4_layer1_menu_entry_pending && !gd5d4_graph_entry_allowed())
        return -20;

    /*
     * Preserve upstream Fullscreen half-shutter semantics:
     * temporarily hide the graph rather than presenting stale data.
     */
    if (get_halfshutter_pressed())
    {
        uint32_t *blank = 0;
        uint32_t pitch = 0;
        uint32_t ox = 0;
        uint32_t oy = 0;

        int rc =
            test149_5d4_gdraw_begin_rgba(
                &blank,
                &pitch,
                &ox,
                &oy
            );

        if (rc != 0 || !blank)
            return rc ? rc : -31;

        if (gd5d4_layer1_menu_entry_pending && !gd5d4_graph_entry_allowed())
            return -20;

        return test149_5d4_gdraw_present_rgba();
    }

    /*
     * One low-cadence YUV scan.
     * Histogram may also be enabled in configuration, but upstream
     * intentionally does not DISPLAY Histogram in Fullscreen mode.
     */
    hist_build();

    if (!waveform)
        return -32;

    if (gd5d4_layer1_menu_entry_pending && !gd5d4_graph_entry_allowed())
        return -20;

    uint32_t *dst = 0;
    uint32_t pitch = 0;
    uint32_t ox = 0;
    uint32_t oy = 0;

    /*
     * begin_rgba() clears the complete visible 720x480 region.
     * Fullscreen subsequently overwrites every logical pixel.
     */
    int rc =
        test149_5d4_gdraw_begin_rgba(
            &dst,
            &pitch,
            &ox,
            &oy
        );

    if (rc != 0 || !dst)
        return rc ? rc : -33;

    gd5d4_waveform_palette_init();


    /* WAVEFORM01: classify each compact cell once, then expand its exact
     * RGBA value to the same 4x4 block. Preserve source, palette, fade and
     * presentation order; no additional cache or memory allocation.
     */
    for (int src_y = WAVEFORM_HEIGHT - 1; src_y >= 0; src_y--)
    {
        const int wf_row = WAVEFORM_HEIGHT - src_y - 1;
        for (int x = 0; x < WAVEFORM_WIDTH; x++)
        {
            uint32_t count = (waveform[x + wf_row * WAVEFORM_WIDTH] * 42U) >> 7;
            int pal;
            if (count > 37U) pal = COLOR_RED;
            else if (count > 0U) pal = count + 43;
            else if (src_y == ((WAVEFORM_HEIGHT * 1) >> 2)) pal = COLOR_BLUE;
            else if (src_y == ((WAVEFORM_HEIGHT * 2) >> 2)) pal = 0xE;
            else if (src_y == ((WAVEFORM_HEIGHT * 3) >> 2)) pal = COLOR_BLUE;
            else pal = waveform_bg;
            const uint32_t rgba = gd5d4_graph_fade_rgba(gd5d4_waveform_rgba_lut[pal & 0xFF]);
            for (int ky = 0; ky < 4; ky++)
            {
                uint32_t *out = dst + (oy + src_y * 4 + ky) * pitch + ox + x * 4;
                out[0] = rgba; out[1] = rgba; out[2] = rgba; out[3] = rgba;
            }
        }
    }

    if (gd5d4_layer1_menu_entry_pending && !gd5d4_graph_entry_allowed())
        return -20;

    return test149_5d4_gdraw_present_rgba();
}
#endif


/* GHOST12A: upstream RGB semantics in dedicated 5D4 layer1.
 * Baseline scope RGB alone. No reuse of the two-bit Luma delta cache.
 */
/* GHOST12F: bounded lazy-allocated capture; manual export inside ML only.
 * Generation and pointer changes are ordering clues, not source frame age.
 * All shared capture state is accessed under the existing BMP lock.
 */
static MENU_SELECT_FUNC(gd5d4_g12c_arm)
{
    (void)priv; (void)delta;
    int allowed = 0;
    BMP_LOCK(
        if (gui_menu_shown()) {
            gd5d4_g12c_armed = 0;
            gd5d4_g12c_count = 0;
            allowed = 1;
        }
    );
    if (!allowed) return;
    /* Allocated once, only from an explicit menu action after boot.
     * Retain until shutdown: no worker can race with a free/reallocation.
     * Count stays zero and capture stays stopped on allocation failure.
     */
    if (!gd5d4_g12c_rows)
        gd5d4_g12c_rows = malloc(sizeof(*gd5d4_g12c_rows) * GD5D4_G12C_MAX);
    BMP_LOCK(
        if (gui_menu_shown() && gd5d4_g12c_rows)
            gd5d4_g12c_armed = 1;
    );
}
static MENU_SELECT_FUNC(gd5d4_g12c_save)
{
    (void)priv; (void)delta;
    unsigned n = 0;
    int allowed = 0;
    BMP_LOCK(
        if (gui_menu_shown()) {
            gd5d4_g12c_armed = 0;
            n = gd5d4_g12c_count;
            allowed = 1;
        }
    );
    if (!allowed) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/Z12CTIME.TXT");
    if (!f) return;
    my_fprintf(f, "GRAPHS15 RAM_PHASES count=%08x ms hex cfg:alpha8,wf2,hist,exit,entry,info2,zebra\n", n);
    for (unsigned i = 0; i < n; i++) {
        const struct gd5d4_g12c_row *d = &gd5d4_g12c_rows[i];
        my_fprintf(f, "%08x start=%08x begin=%08x clear=%08x raster=%08x end=%08x src=%08x ready_end=%08x active_end=%08x gen0=%08x gen1=%08x wf0=%08x wf1=%08x exec0=%08x cfg=%08x rc=%d\n",
            i, d->start, d->begin, d->clear, d->raster, d->end,
            d->source, d->ready_end, d->active_end, d->gen_start, d->gen_end,
            d->wf0, d->wf1, d->exec0, d->config, d->rc);
    }
    FIO_CloseFile(f);
}

static int gd5d4_g12a_rgb_only(void)
{
    return zebra_draw && zebra_colorspace == 1 && !hist_draw && !waveform_draw;
}

static unsigned int gd5d4_g12a_rgb_state(int Y, int R, int G, int B, int hi, int lo)
{
    if (Y < lo) return 8U;
    return (R > hi ? 4U : 0U) | (G > hi ? 2U : 0U) | (B > hi ? 1U : 0U);
}

static int gd5d4_g12a_render_rgb_locked(void)
{
    if (!gd5d4_g12a_rgb_only() || gui_menu_shown() || gd5d4_z31y_menu_active) return -32;
    if (gd5d4_layer1_menu_entry_pending && !gd5d4_graph_entry_allowed()) return -20;
    if (!lv_luma_is_accurate() || !(zebra_rec || NOT_RECORDING)) return -33;
    /* GRAPHS12: keep RGB exit source policy aligned with Luma. */
    const int use_active = gd5d4_z31y_transition_bridge_active ||
        gd5d4_g10t_entry_render || gd5d4_g11i_info_render == 1;
    /* Exclude entry/exit/INFO fades: measure ordinary RGB tracking. */
    const int capture = 0 && gd5d4_g12c_armed && !use_active &&
        !gd5d4_z31y_exit_pending && !gd5d4_g11i_info_render &&
        !gd5d4_layer1_menu_entry_pending && gd5d4_fad05_alpha_scale_5d4 == 255U;
    struct gd5d4_g12c_row trace = {0};
    if (capture) { trace.start = get_ms_clock(); trace.gen_start = gd5d4_z31p_commit_generation; }
    uint32_t address = use_active ? DV_VRAM_ACTIVE : DV_VRAM_READY;
    struct vram_info *lv_info = get_yuv422_vram();
    if (!lv_info || !address) return -34;
    uint8_t *source = (uint8_t *)CACHEABLE(address);
    uint32_t *dst = 0, pitch = 0, ox = 0, oy = 0;
    int rc = test31d_5d4_gdraw_begin_visible_rgba(&dst, &pitch, &ox, &oy);
    if (rc != 0 || !dst) return rc ? rc : -35;
    if (capture) { trace.begin = get_ms_clock(); trace.source = address; }
    const int off = get_y_skip_offset_for_overlays();
    const int x0 = COERCE(os.x0, 0, 720), x1 = COERCE(os.x_max, 0, 720);
    const int y0 = COERCE(os.y0 + off, 0, 480), y1 = COERCE(os.y_max - off, 0, 480);
    /* GHOST12J: reuse Luma's per-physical-surface byte cache at full opacity.
     * A reserved menu-generation value distinguishes RGB from Luma. Luma
     * already invalidates any nonzero generation on return to ordinary LV.
     * Geometry is packed only within exact bounded fields; other layouts
     * and all transitions take the unconditional raster path.
     */
    struct gd5d4_z19_state *rgb_cache = 0;
    uint32_t rgb_geometry = 0;
    int rgb_valid = 0;
    if (!use_active && !gd5d4_z31y_exit_pending && !gd5d4_g11i_info_render &&
        !gd5d4_layer1_menu_entry_pending && gd5d4_fad05_alpha_scale_5d4 == 255U &&
        x0 == 0 && x1 == 720 && y0 == 0 && y1 == 480 &&
        pitch < 2048U && ox < 1024U && oy < 1024U)
    {
        rgb_cache = gd5d4_z19_select(dst);
        rgb_geometry = pitch | (ox << 11) | (oy << 21);
        rgb_valid = !rgb_cache->full_clear && rgb_cache->z31s_delta_valid &&
            rgb_cache->z31y_menu_generation == 0xFFFFFFFFU &&
            rgb_cache->count == rgb_geometry;
    }
    else gd5d4_z19_reset = 1;
    /* GHOST12H: the sampled rectangle is completely overwritten below,
     * including transparent cells. Clear only its complement to retire menu
     * pixels and previous layouts; empty rectangles require a full clear.
     */
    for (int y = 0; y < 480; y++)
    {
        uint32_t *out = dst + (oy + y) * pitch + ox;
        if (y < y0 || y >= y1 || x0 >= x1)
            memset(out, 0, 720U * sizeof(uint32_t));
        else
        {
            if (x0) memset(out, 0, x0 * sizeof(uint32_t));
            if (x1 < 720) memset(out + x1, 0, (720 - x1) * sizeof(uint32_t));
        }
    }
    if (capture) trace.clear = get_ms_clock();
    const int hi = zebra_level_hi * 255 / 100 - 1;
    const int lo = zebra_level_lo * 255 / 100;
    uint32_t pixels[4][9][4];
    for (unsigned phase = 0; phase < 4; phase++)
        for (unsigned state = 0; state < 9; state++)
        {
            uint32_t packed = (uint32_t)zebra_rgb_color(state == 8, state & 4, state & 2, state & 1, phase);
            for (unsigned k = 0; k < 4; k++)
            {
                unsigned pal = (packed >> (k * 8U)) & 0xFFU;
                pixels[phase][state][k] = pal ? gd5d4_graph_fade_rgba(indexed2rgb(pal)) : 0;
            }
        }
    for (int y = y0; y < y1; y += 2)
    {
        const uint32_t *row = (const uint32_t *)(source + BM2LV_R(y));
        for (int x = x0; x < x1; x += 4)
        {
            uint32_t word = row[(x * 5) >> 3];
            int Y, R, G, B;
            COMPUTE_UYVY2YRGB(word, Y, R, G, B);
            unsigned state = gd5d4_g12a_rgb_state(Y, R, G, B, hi, lo);
            if (rgb_cache)
            {
                uint8_t *prior = &rgb_cache->z31s_delta[y >> 1][x >> 2];
                if (rgb_valid && *prior == state) continue;
                *prior = state;
            }
            for (int dy = 0; dy < 2 && y + dy < y1; dy++)
            {
                uint32_t *out = dst + (oy + y + dy) * pitch + ox;
                const uint32_t *cell = pixels[(y + dy) & 3][state];
                if (x + 4 <= x1)
                {
                    out[x] = cell[0];
                    out[x + 1] = cell[1];
                    out[x + 2] = cell[2];
                    out[x + 3] = cell[3];
                }
                else
                    for (int dx = 0; x + dx < x1; dx++)
                        out[x + dx] = cell[dx];
            }
        }
    }
    if (rgb_cache)
    {
        rgb_cache->z31y_menu_generation = 0xFFFFFFFFU;
        rgb_cache->count = rgb_geometry;
        rgb_cache->full_clear = 0;
        rgb_cache->z31s_delta_valid = 1;
    }
    if (capture) trace.raster = get_ms_clock();
    if (gui_menu_shown() || gd5d4_z31y_menu_active ||
        (gd5d4_layer1_menu_entry_pending && !gd5d4_graph_entry_allowed())) return -20;
    rc = test31e_5d4_gdraw_execute_visible();
    if (capture) {
        trace.end = get_ms_clock(); trace.rc = rc;
        trace.ready_end = DV_VRAM_READY; trace.active_end = DV_VRAM_ACTIVE;
        trace.gen_end = gd5d4_z31p_commit_generation;
        gd5d4_g12c_store(&trace);
    }
    return rc;
}

/* FOCUS01: RGBA dots from the local upstream Laplacian and color map.
 * Standalone only, BMP_LOCK owned; no writes to Canon YUV or legacy BMP.
 */

#ifdef CONFIG_5D4

/*
 * LIVEGND MASK01-B
 *
 * Dedicated static RGBA renderer.
 *
 * No YUV access is required: this is only a visual guide.
 * The existing 5D4 visible-layer lifecycle owns begin/execute.
 */
static int
gd5d4_render_live_gnd_locked(void)
{
    if (!gd5d4_live_gnd_scope())
        return -40;

    if (!(global_draw & 1))
        return -41;

    if (
        gui_menu_shown() ||
        gd5d4_z31y_menu_active
    )
        return -20;

    if (
        gd5d4_layer1_menu_entry_pending &&
        !gd5d4_graph_entry_allowed()
    )
        return -20;

    /*
     * Ordinary publication requires stable LiveView.
     *
     * Entry bridge / fade is already an established 5D4 lifecycle
     * and may temporarily run through the invisible 0x4A host.
     */
    if (
        !gd5d4_g10t_entry_render &&
        !gd5d4_z31y_transition_bridge_active &&
        (
            !lv_5d4 ||
            lv_paused ||
            !DISPLAY_IS_ON ||
            PLAY_OR_QR_MODE ||
            CURRENT_GUI_MODE != 0 ||
            gui_state != GUISTATE_IDLE ||
            !job_state_ready_to_take_pic()
        )
    )
        return -42;

    uint32_t *dst = 0;
    uint32_t pitch = 0;
    uint32_t ox = 0;
    uint32_t oy = 0;

    int rc =
        test31d_5d4_gdraw_begin_visible_rgba(
            &dst,
            &pitch,
            &ox,
            &oy
        );

    if (rc != 0 || !dst)
        return rc ? rc : -43;

    /*
     * Standalone MASK01 owns the whole logical ML layer.
     * Start from transparent on every prototype frame so no
     * menu/overlay pixels can survive lifecycle transitions.
     */
    for (unsigned y = 0; y < 480U; y++)
    {
        memset(
            dst + (oy + y) * pitch + ox,
            0,
            720U * sizeof(uint32_t)
        );
    }

    const int center_y = 240;

    /*
     * Hard: narrow transition.
     * Soft: deliberately wide transition.
     *
     * These widths are visual placeholders only; they do not yet
     * represent a calibrated optical GND profile.
     */
    const int half_width =
        live_gnd_soft ? 72 : 12;

    const int top =
        MAX(0, center_y - half_width);

    const int bottom =
        MIN(479, center_y + half_width);

    const int span =
        MAX(1, bottom - top);

    uint32_t cyan =
        gd5d4_graph_fade_rgba(
            indexed2rgb(COLOR_CYAN)
        );

    uint32_t white =
        gd5d4_graph_fade_rgba(
            indexed2rgb(COLOR_WHITE)
        );

    /*
     * Ordered sparse mask:
     *
     * upper edge = denser
     * lower edge = progressively transparent
     *
     * We intentionally use holes rather than a full opaque fill,
     * so the Canon LiveView scene remains readable underneath.
     */
    for (int y = top; y <= bottom; y++)
    {
        uint32_t *row =
            dst +
            (oy + y) * pitch +
            ox;

        int density =
            ((bottom - y) * 7) /
            span;

        for (int x = 0; x < 720; x++)
        {
            int phase =
                (x + ((y & 7) * 3)) & 7;

            if (phase < density)
                row[x] = cyan;
        }
    }

    /*
     * Reference line used by the future position/angle editor.
     */
    {
        uint32_t *row =
            dst +
            (oy + center_y) * pitch +
            ox;

        for (int x = 0; x < 720; x++)
            row[x] = white;
    }

    /*
     * Recheck ownership immediately before publication.
     */
    if (
        gui_menu_shown() ||
        gd5d4_z31y_menu_active ||
        (
            gd5d4_layer1_menu_entry_pending &&
            !gd5d4_graph_entry_allowed()
        )
    )
        return -20;

    if (
        !gd5d4_g10t_entry_render &&
        !gd5d4_z31y_transition_bridge_active &&
        (
            !lv_5d4 ||
            lv_paused ||
            !DISPLAY_IS_ON ||
            PLAY_OR_QR_MODE ||
            CURRENT_GUI_MODE != 0 ||
            gui_state != GUISTATE_IDLE ||
            !job_state_ready_to_take_pic()
        )
    )
        return -42;

    return
        test31e_5d4_gdraw_execute_visible();
}

#endif


static int gd5d4_render_focus_locked(void)
{
    static int thr = 50, increment = 1, delta = 0;
    struct vram_info *v = get_yuv422_vram();
    const uint32_t addr = (gd5d4_z31y_transition_bridge_active || gd5d4_g10t_entry_render || gd5d4_g11i_info_render == 1)
        ? DV_VRAM_ACTIVE : DV_VRAM_READY;
    if (!gd5d4_focus_scope() || !v || !addr || v->pitch < 1800) return -35;
    /* FOCUS04: read Canon's actual INFO mode at both publication gates;
     * the cached lv_disp_mode can lag native INFO when no fade intercepts it.
     */
    if (LV_OVERLAYS_MODE != LV_OVERLAYS_MODE_CLEAN) return -37;
    if (gui_menu_shown() || gd5d4_z31y_menu_active ||
        (gd5d4_layer1_menu_entry_pending && !gd5d4_graph_entry_allowed())) return -20;
    /* FOCUS02: never publish over a Canon shooting/review transition.
     * Entry fade may own the invisible 0x4A host; ordinary frames need idle LV.
     */
    if (!gd5d4_g10t_entry_render && !gd5d4_z31y_transition_bridge_active &&
        (!lv_5d4 || lv_paused || !DISPLAY_IS_ON || PLAY_OR_QR_MODE ||
         CURRENT_GUI_MODE != 0 || gui_state != GUISTATE_IDLE ||
         !job_state_ready_to_take_pic())) return -36;
    uint32_t *dst = 0, pitch = 0, ox = 0, oy = 0;
    int rc = test31d_5d4_gdraw_begin_visible_rgba(&dst, &pitch, &ox, &oy);
    if (rc || !dst) return rc ? rc : -1;
    /* FOCUS04: same visible-surface publication as Zebra. Reuse its
     * per-surface storage exclusively for up to 2000 packed dot coordinates.
     * Foreign contents/layouts and interrupted frames take a full clear.
     */
    struct gd5d4_z19_state *st = gd5d4_z19_select(dst);
    const uint32_t layout = (ox & 0xffffU) | (oy << 16);
    if (st->full_clear || st->z31y_menu_generation != 0xfffffffeU ||
        st->delta_valid != (int)pitch || (uint32_t)st->z31s_delta_valid != layout ||
        st->count > 2000U) {
        for (int y = 0; y < 480; y++)
            memset(dst + (oy + y) * pitch + ox, 0, 720 * sizeof(uint32_t));
    } else {
        for (uint32_t i = 0; i < st->count; i++) {
            const struct gd5d4_z19_run *q = &st->runs[i];
            uint32_t pos = q->x0 | ((uint32_t)q->x1 << 8) | ((uint32_t)q->y2 << 16);
            unsigned int y = pos / 720U, x = pos % 720U;
            uint32_t *out = dst + (oy + y) * pitch + ox + x;
            out[0] = out[1] = out[pitch] = out[pitch + 1] = 0;
        }
    }
    st->count = 0;
    st->full_clear = 1; /* Remains invalid if a guard or execute rejects frame. */
    const uint8_t *source = (const uint8_t *)CACHEABLE(addr);
    const int off = get_y_skip_offset_for_overlays();
    const int x0 = MAX(os.x0 + 8, 8), x1 = MIN(os.x_max - 8, 712);
    const int y0 = MAX(os.y0 + off + 8, 8), y1 = MIN(os.y_max - off - 8, 472);
    int samples = 0, over = 0, dots = 0;
    for (int y = y0; y < y1; y += 3) {
        const uint8_t *row = source + BM2LV_R(y);
        for (int x = x0; x < x1; x += 2) {
            const uint8_t *pixel = row + ((x * 900) / 720) * 2 + 1;
            int e = calc_peak(pixel, v->pitch);
            samples++;
            if (e < thr) continue;
            over++;
            if (dots++ >= 2000) continue;
            uint32_t color = gd5d4_graph_fade_rgba(indexed2rgb(get_focus_color(thr, e)));
            uint32_t *out = dst + (oy + y) * pitch + ox + x;
            out[0] = out[1] = color; out[pitch] = out[pitch + 1] = color;
            uint32_t pos = y * 720U + x;
            struct gd5d4_z19_run *q = &st->runs[st->count++];
            q->x0 = pos; q->x1 = pos >> 8; q->y2 = pos >> 16;
        }
    }
    /* Keep contrast classification stable across the opacity sequence.
     * Fresh source geometry is still sampled at every level.
     */
    if (samples && !gd5d4_layer1_menu_entry_pending &&
        !gd5d4_z31y_exit_pending && !gd5d4_g11i_info_render) {
        int previous = thr;
        if (1000 * over / samples > focus_peaking_pthr) {
            increment = delta > 0 ? increment + 1 : 1; thr += increment;
        } else {
            increment = delta < 0 ? increment + 1 : 1; thr -= increment;
        }
        increment = COERCE(increment, -5, 5); thr = COERCE(thr, 15, 255);
        delta = thr - previous;
    }
    /* FOCUS04: read Canon's actual INFO mode at both publication gates;
     * the cached lv_disp_mode can lag native INFO when no fade intercepts it.
     */
    if (LV_OVERLAYS_MODE != LV_OVERLAYS_MODE_CLEAN) return -37;
    if (gui_menu_shown() || gd5d4_z31y_menu_active ||
        (gd5d4_layer1_menu_entry_pending && !gd5d4_graph_entry_allowed())) return -20;
    /* FOCUS02: never publish over a Canon shooting/review transition.
     * Entry fade may own the invisible 0x4A host; ordinary frames need idle LV.
     */
    if (!gd5d4_g10t_entry_render && !gd5d4_z31y_transition_bridge_active &&
        (!lv_5d4 || lv_paused || !DISPLAY_IS_ON || PLAY_OR_QR_MODE ||
         CURRENT_GUI_MODE != 0 || gui_state != GUISTATE_IDLE ||
         !job_state_ready_to_take_pic())) return -36;
    rc = test31e_5d4_gdraw_execute_visible();
    if (!rc) {
        st->z31y_menu_generation = 0xfffffffeU;
        st->delta_valid = pitch;
        st->z31s_delta_valid = layout;
        st->full_clear = 0;
    }
    return rc;
}

static int
gd5d4_render_histogram_content_locked(void)
{
#ifdef CONFIG_5D4
    if (gd5d4_live_gnd_scope())
        return gd5d4_render_live_gnd_locked();
#endif

    if (gd5d4_focus_scope()) return gd5d4_render_focus_locked();
    if (gd5d4_g12a_rgb_only()) return gd5d4_g12a_render_rgb_locked();
#ifdef FEATURE_WAVEFORM
    /*
     * Fullscreen owns the entire dedicated layer1 frame.
     * Do this before considering any Zebra fast path.
     */
    if (WAVEFORM_FULLSCREEN)
        return
            gd5d4_render_fullscreen_waveform_rgba_locked();
#endif
#ifdef FEATURE_WAVEFORM
    /* GRAPHS11: split-scope analysis belongs exclusively to low priority;
     * the fast path consumes the published cache, including INFO/ML fades.
     */
    if (waveform_draw && waveform_size <= 1 && !hist_draw &&
        !gd5d4_g11_waveform_split_scope())
        gd5d4_waveform_cache_refresh();
#endif
#ifdef FEATURE_ZEBRA
    /*
     * GD-D6-ZEBRA27H-A:
     *
     * Direct READY-driven RGBA supports:
     * - Zebra
     * - Zebra + Small Waveform
     * - Zebra + Large Waveform
     * - Zebra + YUV Histogram
     * - Zebra + YUV Histogram + Small Waveform
     * - Zebra + YUV Histogram + Large Waveform
     *
     * RAW Histogram remains legacy.
     * Fullscreen Waveform uses its own exclusive direct-RGBA path.
     */
    if (
        (zebra_draw || hist_draw || waveform_draw) &&
        (!zebra_draw || zebra_colorspace == 0) &&
        (!waveform_draw || waveform_size <= 1) &&
        (!hist_draw || hist_type < 2)
    )
    {
        return gd5d4_render_zebra_luma_rgba_locked();
    }
#endif
    if (gd5d4_layer1_menu_entry_pending && !gd5d4_graph_entry_allowed())
        return -20;

    hist_build();

    int publish_rc = -1;

    BMP_LOCK(
        uint8_t *src = bmp_vram();

        if (src)
        {
            /*
             * Start from a clean transparent indexed frame.
             * Never inherit stale ML-menu pixels.
             */
            for (uint32_t y = 0; y < 480; y++)
                memset(src + BM(0, y), 0, 720);

            /*
             * GD-D6-ZEBRA1-LUMA:
             * full-frame Zebra first; graphs are subsequently
             * rendered on top of it.
             */
#ifdef FEATURE_ZEBRA
            gd5d4_draw_zebra_luma_locked(src);
#endif

            /*
             * Keep the hardware-validated Histogram placement.
             */
#ifdef FEATURE_HISTOGRAM
            if (hist_draw)
                hist_draw_image(560, 80);
#endif

            /*
             * GD-D6-WAVE1-R1:
             * render Small Waveform into the same indexed frame.
             * 180x54 at x=360 leaves separation from Histogram.
             */
#ifdef FEATURE_WAVEFORM
            /*
             * Z27D:
             * the dedicated 5D4 graph renderer currently has only
             * hardware-tested geometry for Small Waveform.
             */
            if (waveform_draw && waveform_size == 0)
                waveform_draw_image(360, 80, 54);
#endif

            publish_rc =
                gd5d4_publish_indexed_layer1_locked(src);
        }
    )

    if (publish_rc == 0)
        ml_refresh_display_needed = 0;

    return publish_rc;
}


/*
 * Z31Y-B:
 * TESTLV6 menu and READY Zebra share dedicated layer1.
 */
/* GHOST10T: fresh YUV analysis for each entry alpha level.
 * No new semaphore wait/FIO; same lock as old rescale transactions.
 * Failed render skips later levels; menu keeps final inhibit/clear handoff.
 */
/* GHOST11D: recheck menu ownership under BMP_LOCK before any buffer
 * operation. A menu-live frame sampled before a feature toggle must not
 * fall through to the clearing/indexed renderer after Zebra becomes OFF.
 */
static int gd5d4_g11d_menu_render_allowed(void)
{
    if (!gui_menu_shown() && !gd5d4_z31y_menu_active)
        return 1;
    return gui_menu_shown() && gd5d4_z31y_menu_active &&
        lv_5d4 && DISPLAY_IS_ON && lv_disp_mode == 0 && !lv_paused &&
        CURRENT_GUI_MODE == 0x4A && (global_draw & 1) &&
        zebra_draw && zebra_colorspace == 0 && !hist_draw && !waveform_draw;
}

static int gd5d4_render_histogram_frame(void)
{
    if (gd5d4_g11i_info_busy && !gd5d4_g11i_info_render) return -23;
    if (!gd5d4_g11d_menu_render_allowed()) return -22;
    if (gd5d4_layer1_menu_entry_pending && !gd5d4_graph_entry_allowed()) return -20;
    if (
        gd5d4_z31y_exit_pending &&
        gd5d4_z31y_exit_fade_step == 1 &&
        !gd5d4_z31y_exit_buffers_cleared &&
        !gui_menu_shown() &&
        CURRENT_GUI_MODE == 0
    )
    {
        if (!gd5d4_g10e_phase[2])
            gd5d4_g10e_phase[2] = (uint32_t)get_ms_clock();
        gd5d4_g10j_stamp(14, 0);
        int gd5d4_g10_clear_rc =
            test26e_5d4_gdraw_clear_both_keepalive();
        gd5d4_g10j_stamp(15, (uint32_t)gd5d4_g10_clear_rc);
        gd5d4_g10e_phase[3] = (uint32_t)get_ms_clock();

        if (gd5d4_g10_clear_rc != 0)
            return gd5d4_g10_clear_rc;

        gd5d4_z19_reset = 1;
        gd5d4_z31y_exit_buffers_cleared = 1;

        if (!gd5d4_g10c_clear_ms)
        {
            gd5d4_g10c_clear_ms =
                (uint32_t)get_ms_clock();
        }
    }

    int rc = gd5d4_render_histogram_content_locked();
    if (
        rc == 0 &&
        gd5d4_z31y_exit_pending &&
        !gui_menu_shown() &&
        CURRENT_GUI_MODE == 0
    )
    {
        if (!gd5d4_g10c_postexit_zebra_ms)
        {
            gd5d4_g10c_postexit_zebra_ms =
                (uint32_t)get_ms_clock();
        }

        if (gd5d4_z31y_exit_fade_step >= 1 &&
            gd5d4_z31y_exit_fade_step <= 4 &&
            gd5d4_z31y_exit_buffers_cleared &&
            !gd5d4_z31y_menu_active)
        {
            if (gd5d4_z31y_exit_buffers_cleared && !gd5d4_g10e_phase[4])
                gd5d4_g10e_phase[4] = (uint32_t)get_ms_clock();
            gd5d4_z31y_exit_fade_presented();
        }

        /*
         * GHOST10F releases after four successful live fade frames.
         */
        if (
            !gd5d4_z31y_exit_pending &&
            !gd5d4_g10c_release_ms
        )
        {
            gd5d4_g10c_release_ms =
                (uint32_t)get_ms_clock();
        }
    }

    return rc;
}

int gd5d4_z31y_zebra_only_scope_now(void);
int gd5d4_g10t_entry_fade_frame(unsigned int alpha)
{
    int rc = -20;
    if (alpha != 192U && alpha != 128U && alpha != 64U) return -21;
    BMP_LOCK(
        if (gd5d4_layer1_menu_entry_pending &&
            !gd5d4_z31y_exit_pending && !gd5d4_z31y_menu_active &&
            !gui_menu_shown() && !gd5d4_z31y_late_handoff_inhibit &&
            gd5d4_z31y_zebra_only_scope_now())
        {
            gd5d4_fad05_alpha_scale_5d4 = alpha;
            gd5d4_g10t_entry_render = 1;
            rc = gd5d4_render_histogram_frame();
            gd5d4_g10t_entry_render = 0;
        }
    )
    return rc;
}

static int
gd5d4_render_histogram_frame_serialized(void)
{
    int rc = -1;

    int g3_trace =
        gd5d4_g3_trace_active();

    uint32_t g4_i =
        0xFFFFFFFF;

    uint32_t enter_ms = 0;

    if (g3_trace)
    {
        enter_ms =
            (uint32_t)get_ms_clock();

        uint32_t i =
            gd5d4_g4_count;

        if (i < GD5D4_G4_MAX_RENDER_CALLS)
        {
            g4_i = i;

            gd5d4_g4_enter_ms[i] =
                enter_ms;

            gd5d4_g4_lock_ms[i] = 0;
            gd5d4_g4_render_ret_ms[i] = 0;
            gd5d4_g4_return_ms[i] = 0;

            gd5d4_g4_gen[i] =
                gd5d4_z31p_commit_generation;

            gd5d4_g4_gui[i] =
                (uint32_t)CURRENT_GUI_MODE;

            gd5d4_g4_menu_shown[i] =
                gui_menu_shown() ? 1U : 0U;

            gd5d4_g4_menu_active[i] =
                gd5d4_z31y_menu_active
                    ? 1U
                    : 0U;

            gd5d4_g4_rc[i] =
                0xFFFFFFFF;

            gd5d4_g4_begin_done_ms[i] = 0;
            gd5d4_g4_prep_done_ms[i] = 0;
            gd5d4_g4_scan_done_ms[i] = 0;
            gd5d4_g4_pre_exec_ms[i] = 0;
            gd5d4_g4_post_exec_ms[i] = 0;

            gd5d4_g4_full_clear[i] = 0;
            gd5d4_g4_refined_cells[i] = 0;
            gd5d4_g4_changed_cells[i] = 0;
            gd5d4_g4_changed_pairs[i] = 0;
            gd5d4_g4_rearm_calls[i] = 0;
            gd5d4_g4_rearm_ms[i] = 0;

            for (
                int b = 0;
                b < (int)GD5D4_G4_SCAN_BANDS;
                b++
            )
            {
                gd5d4_g4_scan_band_ms[i][b] = 0;
            }

            gd5d4_g4_sync0_ms[i] = 0;
            gd5d4_g4_sync1_ms[i] = 0;
            gd5d4_g4_ximr_ms[i] = 0;

            gd5d4_g4_count =
                i + 1;
        }
        else
        {
            gd5d4_g4_dropped++;
        }

        /*
         * Preserve G3 first-event semantics.
         */
        if (!gd5d4_g3_serial_enter_ms)
            gd5d4_g3_serial_enter_ms =
                enter_ms;
    }

    int g10g_i = -1;
    uint32_t g10g_request = 0;
    if (gd5d4_g10m_capture())
        g10g_request = (uint32_t)get_ms_clock();
    int g10e_sample = gd5d4_z31y_exit_pending &&
        gd5d4_z31y_exit_fade_step == 1 && !gd5d4_g10e_phase[4];
    if (g10e_sample)
    {
        gd5d4_g10e_attempts++;
        if (!gd5d4_g10e_phase[0])
            gd5d4_g10e_phase[0] = (uint32_t)get_ms_clock();
    }
    BMP_LOCK(
        /* First exit attempts remain unsampled. Post rows are >=90ms
         * apart, so gaps in these records do not imply renderer stalls. */
        if (g10g_request && gd5d4_g10m_capture() &&
            (gd5d4_z31y_exit_pending || !gd5d4_g10p_sample_ms ||
             (uint32_t)(g10g_request - gd5d4_g10p_sample_ms) >=
                 GD5D4_G10P_SAMPLE_MS))
        {
            if (gd5d4_g10g_count < GD5D4_G10G_MAX)
            {
                gd5d4_g10p_sample_ms = g10g_request;
                g10g_i = (int)gd5d4_g10g_count++;
                memset((void *)&gd5d4_g10g_rows[g10g_i], 0,
                    sizeof(gd5d4_g10g_rows[g10g_i]));
                gd5d4_g10g_rows[g10g_i].step = gd5d4_z31y_exit_fade_step;
                gd5d4_g10g_rows[g10g_i].request = g10g_request;
                gd5d4_g10g_rows[g10g_i].lock = (uint32_t)get_ms_clock();
                gd5d4_g10g_rows[g10g_i].rc = 0x7fffffffU;
                gd5d4_g10g_active = g10g_i;
            }
            else
                gd5d4_g10g_dropped++;
        }
        if (g10e_sample && !gd5d4_g10e_phase[1])
            gd5d4_g10e_phase[1] = (uint32_t)get_ms_clock();
        uint32_t lock_ms = 0;

        if (g3_trace)
        {
            lock_ms =
                (uint32_t)get_ms_clock();

            if (g4_i != 0xFFFFFFFF)
                gd5d4_g4_lock_ms[g4_i] =
                    lock_ms;

            if (!gd5d4_g3_serial_lock_ms)
                gd5d4_g3_serial_lock_ms =
                    lock_ms;
        }

        if (g4_i != 0xFFFFFFFF)
            gd5d4_g4_active_index =
                g4_i;

        rc =
            gd5d4_render_histogram_frame();
        if (g10g_i >= 0)
        {
            gd5d4_g10g_rows[g10g_i].render_ret = (uint32_t)get_ms_clock();
            gd5d4_g10g_rows[g10g_i].rc = (uint32_t)rc;
        }
        gd5d4_g10j_stamp(22, (uint32_t)rc);
        gd5d4_g10g_active = -1;

        gd5d4_g4_active_index =
            0xFFFFFFFFU;

        if (g3_trace)
        {
            uint32_t render_ret_ms =
                (uint32_t)get_ms_clock();

            if (g4_i != 0xFFFFFFFF)
            {
                gd5d4_g4_render_ret_ms[g4_i] =
                    render_ret_ms;

                gd5d4_g4_rc[g4_i] =
                    (uint32_t)rc;
            }

            if (!gd5d4_g3_render_return_ms)
            {
                gd5d4_g3_render_return_ms =
                    render_ret_ms;

                gd5d4_g3_serial_rc =
                    (uint32_t)rc;
            }
        }
    )

    if (g3_trace)
    {
        uint32_t return_ms =
            (uint32_t)get_ms_clock();

        if (g4_i != 0xFFFFFFFF)
            gd5d4_g4_return_ms[g4_i] =
                return_ms;

        if (!gd5d4_g3_serial_return_ms)
            gd5d4_g3_serial_return_ms =
                return_ms;
    }

    if (g10g_i >= 0)
        gd5d4_g10g_rows[g10g_i].ret = (uint32_t)get_ms_clock();

    return rc;
}



/*
 * GD-D6-ZEBRA31Y-G6B-PARALLEL-BACKBUFFER
 *
 * Instantaneous, read-only query used by menu.c.
 *
 * This mirrors the strict Zebra-only ENTRY scope but evaluates
 * the synchronous DELETE-owned entry_pending flag directly.
 *
 * No lifecycle state is changed here.
 */
int
gd5d4_z31y_zebra_only_scope_now(void)
{
    extern struct dialog *LiveViewApp_dialog;

    return
        lv_5d4 &&
        DISPLAY_IS_ON &&
        lv_disp_mode == 0 &&
        !lv_paused &&
        LiveViewApp_dialog &&
        test147_5d4_gdraw_active &&
        (global_draw & 1) &&
        (zebra_draw || hist_draw || waveform_draw || gd5d4_focus_scope() || gd5d4_live_gnd_scope()) &&
        (!zebra_draw || zebra_colorspace == 0 || gd5d4_g12a_rgb_only()) &&
        (
            CURRENT_GUI_MODE == 0 ||
            CURRENT_GUI_MODE == 0x4A
        );
}


/* GHOST11C: eligibility at menu CLOSE, independent of backend ownership.
 * A feature enabled inside ML must fade on its first appearance in LV.
 */
int gd5d4_g11c_exit_scope_now(void)
{
    extern struct dialog *LiveViewApp_dialog;
    return lv_5d4 && DISPLAY_IS_ON && lv_disp_mode == 0 && !lv_paused &&
        LiveViewApp_dialog && (global_draw & 1) &&
        (zebra_draw || hist_draw || waveform_draw || gd5d4_focus_scope() || gd5d4_live_gnd_scope()) &&
        (!zebra_draw || zebra_colorspace == 0 || gd5d4_g12a_rgb_only());
}

/* No feature means no future render can complete the fade.
 * Release only in safe ordinary LV, after successful physical cleanup.
 * Recheck configuration/ownership under the existing recursive BMP lock.
 */
static void gd5d4_g11c_finish_empty_exit(int safe_lv)
{
    if (!safe_lv || !gd5d4_z31y_exit_pending ||
        ((global_draw & 1) && (zebra_draw || hist_draw || waveform_draw || gd5d4_focus_scope() || gd5d4_live_gnd_scope())))
        return;
    BMP_LOCK(
        if (gd5d4_z31y_exit_pending && !gd5d4_layer1_menu_entry_pending &&
            !gd5d4_z31y_menu_active && !gui_menu_shown() && CURRENT_GUI_MODE == 0 &&
            (!(global_draw & 1) || !(zebra_draw || hist_draw || waveform_draw || gd5d4_focus_scope() || gd5d4_live_gnd_scope())))
        {
            int rc = test26e_5d4_gdraw_clear_both_keepalive();
            if (rc == 0)
            {
                gd5d4_z19_reset = 1;
                gd5d4_fad05_alpha_scale_5d4 = 255U;
                gd5d4_z31y_exit_fade_step = 0;
                gd5d4_z31y_exit_buffers_cleared = 0;
                gd5d4_g10c_fade_rc = 0;
                gd5d4_g10c_release_ms = (uint32_t)get_ms_clock();
                gd5d4_g10m_post_ms = gd5d4_g10c_release_ms;
                gd5d4_z31y_exit_pending = 0;
            }
        }
    )
}

int
gd5d4_z31y_entry_scope_now(void)
{
    return
        gd5d4_layer1_menu_entry_pending &&
        gd5d4_z31y_zebra_only_scope_now();
}


/* GHOST11I: original INFO is forwarded once after a clean-LV fade.
 * Scope: idle Luma alone, no recording. No synthetic key or ML latch.
 */
static int gd5d4_g11i_feature_scope(void)
{
    if (gd5d4_live_gnd_scope()) return 1;

    /* FOCUS05: restore shared INFO fade per latest hardware preference. */
    if (gd5d4_focus_scope()) return 1;
    if (hist_draw && hist_type >= 2) return 0;
    if (waveform_draw) return !zebra_draw || zebra_colorspace == 0 || WAVEFORM_FULLSCREEN;
    if (hist_draw) return !zebra_draw || zebra_colorspace == 0;
    return zebra_draw && (zebra_colorspace == 0 || zebra_colorspace == 1);
}

static int gd5d4_g11i_info_scope(void)
{
    extern struct dialog *LiveViewApp_dialog;
    return lv_5d4 && DISPLAY_IS_ON && !lv_paused && !RECORDING &&
        LV_OVERLAYS_MODE == LV_OVERLAYS_MODE_CLEAN &&
        CURRENT_GUI_MODE == 0 && gui_state == GUISTATE_IDLE &&
        LiveViewApp_dialog && job_state_ready_to_take_pic() &&
        !gui_menu_shown() && !gd5d4_z31y_menu_active &&
        !gd5d4_layer1_menu_entry_pending && !gd5d4_z31y_exit_pending &&
        (global_draw & 1) && gd5d4_g11i_feature_scope();
}

static int gd5d4_g11i_info_frame(unsigned int alpha, int first)
{
    int rc = -22;
    BMP_LOCK(
        if (gd5d4_g11i_info_scope())
        {
            gd5d4_g11i_info_render = first ? 1 : 2;
            gd5d4_fad05_alpha_scale_5d4 = alpha;
            /* GRAPHS15: retain Luma surface classifications between INFO
             * levels; alpha repaint handles unchanged nontransparent cells.
             * First/reacquire frames and other scopes keep full invalidation.
             */
            if (!zebra_draw || zebra_colorspace != 0 || first ||
                !test147_5d4_gdraw_active)
                gd5d4_z19_reset = 1;
            rc = gd5d4_render_histogram_frame();
            if (rc != 0) gd5d4_z19_reset = 1;
            gd5d4_g11i_info_render = 0;
            gd5d4_fad05_alpha_scale_5d4 = 255U;
        }
    )
    return rc;
}

/* GRAPHS04: explicit INFO after rejected DELETE exports RAM evidence.
 * No periodic FIO or latch recovery. Usable even when ML cannot open.
 */
static uint32_t gd5d4_g06_abort_ms;
/* GRAPHS06: only a retired LV host may cancel an abandoned entry.
 * No timeout-based release while Canon LV/menu ownership is unresolved.
 */
static int gd5d4_g06_abandoned_entry_scope(void)
{
    extern struct dialog *LiveViewApp_dialog;
    return gd5d4_layer1_menu_entry_pending && gd5d4_z31y_late_handoff_inhibit &&
        !lv_5d4 && !LiveViewApp_dialog && DISPLAY_IS_ON &&
        !gui_menu_shown() && !gd5d4_z31y_menu_active &&
        !test147_5d4_gdraw_active && !gd5d4_z31y_exit_pending &&
        gui_state == GUISTATE_IDLE && CURRENT_GUI_MODE == 0;
}
static int gd5d4_g06_abort_abandoned_entry(void)
{
    int done = 0;
    BMP_LOCK(
        if (gd5d4_g06_abandoned_entry_scope())
        {
            gd5d4_z31y_transition_bridge_active = 0;
            gd5d4_z19_reset = 1;
            gd5d4_z31y_late_handoff_inhibit = 0;
            gd5d4_layer1_menu_entry_pending = 0;
            gd5d4_g06_abort_ms = (uint32_t)get_ms_clock();
            done = 1;
        }
    )
    return done;
}

/* FOCUS03: cancellation authority comes from completed menu_close,
 * not elapsed time or a temporarily hidden Canon host. Bind it to this entry.
 */
static uint32_t gd5d4_focus_closed_entry_run;
void gd5d4_focus_menu_close_complete(void)
{
    if (gd5d4_focus_scope() && gd5d4_layer1_menu_entry_pending &&
        gd5d4_g1_session && gd5d4_g1_menu_shown_ms &&
        !gd5d4_g1_menu_active_ms && !gui_menu_shown())
        gd5d4_focus_closed_entry_run = gd5d4_g1_run;
}
static int gd5d4_focus_closed_entry_scope(void)
{
    extern struct dialog *LiveViewApp_dialog;
    return gd5d4_focus_scope() && gd5d4_focus_closed_entry_run &&
        gd5d4_focus_closed_entry_run == gd5d4_g1_run &&
        gd5d4_layer1_menu_entry_pending && gd5d4_z31y_late_handoff_inhibit &&
        lv_5d4 && LiveViewApp_dialog && DISPLAY_IS_ON && !lv_paused &&
        lv_disp_mode == 0 && !PLAY_OR_QR_MODE && job_state_ready_to_take_pic() &&
        !gui_menu_shown() && !gd5d4_z31y_menu_active &&
        !test147_5d4_gdraw_active && !gd5d4_z31y_exit_pending &&
        gui_state == GUISTATE_IDLE && CURRENT_GUI_MODE == 0;
}
static int gd5d4_focus_cancel_closed_entry(void)
{
    int done = 0;
    BMP_LOCK(
        if (gd5d4_focus_closed_entry_scope()) {
            gd5d4_z31y_transition_bridge_active = 0;
            gd5d4_z19_reset = 1;
            gd5d4_fad05_alpha_scale_5d4 = 255U;
            gd5d4_z31y_late_handoff_inhibit = 0;
            gd5d4_layer1_menu_entry_pending = 0;
            gd5d4_focus_closed_entry_run = 0;
            gd5d4_g06_abort_ms = (uint32_t)get_ms_clock();
            done = 1;
        }
    )
    return done;
}

static void gd5d4_g04_export_rejection(void)
{
    if (!GD5D4_G10R_DIAG_FIO) return;

    uint32_t seq = gd5d4_g10q_seq;
    if (!seq || (seq & 1U) || seq == gd5d4_g10q_dump_seq || gui_menu_shown()) return;
    struct gd5d4_g10q_snapshot d = gd5d4_g10q_last;
    if ((d.stage != 2U && d.stage != 3U) || seq != gd5d4_g10q_seq) return;
    /* GRAPHS07: copy bounded scalar milestones before any FIO.
     * IRQ masking covers only RAM reads; no lock wait, allocation or I/O.
     * Zero timestamps / FFFFFFFF return remain explicitly unknown.
     */
    uint32_t old_irq = cli();
    uint32_t phase[] = {
        gd5d4_g1_run, gd5d4_g1_session, gd5d4_g1_entry_ms,
        gd5d4_g1_raw4a_pre_ms, gd5d4_g1_raw4a_post_ms,
        gd5d4_g1_gui4a_seen_ms, gd5d4_g1_gs_gen_changed_ms,
        gd5d4_g1_gs_busy_zero_ms, gd5d4_g1_gs_handoff_ms,
        gd5d4_g1_mode4a_ms, gd5d4_g1_menu_shown_ms,
        gd5d4_g1_menu_active_ms, gd5d4_g1_exit_ms,
        gd5d4_g3_menu_wait_ms, gd5d4_g3_menu_lock_ms,
        gd5d4_g3_menu_publish_return_ms, gd5d4_g3_menu_publish_rc,
        gd5d4_g3_menu_unlock_ms, gd5d4_g06_abort_ms
    };
    sei(old_irq);
    if (seq != gd5d4_g10q_seq) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/G04BLOCK.TXT");
    if (!f) return;
    my_fprintf(f, "GRAPHS04 ms=%08x stage=%08x flags=%08x gui=%08x state=%08x worker=%08x owned=%08x gen=%08x ready=%08x active=%08x job=%08x step=%08x alpha=%08x clear=%08x now=%08x\n",
        d.ms, d.stage, d.flags, d.gui, d.gui_state, d.worker_ms, d.worker_flags,
        d.gen, d.ready, d.active, d.job_ready, gd5d4_z31y_exit_fade_step,
        gd5d4_fad05_alpha_scale_5d4, gd5d4_z31y_exit_buffers_cleared, (uint32_t)get_ms_clock());
    my_fprintf(f, "G06 entry_lock=%08x publish=%08x publish_rc=%08x unlock=%08x abort=%08x\n",
        phase[14], phase[15], phase[16], phase[17], phase[18]);
    my_fprintf(f, "G07 run=%08x session=%08x entry=%08x rawpre=%08x rawpost=%08x seen4a=%08x genchange=%08x busy0=%08x handoff=%08x\n",
        phase[0], phase[1], phase[2], phase[3], phase[4], phase[5], phase[6], phase[7], phase[8]);
    my_fprintf(f, "G07 mode4a=%08x shown=%08x active=%08x exit=%08x wait=%08x\n",
        phase[9], phase[10], phase[11], phase[12], phase[13]);
    FIO_CloseFile(f);
    gd5d4_g10q_dump_seq = seq;
}

void gd5d4_g11i_before_canon_info(struct event *event)
{
    if (event->param != BGMT_INFO || IS_FAKE(event)) return;
    gd5d4_g04_export_rejection();
    if (gd5d4_g11i_info_busy) return;
    int started = 0;
    BMP_LOCK(
        if (!gd5d4_g11i_info_busy && gd5d4_g11i_info_scope() && test147_5d4_gdraw_active)
        {
            gd5d4_g11i_info_busy = 1;
            gd5d4_g11i_info_return_pending = 0;
            started = 1;
        }
    )
    if (!started) return;
    for (unsigned int step = 0; step < 3; step++)
    {
        if (gd5d4_g11i_info_frame(192U - step * 64U, step == 0) != 0) break;
        msleep(10);
    }
    BMP_LOCK(
        if (gd5d4_g11i_info_scope() && test26e_5d4_gdraw_clear_both_keepalive() == 0)
        {
            test147_5d4_gdraw_disable();
            gd5d4_g11i_info_return_pending = 1;
            gd5d4_g11i_info_wait_ms = (uint32_t)get_ms_clock();
        }
        else gd5d4_g11i_info_busy = 0;
        gd5d4_z19_reset = 1;
        gd5d4_fad05_alpha_scale_5d4 = 255U;
    )
}

static int gd5d4_g11i_info_fade_in(void)
{
    int rc = -22;
    BMP_LOCK( gd5d4_g11i_info_busy = 1; )
    for (unsigned int step = 0; step < 4; step++)
    {
        /* GRAPHS12: all return frames use READY; first=1 is retained
         * only by the unchanged INFO fade-out caller.
         */
        rc = gd5d4_g11i_info_frame(step == 3 ? 255U : (step + 1U) * 64U, 0);
        if (rc != 0) { gd5d4_z19_reset = 1; break; }
        if (step != 3) msleep(10);
    }
    BMP_LOCK(
        gd5d4_g11i_info_return_pending = 0;
        gd5d4_g11i_info_busy = 0;
    )
    return rc;
}

/* MD20: only this worker tracks moving buffers. Do not change DISPLAY_IS_ON,
 * menu transitions, capture eligibility or other overlay configurations. */
static int md20_moving(unsigned ptr, unsigned active, unsigned now)
{
    static unsigned base, last, edge;
    static int moving;
    if (!ptr || !active || active == 0x01000000U || (active & 3U) ||
        ptr != base || (unsigned)(now - edge) > 400U)
    {
        base = ptr;
        last = active;
        edge = now;
        moving = 0;
        return 0;
    }
    if (active != last)
    {
        moving = last && last != 0x01000000U && !(last & 3U);
        edge = now;
        last = active;
    }
    return moving;
}

static int md_overlay_live(int ordinary, int *waiting)
{
    extern volatile int md03_postshot_lv;
    *waiting = 0;
    if (!ordinary || !md03_postshot_lv || !(global_draw & 1) ||
        focus_peaking || live_gnd_enabled ||
        (!waveform_draw && !hist_draw && !zebra_draw) ||
        (waveform_draw && waveform_size != 0) ||
        (hist_draw && hist_type != 0) ||
        (zebra_draw && zebra_colorspace != 0) ||
        ml_shutdown_requested || sensor_cleaning || EXT_MONITOR_CONNECTED ||
        is_movie_mode() || PLAY_OR_QR_MODE || lv_dispsize != 1 ||
        gd5d4_z31y_exit_pending || gd5d4_g11i_info_busy ||
        gd5d4_g11i_info_return_pending ||
        LV_OVERLAYS_MODE != LV_OVERLAYS_MODE_CLEAN)
        return md20_moving(0,0,0);
    unsigned ptr = DISP_VRAM_STRUCT_PTR;
    if (!ptr || (ptr & 3U)) return md20_moving(0,0,0);
    unsigned active = DV_VRAM_ACTIVE;
    if (ptr != DISP_VRAM_STRUCT_PTR || !active || active == 0x01000000U ||
        (active & 3U)) return md20_moving(0,0,0);
    int ok = md20_moving(ptr,active,(unsigned)get_ms_clock());
    *waiting = !ok;
    return ok;
}

/* Vary only the idle wait while seeking a real buffer change.
 * Avoid a fixed 100 ms phase with three rotating surfaces at 30 fps. */
static int md_overlay_delay(int waiting)
{
    static unsigned tries;
    if (!waiting) { tries = 0; return 100; }
    if (tries < 6) { tries++; return 20; }
    return 110;
}

static void
gd5d4_gdraw_task(void *unused)
{
    int lv_stable = 0;
    int nonlv_stable = 0;
    int gdraw_owned = 0;

    int gd5d4_z26e_exit_clear_done = 0;
    uint32_t gd5d4_z26e_hs_reassert_ms = 0;

    msleep(1000);

    /*
     * Z31P-R2:
     * binary event semaphore, initially locked.
     *
     * Canon callback gives it;
     * this task is the only consumer.
     */
    if (!gd5d4_z31p_sem_valid())
    {
        gd5d4_z31p_commit_sem =
            create_named_semaphore(
                "5d4_zebra_commit",
                SEM_CREATE_LOCKED
            );
    }

    TASK_LOOP
    {
        gd5d4_g10q_worker_ms = (uint32_t)get_ms_clock();
        gd5d4_g10q_worker_flags = gdraw_owned ? 1U : 0U;
        gd5d4_g10q_dump_if_quiet();
        gd5d4_g10j_stamp(1, gd5d4_z31p_commit_generation);
        extern struct dialog *LiveViewApp_dialog;

        /* FOCUS04: native INFO still drives ordinary ownership retirement.
         * Refresh its cache even though standalone Focus has no INFO fade.
         */
        if (gd5d4_focus_scope())
            lv_disp_mode = LV_OVERLAYS_MODE != LV_OVERLAYS_MODE_CLEAN;

        /* FOCUS03: a completed close explicitly retired this unpublished
         * entry. Recheck safe ordinary LV under BMP_LOCK before cancellation.
         */
        if (gd5d4_focus_cancel_closed_entry()) {
            gdraw_owned = 0;
            lv_stable = nonlv_stable = 0;
            continue;
        }

        /* GRAPHS06: two stable non-LV observations after physical host
         * retirement. Recheck under BMP_LOCK; never free a live entry.
         */
        if (gd5d4_g06_abandoned_entry_scope())
        {
            if (++nonlv_stable >= 2 && gd5d4_g06_abort_abandoned_entry())
            {
                gdraw_owned = 0;
                lv_stable = nonlv_stable = 0;
            }
            msleep(100);
            continue;
        }
        if (gd5d4_layer1_menu_entry_pending) nonlv_stable = 0;


        /* While INFO is tracked, synchronize the same Canon-mode mapping
         * used by get_global_draw; do not consume return-pending on stale
         * clean-LV cache immediately after the native mode changes. */
        if (gd5d4_g11i_info_busy || gd5d4_g11i_info_return_pending)
            lv_disp_mode = LV_OVERLAYS_MODE != LV_OVERLAYS_MODE_CLEAN;

        /* Keep ordinary publication quiet until original INFO reaches Canon.
         * Recover after 80ms if configured Canon cycling stays in clean LV. */
        if (gd5d4_g11i_info_busy)
        {
            if (gd5d4_g11i_info_return_pending &&
                (LV_OVERLAYS_MODE != LV_OVERLAYS_MODE_CLEAN ||
                 (uint32_t)get_ms_clock() - gd5d4_g11i_info_wait_ms >= 80U ||
                 !lv_5d4 || gui_menu_shown() || gd5d4_layer1_menu_entry_pending))
            {
                gd5d4_g11i_info_busy = 0;
                gdraw_owned = 0;
                gd5d4_z19_reset = 1;
            }
            else { msleep(2); continue; }
        }
        if (!lv_5d4 || !(global_draw & 1) || !gd5d4_g11i_feature_scope() ||
            gui_menu_shown() || gd5d4_z31y_menu_active ||
            gd5d4_layer1_menu_entry_pending || gd5d4_z31y_exit_pending)
            gd5d4_g11i_info_return_pending = 0;

        /*
         * menu_shown is now authoritative: the asynchronous
         * transition has committed and Histogram may relinquish
         * the entry guard. safe_lv remains false while menu is up.
         */
        if (
            gd5d4_layer1_menu_entry_pending &&
            gui_menu_shown() &&
            gd5d4_z31y_menu_active
        )
        {
            /*
             * Z29B:
             * ML menu now owns layer1 and may overwrite either
             * dedicated RGBA surface.
             */
            /*
             * GHOST09A:
             * normal release now happens synchronously from the
             * successful menu present. Keep this polling path only
             * as a defensive fallback.
             */
            gd5d4_z31y_menu_entry_committed();
        }

        /*
         * GD-D6-ZEBRA27D:
         *
         * Small Waveform is supported by the dedicated 5D4 backend.
         * Large/Fullscreen are not yet integrated into that backend.
         *
         * Keep those modes entirely on the legacy overlay lifecycle
         * rather than allowing two independent owners of layer1.
         */
#ifdef FEATURE_WAVEFORM
        /*
         * Z27K-A:
         * Small, Large and Fullscreen Waveform are now all owned
         * by the dedicated 5D4 layer1 backend.
         */
        int gd5d4_waveform_legacy_mode = 0;
#else
        int gd5d4_waveform_legacy_mode = 0;
#endif

        int md20_display = !!DISPLAY_IS_ON;
        int md20_eligible =
            lv_5d4 &&
            lv_disp_mode == 0 &&
            !lv_paused &&
            !gui_menu_shown() &&
            !gd5d4_z31y_menu_active &&
            !gd5d4_layer1_menu_entry_pending &&
            !gd5d4_waveform_legacy_mode &&
            gui_state == GUISTATE_IDLE &&
            CURRENT_GUI_MODE == 0 &&
            LiveViewApp_dialog &&
            job_state_ready_to_take_pic();

        int waiting_for_buffer;
        int md20_live = md_overlay_live(!md20_display && md20_eligible, &waiting_for_buffer);
        int overlay_delay = md_overlay_delay(waiting_for_buffer);
        int safe_lv = md20_eligible && (md20_display || md20_live);
        gd5d4_g10q_worker_flags = (gdraw_owned ? 1U : 0U) | (safe_lv ? 2U : 0U);
        gd5d4_g11c_finish_empty_exit(safe_lv);

        /*
         * GHOST10C:
         * first observation of fully ordinary post-menu LiveView.
         */
        if (
            safe_lv &&
            gd5d4_g10c_exit_arm_ms &&
            !gd5d4_g10c_safe_lv_ms
        )
        {
            gd5d4_g10c_safe_lv_ms =
                (uint32_t)get_ms_clock();
        }

        /*
         * G1 dump is deliberately deferred until ordinary LiveView
         * has become safe again after ML-menu exit.
         */
    gd5d4_g10j_stamp(2, (uint32_t)safe_lv);
    gd5d4_g10j_stamp(3, 0);
        /* GHOST10K: preserve G1 evidence, defer its FIO until EXIT completes. */
        gd5d4_g1_dump_if_stable(
            safe_lv && !gd5d4_z31y_exit_pending && !gd5d4_g10m_window_active()
        );
    gd5d4_g10j_stamp(4, 0);

    gd5d4_g10j_stamp(5, 0);
        gd5d4_g10c_dump_exit_diag_if_complete(
            safe_lv && !gd5d4_g10m_window_active()
        );
    gd5d4_g10j_stamp(6, 0);


        /*
         * Z31Y-F1 — transition bridge.
         *
         * Scope is intentionally strict:
         * Zebra-only LiveView, dedicated layer1 already active,
         * and Canon GUI mode either normal LV (0) or invisible
         * ML-menu host (0x4A).
         */
        int gd5d4_z31y_zebra_only_scope =
            lv_5d4 &&
            DISPLAY_IS_ON &&
            lv_disp_mode == 0 &&
            !lv_paused &&
            LiveViewApp_dialog &&
            (global_draw & 1) &&
            (zebra_draw || hist_draw || waveform_draw || gd5d4_focus_scope() || gd5d4_live_gnd_scope()) &&
            (!zebra_draw || zebra_colorspace == 0 || gd5d4_g12a_rgb_only());

        int gd5d4_z31y_entry_bridge =
            gd5d4_z31y_zebra_only_scope &&
            gd5d4_layer1_menu_entry_pending &&
            !gd5d4_z31y_late_handoff_inhibit &&
            test147_5d4_gdraw_active &&
            (
                CURRENT_GUI_MODE == 0 ||
                CURRENT_GUI_MODE == 0x4A
            );

        /*
         * Z31Y-F2:
         *
         * Bridge ENTRY only.
         *
         * Exit deliberately returns to the original ownership
         * lifecycle; zebra.c does not render across 0x4A -> 0.
         */
        gd5d4_z31y_transition_bridge_active =
            gd5d4_z31y_entry_bridge;


        /*
         * Z31Y-B first hardware scope:
         * Zebra-only LiveView ML menu, host 0x4A.
         */
        int gd5d4_z31y_menu_live =
            lv_5d4 &&
            DISPLAY_IS_ON &&
            lv_disp_mode == 0 &&
            !lv_paused &&
            gui_menu_shown() &&
            gd5d4_z31y_menu_active &&
            CURRENT_GUI_MODE == 0x4A &&
            LiveViewApp_dialog &&
            (global_draw & 1) &&
            zebra_draw && zebra_colorspace == 0 &&
            !hist_draw && !waveform_draw;

        /*
         * Z31Y-F2 — restore legacy exit ownership.
         *
         * As soon as ML menu visibility drops:
         *
         * - stop all Z31Y menu-live rendering;
         * - invalidate Zebra logical state;
         * - relinquish Zebra ownership;
         * - DO NOT clear/disable layer1 here.
         *
         * The established menu.c close lifecycle owns the physical
         * layer1 -> Canon handoff.
         */
        if (
            !gui_menu_shown() &&
            (
                gd5d4_z31y_menu_active ||
                (
                    gd5d4_z31y_exit_pending &&
                    gd5d4_z31y_exit_fade_step == 0
                )
            )
        )
        {
            /*
             * G1: mark ML-menu exit in RAM.
             * F2 ownership behavior below is unchanged.
             */
            if (gd5d4_z31y_menu_active)
                gd5d4_g1_mark_exit();

            /*
             * GHOST09A / GHOST10A:
             * ML is now logically gone.
             *
             * Do not publish anything here. The established
             * menu.c Q#2/layer cleanup remains authoritative.
             *
             * Simply prepare the FIRST future safe-LV Zebra
             * render to be born at 25% opacity.
             */
            if (
                gd5d4_z31y_exit_pending &&
                gd5d4_z31y_exit_fade_step == 0
            )
            {
                /*
                 * GHOST10A:
                 * transaction start cannot be missed anymore.
                 */
                if (!gd5d4_g10c_menu_drop_ms)
                {
                    gd5d4_g10c_menu_drop_ms =
                        (uint32_t)get_ms_clock();
                }

                gd5d4_z31y_exit_fade_step = 1;
                gd5d4_z31y_exit_buffers_cleared = 0;
                /* GHOST10U: four fresh successful fade frames64/128/192/255. */
                gd5d4_fad05_alpha_scale_5d4 = 64U;
            }

            gd5d4_z31y_menu_active = 0;
            gd5d4_z31y_transition_bridge_active = 0;
            gd5d4_z31y_late_handoff_inhibit = 0;

            gd5d4_z19_reset = 1;

            gdraw_owned = 0;
            lv_stable = 0;
            nonlv_stable = 0;

            msleep(20);
            continue;
        }

        if (
            !gdraw_owned &&
            (
                gd5d4_z31y_menu_live ||
                gd5d4_z31y_entry_bridge
            ) &&
            test147_5d4_gdraw_active
        )
        {
            gdraw_owned = 1;
            lv_stable = 0;
            nonlv_stable = 0;
        }

        if (!gdraw_owned)
        {
            if (safe_lv &&
                !test147_5d4_gdraw_active &&
                (global_draw & 1) &&
                (hist_draw || gd5d4_focus_scope() ||
                 gd5d4_live_gnd_scope() ||
                 waveform_draw ||
                 ((zebra_draw && zebra_colorspace == 0) || gd5d4_g12a_rgb_only())))
            {
                lv_stable++;

                /*
                 * GD-D6-ZEBRA24C-FAST-LV-ARM
                 * GD-D6-ZEBRA25A-SEAMLESS-MENU-HANDOFF
                 *
                 * safe_lv is already restrictive: normal LiveView,
                 * display ON, Canon GUI mode 0, GUI idle and a valid
                 * LiveView dialog.
                 *
                 * Resume on the first stable sample. This removes
                 * the visible post-ML re-arm gap without changing
                 * the hardware-tested Q-host teardown timing.
                 */
                if (lv_stable >= 1)
                {
                    /* Capture EXIT before rendering: L completes its latch
                     * on this first successful frame, yet must retain K's
                     * immediate continuation instead of falling into sleep.
                     */
                    const int gd5d4_g10l_exit_reacquire =
                        gd5d4_z31y_exit_pending &&
                        gd5d4_z31y_exit_fade_step == 1;
                    const int gd5d4_g11i_info_reacquire =
                        gd5d4_g11i_info_return_pending && !gd5d4_z31y_exit_pending;
                    int rc = gd5d4_g11i_info_reacquire
                        ? gd5d4_g11i_info_fade_in()
                        : gd5d4_render_histogram_frame_serialized();
                    if (rc == 0 || (gd5d4_g11i_info_reacquire && test147_5d4_gdraw_active))
                        gdraw_owned = 1;
                    if (rc == 0 && gd5d4_g11i_info_reacquire)
                    { lv_stable = 0; continue; }

                    lv_stable = 0;

                    /* GHOST10K: successful initialized EXIT reacquisition
                     * resumes the owned commit loop without the generic 100ms
                     * sleep. Failed renders and ordinary LV retain old timing.
                     */
                    /* FOCUS05: after capture retirement, a successful Focus
                     * reacquire must rejoin the commit loop without the generic
                     * 100ms sleep. Failed frames/other ordinary scopes retain it.
                     */
                    if (rc == 0 && gdraw_owned &&
                        (gd5d4_g10l_exit_reacquire || gd5d4_focus_scope()))
                        continue;
                }
            }
            else
            {
                lv_stable = 0;
            }
        }
        else
        {
            /*
             * GD-D6-HIST3G:
             * physical DELETE has already handed layer1 to the
             * menu lifecycle. Stop all Histogram publication now.
             *
             * Do not blank/disable/present anything here.
             */
            if (
                gd5d4_layer1_menu_entry_pending &&
                !gd5d4_z31y_entry_bridge
            )
            {
                /*
                 * Z29B:
                 * invalidate DELTA-CELL state before giving layer1
                 * to the asynchronous ML-menu transition.
                 */
                gd5d4_z19_reset = 1;

                gdraw_owned = 0;
                lv_stable = 0;
                nonlv_stable = 0;

                msleep(20);
                continue;
            }

            /*
             * GD-D6-HIST3A-R2:
             *
             * ML menu takes ownership of the same dedicated layer1.
             * Relinquish only our logical ownership here.
             *
             * Do NOT blank, present or disable XIMR:
             * the existing menu lifecycle owns the layer now.
             */
            if (
                gui_menu_shown() &&
                !gd5d4_z31y_menu_live &&
                !gd5d4_z31y_entry_bridge
            )
            {
                /*
                 * Z29B:
                 * defensive invalidation if menu_shown changed
                 * before the pending branch observed the handoff.
                 */
                gd5d4_z19_reset = 1;

                gdraw_owned = 0;
                lv_stable = 0;
                nonlv_stable = 0;

                /*
                 * GD-D6-ZEBRA25A:
                 * poll menu-close handoff promptly.
                 * No rendering is performed while ML owns layer1.
                 */
                msleep(20);
                continue;
            }

            /*
             * GD-D6-ZEBRA26J-CANON-OVERLAY-GATING
             *
             * Restore the classic Magic Lantern ownership rule:
             * do not run Global Draw while Canon INFO overlays
             * occupy LiveView.
             *
             * PROP_LV_OUTPUT_TYPE now keeps lv_disp_mode current
             * on the 5D4.
             *
             * Retire both RGBA buffers before disabling layer1 so
             * Canon can refresh its own level/histogram without
             * repeated ML XIMR transactions.
             */
            if (
                lv_5d4 &&
                lv_disp_mode != 0
            )
            {
                test26e_5d4_gdraw_clear_both_keepalive();
                test147_5d4_gdraw_disable();

                gd5d4_z19_reset = 1;
                gdraw_owned = 0;
                lv_stable = 0;
                nonlv_stable = 0;

                msleep(20);
                continue;
            }

            /*
             * GD-D6-ZEBRA26E-XIMR-REASSERT-CLEAR-BOTH
             *
             * LV teardown:
             * make BOTH dedicated buffers transparent as soon as
             * the real 5D4 LV flag drops.
             *
             * Do not disable XIMR here. The existing host/safe_nonlv
             * lifecycle below keeps its hardware-tested timing.
             */
            if (lv_5d4)
            {
                gd5d4_z26e_exit_clear_done = 0;
            }
            else if (!gd5d4_z26e_exit_clear_done)
            {
                int rc =
                    test26e_5d4_gdraw_clear_both_keepalive();

                if (rc == 0)
                {
                    gd5d4_z19_reset = 1;
                    gd5d4_z26e_exit_clear_done = 1;
                }
            }

            /*
             * GD-D6-ZEBRA23A-HOST-GUI-RELEASE
             *
             * ML menu ownership was handled above and must NOT
             * disable layer1.
             *
             * For Canon-owned display states, however, never leave
             * the last Zebra RGBA frame visible on layer1.
             *
             * This covers:
             * - photo Quick Review / playback
             * - Canon menus / Canon GUI takeover
             * - paused LiveView during the shot transition
             */
            if (
                !gd5d4_z31y_menu_live &&
                !gd5d4_z31y_entry_bridge &&
                (
                    PLAY_OR_QR_MODE ||
                    lv_paused ||
                    CURRENT_GUI_MODE != 0 ||
                    gui_state != GUISTATE_IDLE
                )
            )
            {
                test147_5d4_gdraw_disable();

                gd5d4_z19_reset = 1;
                gdraw_owned = 0;
                lv_stable = 0;
                nonlv_stable = 0;

                msleep(20);
                continue;
            }

            /*
             * Z26E half-shutter XIMR keepalive.
             *
             * Z26D proved that ExpSim, luma accuracy, job state and
             * ML ownership remain valid while Zebra disappears.
             *
             * Re-assert the currently visible layer1 surface at
             * 50 Hz while half-shutter is physically held.
             * No buffer swap and no Zebra recomputation are done
             * by this helper.
             */
            if (
                lv_5d4 &&
                get_halfshutter_pressed() &&
                test147_5d4_gdraw_active &&
                !WAVEFORM_FULLSCREEN
            )
            {
                uint32_t now =
                    get_ms_clock();

                if (
                    gd5d4_z26e_hs_reassert_ms == 0 ||
                    now - gd5d4_z26e_hs_reassert_ms >= 20
                )
                {
                    test26e_5d4_gdraw_reassert_visible();

                    gd5d4_z26e_hs_reassert_ms =
                        now;
                }
            }
            else
            {
                gd5d4_z26e_hs_reassert_ms = 0;
            }

            /*
             * GD-D6-HIST3D:
             * layer1 is already ours and LiveView is still in the
             * hardware-validated stable state.
             *
             * Update at ~10 fps (hardware-validated HIST3F/HIST3G rate).
             */
            if (
                (
                    safe_lv ||
                    gd5d4_z31y_menu_live ||
                    gd5d4_z31y_entry_bridge
                ) &&
                (global_draw & 1) &&
                (hist_draw || gd5d4_focus_scope() ||
                 gd5d4_live_gnd_scope() ||
                 waveform_draw ||
                 ((zebra_draw && zebra_colorspace == 0) || gd5d4_g12a_rgb_only()))
            )
            {
#ifdef FEATURE_ZEBRA
                /*
                 * GD-D6-ZEBRA7-BUFEDGE
                 *
                 * On 5D4, do not emulate VSYNC with a fixed delay.
                 * Render Zebra only after Canon's displayed YUV
                 * buffer address has actually changed.
                 */
                if (
                    gd5d4_g12a_rgb_only() ||
                    ((zebra_draw && zebra_colorspace == 0 &&
                      (!hist_draw || hist_type < 2)) ||
                     (!zebra_draw && (hist_draw || waveform_draw || gd5d4_focus_scope()))) ||
                    WAVEFORM_FULLSCREEN
                )
                {
                    /*
                     * GD-D6-ZEBRA20I-READYPIPE
                     *
                     * GD-D6-ZEBRA29T-ACTIVE-DIRECT
                     *
                     * Trigger directly from changes in Canon's
                     * ACTIVE/current displayed YUV surface.
                     *
                     * Do NOT start from READY and wait for ACTIVE.
                     * No address-match wait loop is used here.
                     */
                    
                    /*
                     * GD-D6-ZEBRA31P-R2-COMMIT-DRIVEN-ONESHOT
                     *
                     * Stop polling DV_VRAM_ACTIVE as the frame
                     * boundary.
                     *
                     * Instead:
                     *   Canon READY->ACTIVE commit
                     *       -> one-shot callback
                     *       -> generation++
                     *       -> give_semaphore()
                     *       -> this worker wakes
                     *       -> unchanged renderer
                     *
                     * The 20 ms timeout is only a lifecycle/safety
                     * escape so menu/LV transitions are still polled.
                     * A real commit wakes the task immediately.
                     */
                    static uint32_t
                        gd5d4_z31p_seen_generation = 0;

                    uint32_t generation =
                        gd5d4_z31p_commit_generation;

                    /*
                     * A callback may have arrived while this task
                     * was handling lifecycle state rather than
                     * waiting on the semaphore.
                     */
                    if (
                        generation !=
                        gd5d4_z31p_seen_generation
                    )
                    {
                        if (gd5d4_z31p_sem_valid())
                            take_semaphore_now(
                                gd5d4_z31p_commit_sem
                            );

                        gd5d4_z31p_seen_generation =
                            generation;

                        
                    gd5d4_z31y_g6e_early_rearm();

                    gd5d4_render_histogram_frame_serialized();

                        continue;
                    }

                    /*
                     * Never replace a Canon-owned one-shot.
                     * If +0x48 is busy, retry from task context.
                     */
                    gd5d4_g10j_stamp(7, gd5d4_z31p_commit_generation);
                    int armed =
                        gd5d4_z31p_arm_commit_callback();
                    gd5d4_g10j_stamp(8, (uint32_t)armed);

                    if (
                        !armed ||
                        !gd5d4_z31p_sem_valid()
                    )
                    {
                        gd5d4_g10j_stamp(11, 0);
                        msleep(MIN_MSLEEP);
                        gd5d4_g10j_stamp(12, 0);
                        continue;
                    }

                    /*
                     * Worker context only.
                     * Callback context only performs give_semaphore().
                     */
                    gd5d4_g10j_stamp(9, gd5d4_z31p_commit_generation);
                    take_semaphore(
                        gd5d4_z31p_commit_sem,
                        20
                    );
                    gd5d4_g10j_stamp(10, gd5d4_z31p_commit_generation);

                    generation =
                        gd5d4_z31p_commit_generation;

                    if (
                        generation ==
                        gd5d4_z31p_seen_generation
                    )
                    {
                        continue;
                    }

                    /*
                     * If the callback raced with a timeout,
                     * consume any pending semaphore token before
                     * the next one-shot is armed.
                     */
                    if (gd5d4_z31p_sem_valid())
                        take_semaphore_now(
                            gd5d4_z31p_commit_sem
                        );

                    gd5d4_z31p_seen_generation =
                        generation;

                    
                    gd5d4_z31y_g6e_early_rearm();

                    gd5d4_render_histogram_frame_serialized();

                    continue;
                }
#endif

                gd5d4_render_histogram_frame_serialized();

#ifdef FEATURE_WAVEFORM
                msleep(WAVEFORM_FULLSCREEN ? 100 : 50);
#else
                msleep(50);
#endif
                continue;
            }

            /*
             * Do not touch XIMR during the LV->shooting transition.
             * Release only after ordinary shooting is stable too.
             */
            int safe_nonlv =
                !lv_5d4 &&
                DISPLAY_IS_ON &&
                !LiveViewApp_dialog &&
                gui_state == GUISTATE_IDLE &&
                CURRENT_GUI_MODE == 0;

            if (safe_nonlv)
            {
                nonlv_stable++;

                /*
                 * GD-D6-ZEBRA24B-FAST-NONLV-RELEASE
                 *
                 * safe_nonlv is already restrictive:
                 * LV is down, Canon display is on, LiveView dialog
                 * is gone and Canon GUI is idle.
                 *
                 * Keep two consecutive stable samples instead of
                 * the old ten (~200 ms instead of ~1 second).
                 */
                if (nonlv_stable >= 2)
                {
                    test147_5d4_gdraw_disable();

                    gdraw_owned = 0;
                    nonlv_stable = 0;
                }
            }
            else
            {
                nonlv_stable = 0;
            }
        }

        msleep(overlay_delay);
    }
}

/*
 * GD-D6-ZEBRA31Y-G6D-GDRAW-PRIORITY-ABOVE-MENU
 *
 * G6B proved that the final menu present lock is now only a few ms,
 * yet READY-driven Zebra rendering may still accumulate roughly
 * 150-170 ms wall time while menu_redraw_task runs at 0x1a.
 *
 * G6C lowering menu_redraw_task to 0x20 broke menu operation.
 *
 * Keep menu_redraw_task at its original 0x1a and instead raise the
 * dedicated 5D4 Global Draw worker just above it.
 *
 * 5d4_gdraw normally sleeps on READY/commit synchronization, so
 * this candidate should preempt menu construction only when an
 * actual Global Draw frame is ready for processing.
 */
TASK_CREATE(
    "5d4_gdraw",
    gd5d4_gdraw_task,
    0,
    0x19,
    0x3000
);

#endif


// Items which do not need a high FPS, but are CPU intensive
// histogram, waveform...
static void
livev_lopriority_task( void* unused )
{
    msleep(500);
    TASK_LOOP
    {
        #if defined(LV_OVERLAYS_MODE) && defined(CONFIG_COMPOSITOR_DEDICATED_LAYER)
        // Monitor overlays mode and clear screen if needed
        // Existing code counts on Canon to overdraw screen.
        if( (last_lv_overlays_mode == LV_OVERLAYS_MODE_CLEAN) &&
            (LV_OVERLAYS_MODE != last_lv_overlays_mode ) &&
            liveview_display_idle() )
        {
            //DryosDebugMsg(0, 15, "clear overlay %d", LV_OVERLAYS_MODE);
            clrscr();
        }
        // update last overlays state
        last_lv_overlays_mode = LV_OVERLAYS_MODE;
        #endif

        #ifdef FEATURE_CROPMARKS
        #ifdef FEATURE_GHOST_IMAGE
        if (transparent_overlay_flag)
        {
            transparent_overlay_from_play();
            transparent_overlay_flag = 0;
        }
        #endif

        // here, redrawing cropmarks does not block fast zoom
        if (crop_enabled && cropmarks_play && PLAY_MODE && DISPLAY_IS_ON && (int32_t)MEM(IMGPLAY_ZOOM_LEVEL_ADDR) <= 0)
        {
            msleep(500);
            if (PLAY_MODE && DISPLAY_IS_ON && ((int32_t)(int32_t)MEM(IMGPLAY_ZOOM_LEVEL_ADDR) <= 0)) // double-check
            {
                cropmark_redraw();
                if ((int32_t)(int32_t)MEM(IMGPLAY_ZOOM_LEVEL_ADDR) >= 0) redraw(); // whoops, CTRL-Z, CTRL-Z :)
            }
        }
        #endif

        loprio_sleep();

/*
 * SHOOT05-R21:
 * Allocate Waveform only from the low-priority task.
 * This executes before the existing graph refresh
 * conditions and never inside the READY compositor.
 */
#if defined(CONFIG_5D4) && defined(FEATURE_HISTOGRAM) && defined(FEATURE_WAVEFORM) && defined(FEATURE_ZEBRA)
        if (
            lv_5d4 &&
            (global_draw & 1) &&
            waveform_draw &&
            waveform_size <= 1 &&
            !gui_menu_shown()
        )
            gd5d4_waveform_cache_ensure_allocated();
#endif

#if defined(CONFIG_5D4) && defined(FEATURE_HISTOGRAM) && defined(FEATURE_WAVEFORM) && defined(FEATURE_ZEBRA)
        /*
         * GD-D6-ZEBRA27F-LOWPRIO-WAVEFORM-CACHE
         *
         * The dedicated 5D4 XIMR backend may be active while the
         * legacy zebra_should_run()/get_global_draw() predicate is
         * false.
         *
         * Refresh Small Waveform analysis here, at low priority,
         * independently from that legacy gate.
         *
         * Publication remains exclusively owned by the READY-driven
         * direct RGBA Zebra path from Z27E.
         */
        if (
            lv_5d4 &&
            test147_5d4_gdraw_active &&
            (global_draw & 1) &&
            (!zebra_draw || zebra_colorspace == 0) &&
            !gui_menu_shown()
        )
        {
            /*
             * Z27H-A:
             * Histogram + Small Waveform share ONE hist_build().
             */
            if (
                hist_draw &&
                waveform_draw &&
                waveform_size <= 1 &&
                hist_type < 2
            )
            {
                /* GRAPHS05: graph analysis stays preemptible by Zebra. */
                gd5d4_combined_graph_cache_refresh();
                continue;
            }

            if (
                !hist_draw &&
                waveform_draw &&
                waveform_size <= 1
            )
            {
                if (gd5d4_g11_waveform_split_scope())
                    gd5d4_waveform_cache_refresh();
                /* Other combinations retain WAVEFORM03 render ownership. */
                continue;
            }

            if (
                hist_draw &&
                !waveform_draw &&
                hist_type < 2
            )
            {
                gd5d4_histogram_cache_refresh();
                continue;
            }
        }
#endif

        if (!zebra_should_run())
        {
            if (WAVEFORM_FULLSCREEN && liveview_display_idle() && get_global_draw() && !is_zoom_mode_so_no_zebras() && !gui_menu_shown())
            {
                if (get_halfshutter_pressed()) clrscr();
                else draw_histogram_and_waveform(0);
            }
            continue;
        }

        loprio_sleep();

        if (!gui_menu_shown())
        {
            draw_histogram_and_waveform(0);
        }
    }
}

#define HIPRIORITY_TASK_PRIO 0x18

TASK_CREATE( "livev_hiprio_task", livev_hipriority_task, 0, HIPRIORITY_TASK_PRIO, 0x4000 );
TASK_CREATE( "livev_loprio_task", livev_lopriority_task, 0, 0x1f, 0x8000 );

// these may be out of order for config compatibility
void update_disp_mode_bits_from_params()
{
//~ BMP_LOCK(
    uint32_t bits =
        (global_draw & 1      ? 1<<0 : 0) |
        (zebra_draw           ? 1<<1 : 0) |
#ifdef FEATURE_HISTOGRAM
        (hist_draw            ? 1<<2 : 0) |
#endif
        (crop_enabled         ? 1<<3 : 0) |
        (waveform_draw        ? 1<<4 : 0) |
        (falsecolor_draw      ? 1<<5 : 0) |
        (spotmeter_draw       ? 1<<6 : 0) |
        (global_draw & 2      ? 1<<7 : 0) |
        (focus_peaking        ? 1<<8 : 0) |
        (zoom_overlay_enabled ? 1<<9 : 0) |
        (transparent_overlay  ? 1<<10: 0) |
        (electronic_level     ? 1<<11: 0) |
        //~ (defish_preview       ? 1<<12: 0) |
#ifdef FEATURE_VECTORSCOPE
        (vectorscope_should_draw() ? 1<<13: 0) |
#else
        0 |
#endif
        0;
        
    if (disp_mode == 1) disp_mode_a = bits;
    else if (disp_mode == 2) disp_mode_b = bits;
    else if (disp_mode == 3) disp_mode_c = bits;
    else disp_mode_x = bits;
//~ )
}

void update_disp_mode_params_from_bits()
{
//~ BMP_LOCK(
    uint32_t bits = disp_mode == 1 ? disp_mode_a : 
                    disp_mode == 2 ? disp_mode_b :
                    disp_mode == 3 ? disp_mode_c : disp_mode_x;

    int global_draw_0    = bits & (1<<0) ? 1 : 0;
    zebra_draw           = bits & (1<<1) ? 1 : 0;
#ifdef FEATURE_HISTOGRAM
    hist_draw            = bits & (1<<2) ? 1 : 0;
#endif
    crop_enabled         = bits & (1<<3) ? 1 : 0;
    waveform_draw        = bits & (1<<4) ? 1 : 0;
    falsecolor_draw      = bits & (1<<5) ? 1 : 0;
    spotmeter_draw       = bits & (1<<6) ? 1 : 0;
    int global_draw_1    = bits & (1<<7) ? 1 : 0;
    focus_peaking        = bits & (1<<8) ? 1 : 0;
    zoom_overlay_enabled = bits & (1<<9) ? 1 : 0;
    transparent_overlay  = bits & (1<<10)? 1 : 0;
    electronic_level     = bits & (1<<11)? 1 : 0;
    //~ defish_preview       = bits & (1<<12)? 1 : 0;
#ifdef FEATURE_VECTORSCOPE
    vectorscope_request_draw(bits & (1<<13)? 1 : 0);
#endif
    global_draw = global_draw_0 + global_draw_1 * 2;
//~ end:
//~ )
}

int get_disp_mode() { return disp_mode; }

static void toggle_disp_mode_menu(void *priv, int delta) {
    if (!disp_profiles_0) menu_toggle_submenu();
    else toggle_disp_mode();
}

int toggle_disp_mode()
{
    update_disp_mode_bits_from_params();
    idle_wakeup_reset_counters(-3);
    disp_mode = MOD(disp_mode + 1, disp_profiles_0 + 1);
    BMP_LOCK( do_disp_mode_change(); )
    //~ menu_set_dirty();
    return disp_mode == 0;
}
static void do_disp_mode_change()
{
    if (gui_menu_shown()) 
    { 
        update_disp_mode_params_from_bits(); 
        return; 
    }
    
    display_on();
    bmp_on();
    clrscr();
    idle_globaldraw_dis();
    //~ redraw();
    bmp_printf(SHADOW_FONT(FONT_LARGE), 50, 50, "Display preset: %d", disp_mode);
    msleep(250);
    idle_globaldraw_en();
    update_disp_mode_params_from_bits();
    redraw();
}

int handle_disp_preset_key(struct event * event)
{
    // the INFO key may be also used for enabling powersaving right away
    // if display presets are off: pressing INFO will go to powersave (if any of those modes are enabled)
    // if display presets are on: powersave will act somewhat like an extra display preset
    
    if (event->param == BGMT_INFO)
    {
        if (!disp_profiles_0)
            return handle_powersave_key(event);

        if (!lv && !LV_PAUSED) return 1;
        if (IS_FAKE(event)) return 1;
        if (gui_menu_shown()) return 1;
        
        if (idle_is_powersave_enabled_on_info_disp_key())
        {
            if (disp_mode == disp_profiles_0 && !idle_is_powersave_active())
                return handle_powersave_key(event);
            else
                toggle_disp_mode(); // and wake up from powersave
        }
        else
        {
            toggle_disp_mode();
        }
        return 0;
    }
    return 1;
}

#ifdef FEATURE_OVERLAYS_IN_PLAYBACK_MODE
static int overlays_playback_displayed = 0;

static void overlays_playback_clear()
{
    if (overlays_playback_displayed)
    {
        clrscr();
        digic_zebra_cleanup();
        redraw();
        overlays_playback_displayed = 0;
    }
}

/* called from GUI handler */
static void overlays_playback_toggle()
{
    if (overlays_playback_running)
        return;
    
    if (!overlays_playback_displayed)
    {
        /* this may take about 1 second, so let's run it outside GuiMainTask */
        overlays_playback_running = 1;
        task_create("lv_playback", 0x1a, 0x8000, draw_overlays_playback, 0);
        overlays_playback_displayed = 1;
    }
    else
    {
        overlays_playback_clear();
    }
}

int handle_overlays_playback(struct event * event)
{
    // enable LiveV stuff in Play mode
    if (PLAY_OR_QR_MODE)
    {
        switch(event->param)
        {
#if defined(BTN_ZEBRAS_FOR_PLAYBACK) && defined(BTN_ZEBRAS_FOR_PLAYBACK_NAME)
            case BTN_ZEBRAS_FOR_PLAYBACK:
                /* used in PLAY mode (user pressed button to toggle overlays) */
                overlays_playback_toggle();
                return 0;
#endif
            case MLEV_TRIGGER_ZEBRAS_FOR_PLAYBACK:
                /* used in QuickReview mode - always show the overlays, no toggle */
                overlays_playback_displayed = 0;
                overlays_playback_toggle();
                return 0;
        }
        
        if (event->param == GMT_OLC_INFO_CHANGED)
            return 1;

        #ifdef GMT_GUICMD_PRESS_BUTTON_SOMETHING
        else if (event->param == GMT_GUICMD_PRESS_BUTTON_SOMETHING)
            return 1;
        #endif

        else
        {
            /* some button pressed in play mode, while ML overlays are active? clear them */
            overlays_playback_clear();
        }
    }
    else
    {
        /* got out of play mode? ML overlays are for sure no longer active */
        overlays_playback_displayed = 0;
    }
    return 1;
}
#endif


/* SHOOT05-R24C — read-only diagnostics in ML Debug. */
#if defined(CONFIG_5D4) && defined(FEATURE_HISTOGRAM) && defined(FEATURE_WAVEFORM)

static int gd5d4_r24c_menu_dummy=0;

static MENU_UPDATE_FUNC(gd5d4_r24c_count_update)
{
    MENU_SET_VALUE("%d/%d",
        (int)gd5d4_r24c_stats.samples,
        (int)GD5D4_R24C_LIMIT);
}

static MENU_UPDATE_FUNC(gd5d4_r24c_yuv_update)
{
    uint32_t n=gd5d4_r24c_stats.samples;
    MENU_SET_VALUE("%d / %d us",
        n ? (int)(gd5d4_r24c_stats.yuv_sum/n) : 0,
        (int)gd5d4_r24c_stats.yuv_max);
}

static MENU_UPDATE_FUNC(gd5d4_r24c_wf_update)
{
    uint32_t n=gd5d4_r24c_stats.samples;
    MENU_SET_VALUE("%d / %d us",
        n ? (int)(gd5d4_r24c_stats.wf_sum/n) : 0,
        (int)gd5d4_r24c_stats.wf_max);
}

static MENU_UPDATE_FUNC(gd5d4_r24c_hist_update)
{
    uint32_t n=gd5d4_r24c_stats.samples;
    MENU_SET_VALUE("%d / %d us",
        n ? (int)(gd5d4_r24c_stats.hist_sum/n) : 0,
        (int)gd5d4_r24c_stats.hist_max);
}

static MENU_UPDATE_FUNC(gd5d4_r24c_total_update)
{
    uint32_t n=gd5d4_r24c_stats.samples;
    MENU_SET_VALUE("%d / %d us",
        n ? (int)(gd5d4_r24c_stats.total_sum/n) : 0,
        (int)gd5d4_r24c_stats.total_max);
}

static MENU_UPDATE_FUNC(gd5d4_r24c_interval_update)
{
    uint32_t n=gd5d4_r24c_stats.intervals;
    MENU_SET_VALUE("%d / %d us",
        n ? (int)(gd5d4_r24c_stats.interval_sum/n) : 0,
        (int)gd5d4_r24c_stats.interval_max);
}

static MENU_UPDATE_FUNC(gd5d4_r24c_clock_update)
{
    MENU_SET_VALUE("%d us",
        (int)gd5d4_r24c_stats.clock_us);
}

static MENU_UPDATE_FUNC(gd5d4_r25b_sleep_update)
{
    MENU_SET_VALUE("%d / %d",
        (int)gd5d4_r25b_sleep33,
        (int)gd5d4_r25b_sleep200);

    MENU_SET_RINFO("G%d",
        (int)gd5d4_r25d_gate_mask);

    MENU_SET_WARNING(
        MENU_WARN_INFO,
        "R25D gate=%d seen=%d; LV1 5D4=2 DISP4 ACTIVE8 GD16 LEG32",
        (int)gd5d4_r25d_gate_mask,
        (int)gd5d4_r25d_gate_seen
    );
}

static MENU_UPDATE_FUNC(gd5d4_r26d_debug_update)
{
    MENU_SET_VALUE("%d / %d",
        (int)gd5d4_r26d_fast,
        (int)gd5d4_r26d_probe);

    MENU_SET_RINFO("M%d",
        (int)gd5d4_r26d_last_miss);

    MENU_SET_WARNING(MENU_WARN_INFO,
        "R26D fast=%d probe=%d miss=%d",
        (int)gd5d4_r26d_fast,
        (int)gd5d4_r26d_probe,
        (int)gd5d4_r26d_last_miss);
}


/* SHOOT05-R26R: minimal flight recorder readout. */
extern int gd5d4_r26r_arm;
extern volatile unsigned int gd5d4_r26r_count;
extern volatile unsigned int gd5d4_r26r_type[8];
extern volatile unsigned int gd5d4_r26r_param[8];
extern volatile unsigned int gd5d4_r26r_arg[8];
extern volatile unsigned int gd5d4_r26s_freeze_reason;

static int gd5d4_r26r_age = 0;
static int gd5d4_r26r_dummy = 0;

static MENU_UPDATE_FUNC(gd5d4_r26r_count_update)
{
    MENU_SET_VALUE("N%d F%d",
        (int)gd5d4_r26r_count,
        (int)gd5d4_r26s_freeze_reason);
    MENU_SET_RINFO("A%d", gd5d4_r26r_arm);
}

static MENU_UPDATE_FUNC(gd5d4_r26r_history_update)
{
    unsigned int n = gd5d4_r26r_count;
    unsigned int age = (unsigned int)gd5d4_r26r_age;

    if (n == 0U || age >= n || age >= 8U)
    {
        MENU_SET_VALUE("No event");
        return;
    }

    unsigned int slot = (n - 1U - age) & 7U;
    unsigned int type = gd5d4_r26r_type[slot];
    unsigned int param = gd5d4_r26r_param[slot];
    unsigned int arg = gd5d4_r26r_arg[slot];

    MENU_SET_VALUE("-%d T%d P%08X",
        (int)age, (int)type, param);

    MENU_SET_RINFO("N%d", (int)n);

    MENU_SET_WARNING(MENU_WARN_INFO,
        "R26S: age=%d type=%d param=%08X arg=%08X",
        (int)age, (int)type, param, arg);
}


/* R26T: secondary read-only history. */
extern volatile unsigned int gd5d4_r26t_signal_count;
extern volatile unsigned int gd5d4_r26t_signal_type[8];
extern volatile unsigned int gd5d4_r26t_signal_param[8];
extern volatile unsigned int gd5d4_r26t_signal_arg[8];
extern volatile unsigned int gd5d4_r26t_noise_count;
extern volatile unsigned int gd5d4_r26t_noise_arg;

static int gd5d4_r26t_age = 0;
static int gd5d4_r26t_dummy = 0;

static MENU_UPDATE_FUNC(gd5d4_r26t_signal_update)
{
    unsigned int n = gd5d4_r26t_signal_count;
    unsigned int age = (unsigned int)gd5d4_r26t_age;

    if (!n || age >= n || age >= 8U)
    {
        MENU_SET_VALUE("No event");
        return;
    }

    unsigned int slot = (n - 1U - age) & 7U;

    MENU_SET_VALUE("-%d T%d P%08X",
        (int)age,
        (int)gd5d4_r26t_signal_type[slot],
        gd5d4_r26t_signal_param[slot]);

    MENU_SET_RINFO("N%d", (int)n);
}

static MENU_UPDATE_FUNC(gd5d4_r26t_arg_update)
{
    unsigned int n = gd5d4_r26t_signal_count;
    unsigned int age = (unsigned int)gd5d4_r26t_age;

    if (!n || age >= n || age >= 8U)
    {
        MENU_SET_VALUE("No event");
        return;
    }

    unsigned int slot = (n - 1U - age) & 7U;

    MENU_SET_VALUE("A%08X",
        gd5d4_r26t_signal_arg[slot]);
}

static MENU_UPDATE_FUNC(gd5d4_r26t_noise_update)
{
    MENU_SET_VALUE("N%d A%08X",
        (int)gd5d4_r26t_noise_count,
        gd5d4_r26t_noise_arg);
}


/* R26W: read-only close diagnostics. */
extern int gd5d4_r26w_arm;
extern volatile unsigned int gd5d4_r26w_close_count;
extern volatile unsigned int gd5d4_r26w_mode;
extern volatile unsigned int gd5d4_r26w_gui_state;
extern volatile unsigned int gd5d4_r26w_flags;
extern volatile unsigned int gd5d4_r26w_pollmask;
extern volatile unsigned int gd5d4_r26w_guard_hits;
extern volatile unsigned int gd5d4_r26w_last_pollmask;
extern volatile unsigned int gd5d4_r26w_last_guard;

static int gd5d4_r26w_dummy = 0;

/* R26Y-R2: forward declarations for reset handler. */
extern volatile unsigned int gd5d4_r26y_origin;
extern volatile unsigned int gd5d4_r26y_mode;
extern volatile unsigned int gd5d4_r26y_gui_state;
extern volatile unsigned int gd5d4_r26y_half;
extern volatile unsigned int gd5d4_r26y_type;
extern volatile unsigned int gd5d4_r26y_param;
extern volatile unsigned int gd5d4_r26y_arg;
extern volatile unsigned int gd5d4_r26y_fake;
extern volatile unsigned int gd5d4_r26y_start_ms;
extern volatile unsigned int gd5d4_r26y_delta_ms;


/* R27A diagnostic observer. */


/* R27C GUI queue sequence observer. */

/* R27E first-close-request recorder. */
extern void gd5d4_r27e_reset(void);
extern volatile unsigned int gd5d4_r27e_first;
extern volatile unsigned int gd5d4_r27e_last;
extern volatile unsigned int gd5d4_r27e_count;
extern volatile unsigned int gd5d4_r27e_first_half;
extern volatile unsigned int gd5d4_r27e_first_ms;
extern volatile unsigned int gd5d4_r27e_exec;
extern volatile unsigned int gd5d4_r27e_exec_first;
extern volatile unsigned int gd5d4_r27e_exec_last;
extern volatile unsigned int gd5d4_r27e_exec_count;
extern volatile unsigned int gd5d4_r27e_exec_ms;
extern volatile unsigned int gd5d4_r27e_exec_half;

extern void gd5d4_r27c_reset(void);
extern volatile unsigned int r27c_seen;
extern volatile unsigned int r27c_c47;
extern volatile unsigned int r27c_c61;
extern volatile unsigned int r27c_c4e;
extern volatile unsigned int r27c_c4f;
extern volatile unsigned int r27c_c32;
extern volatile unsigned int r27c_type[4];
extern volatile unsigned int r27c_param[4];
extern volatile unsigned int r27c_arg[4];
extern volatile unsigned int r27c_half[4];
extern volatile unsigned int r27c_time[4];

/* R27B upstream event diagnostic. */
extern void gd5d4_r27b_reset(void);
extern volatile unsigned int r27b_press;
extern volatile unsigned int r27b_release;
extern volatile unsigned int r27b_e47;
extern volatile unsigned int r27b_e61;
extern volatile unsigned int r27b_t47;
extern volatile unsigned int r27b_t61;
extern volatile unsigned int r27b_hs_type;
extern volatile unsigned int r27b_hs_arg;
extern volatile unsigned int r27b_hs_fake;

extern void gd5d4_r27a_reset(void);
extern volatile unsigned int gd5d4_r27a_press;
extern volatile unsigned int gd5d4_r27a_release;
extern volatile unsigned int gd5d4_r27a_e47;
extern volatile unsigned int gd5d4_r27a_e61;
extern volatile unsigned int gd5d4_r27a_e32;
extern volatile unsigned int gd5d4_r27a_type;
extern volatile unsigned int gd5d4_r27a_arg;
extern volatile unsigned int gd5d4_r27a_fake;
extern volatile unsigned int gd5d4_r27a_mode;
extern volatile unsigned int gd5d4_r27a_half;
extern volatile unsigned int gd5d4_r27a_press_ms;

static MENU_UPDATE_FUNC(gd5d4_r26w_arm_update)
{
    static int was_armed = 0;

    if (gd5d4_r26w_arm && !was_armed)
    {
        gd5d4_r26w_pollmask = 0;
        gd5d4_r26w_guard_hits = 0;

        gd5d4_r27e_reset();
        gd5d4_r27c_reset();
        gd5d4_r27b_reset();
        gd5d4_r27a_reset();
        gd5d4_r26y_origin = 0;
        gd5d4_r26y_mode = 0;
        gd5d4_r26y_gui_state = 0;
        gd5d4_r26y_half = 0;
        gd5d4_r26y_type = 255;
        gd5d4_r26y_param = 0;
        gd5d4_r26y_arg = 0;
        gd5d4_r26y_fake = 0;
        gd5d4_r26y_start_ms = 0;
        gd5d4_r26y_delta_ms = 0;
    }

    was_armed = gd5d4_r26w_arm;

    MENU_SET_VALUE("%s",
        gd5d4_r26w_arm ? "ARMED" : "OFF");

    MENU_SET_RINFO("C%d",
        (int)gd5d4_r26w_close_count);
}

static MENU_UPDATE_FUNC(gd5d4_r26w_state_update)
{
    MENU_SET_VALUE("M%02X G%d",
        gd5d4_r26w_mode,
        (int)gd5d4_r26w_gui_state);

    MENU_SET_RINFO("C%d",
        (int)gd5d4_r26w_close_count);
}

static MENU_UPDATE_FUNC(gd5d4_r26w_flags_update)
{
    MENU_SET_VALUE("F%02X P%02X",
        gd5d4_r26w_flags,
        gd5d4_r26w_last_pollmask);

    MENU_SET_RINFO("H%d",
        (int)gd5d4_r26w_last_guard);
}


static MENU_UPDATE_FUNC(gd5d4_r26y_origin_update)
{
    MENU_SET_VALUE("O%d M%02X G%d",
        (int)gd5d4_r26y_origin,
        gd5d4_r26y_mode,
        (int)gd5d4_r26y_gui_state);

    MENU_SET_RINFO("H%d",
        (int)gd5d4_r26y_half);
}

static MENU_UPDATE_FUNC(gd5d4_r26y_event_update)
{
    MENU_SET_VALUE("T%d P%02X A%02X",
        (int)gd5d4_r26y_type,
        gd5d4_r26y_param,
        gd5d4_r26y_arg);

    MENU_SET_RINFO("K%d",
        (int)gd5d4_r26y_fake);
}

static MENU_UPDATE_FUNC(gd5d4_r26y_delta_update)
{
    MENU_SET_VALUE("D%d ms",
        (int)gd5d4_r26y_delta_ms);
}





static MENU_UPDATE_FUNC(gd5d4_r27e_req_update)
{
    MENU_SET_VALUE("F%d L%d",
        (int)gd5d4_r27e_first,
        (int)gd5d4_r27e_last);

    MENU_SET_RINFO("N%d H%d",
        (int)gd5d4_r27e_count,
        (int)gd5d4_r27e_first_half);
}

static MENU_UPDATE_FUNC(gd5d4_r27e_close_update)
{
    if (!gd5d4_r27e_exec)
    {
        MENU_SET_VALUE("N/A");
        return;
    }

    if (gd5d4_r27e_exec_first)
    {
        int delta = (int)(
            gd5d4_r27e_exec_ms -
            gd5d4_r27e_first_ms
        );

        MENU_SET_VALUE("X%d D%+dms",
            (int)gd5d4_r27e_exec_first,
            delta);
    }
    else
    {
        MENU_SET_VALUE("X0 D:N/A");
    }

    MENU_SET_RINFO("L%d N%d H%d",
        (int)gd5d4_r27e_exec_last,
        (int)gd5d4_r27e_exec_count,
        (int)gd5d4_r27e_exec_half);
}

static MENU_UPDATE_FUNC(gd5d4_r27c_counts_update)
{
    MENU_SET_VALUE("47:%d 61:%d",
        (int)r27c_c47, (int)r27c_c61);
    MENU_SET_RINFO("4E:%d 4F:%d",
        (int)r27c_c4e, (int)r27c_c4f);
}

static MENU_UPDATE_FUNC(gd5d4_r27c_e0_update)
{
    if (r27c_seen <= 0)
    {
        MENU_SET_VALUE("N/A");
        return;
    }

    MENU_SET_VALUE("T%d P%02X A%02X",
        (int)r27c_type[0],
        r27c_param[0],
        r27c_arg[0]);

    int dt = (int)(
        r27c_time[0] - r27c_time[0]
    );

    MENU_SET_RINFO("%+d H%d",
        dt, (int)r27c_half[0]);
}

static MENU_UPDATE_FUNC(gd5d4_r27c_e1_update)
{
    if (r27c_seen <= 1)
    {
        MENU_SET_VALUE("N/A");
        return;
    }

    MENU_SET_VALUE("T%d P%02X A%02X",
        (int)r27c_type[1],
        r27c_param[1],
        r27c_arg[1]);

    int dt = (int)(
        r27c_time[1] - r27c_time[0]
    );

    MENU_SET_RINFO("%+d H%d",
        dt, (int)r27c_half[1]);
}

static MENU_UPDATE_FUNC(gd5d4_r27c_e2_update)
{
    if (r27c_seen <= 2)
    {
        MENU_SET_VALUE("N/A");
        return;
    }

    MENU_SET_VALUE("T%d P%02X A%02X",
        (int)r27c_type[2],
        r27c_param[2],
        r27c_arg[2]);

    int dt = (int)(
        r27c_time[2] - r27c_time[0]
    );

    MENU_SET_RINFO("%+d H%d",
        dt, (int)r27c_half[2]);
}

static MENU_UPDATE_FUNC(gd5d4_r27c_e3_update)
{
    if (r27c_seen <= 3)
    {
        MENU_SET_VALUE("N/A");
        return;
    }

    MENU_SET_VALUE("T%d P%02X A%02X",
        (int)r27c_type[3],
        r27c_param[3],
        r27c_arg[3]);

    int dt = (int)(
        r27c_time[3] - r27c_time[0]
    );

    MENU_SET_RINFO("%+d H%d",
        dt, (int)r27c_half[3]);
}

static MENU_UPDATE_FUNC(gd5d4_r27b_hs_update)
{
    MENU_SET_VALUE("P%d U%d",
        (int)r27b_press,
        (int)r27b_release);
}

static MENU_UPDATE_FUNC(gd5d4_r27b_mark_update)
{
    MENU_SET_VALUE("47:%d 61:%d",
        (int)r27b_e47,
        (int)r27b_e61);
}

static MENU_UPDATE_FUNC(gd5d4_r27b_t47_update)
{
    if (r27b_t47 != 0xffffffffU &&
        gd5d4_r26y_origin)
    {
        int delta = (int)(
            r27b_t47 - gd5d4_r26y_start_ms);
        MENU_SET_VALUE("%+d ms", delta);
    }
    else MENU_SET_VALUE("N/A");
}

static MENU_UPDATE_FUNC(gd5d4_r27b_t61_update)
{
    if (r27b_t61 != 0xffffffffU &&
        gd5d4_r26y_origin)
    {
        int delta = (int)(
            r27b_t61 - gd5d4_r26y_start_ms);
        MENU_SET_VALUE("%+d ms", delta);
    }
    else MENU_SET_VALUE("N/A");
}

static MENU_UPDATE_FUNC(gd5d4_r27b_meta_update)
{
    MENU_SET_VALUE("T%d A%02X K%d",
        (int)r27b_hs_type,
        r27b_hs_arg,
        (int)r27b_hs_fake);
}

static MENU_UPDATE_FUNC(gd5d4_r27a_pu_update)
{
    MENU_SET_VALUE("P%d U%d",
        (int)gd5d4_r27a_press,
        (int)gd5d4_r27a_release);
}

static MENU_UPDATE_FUNC(gd5d4_r27a_raw_update)
{
    MENU_SET_VALUE("47:%d 61:%d",
        (int)gd5d4_r27a_e47,
        (int)gd5d4_r27a_e61);
    MENU_SET_RINFO("32:%d", (int)gd5d4_r27a_e32);
}

static MENU_UPDATE_FUNC(gd5d4_r27a_event_update)
{
    MENU_SET_VALUE("T%d A%02X",
        (int)gd5d4_r27a_type,
        gd5d4_r27a_arg);
    MENU_SET_RINFO("K%d H%d",
        (int)gd5d4_r27a_fake,
        (int)gd5d4_r27a_half);
}

static MENU_UPDATE_FUNC(gd5d4_r27a_lag_update)
{
    if (gd5d4_r27a_press && gd5d4_r26y_origin)
    {
        int diff = (int)(
            gd5d4_r27a_press_ms -
            gd5d4_r26y_start_ms
        );
        MENU_SET_VALUE("%+d ms", diff);
    }
    else
    {
        MENU_SET_VALUE("N/A");
    }
}

static struct menu_entry gd5d4_r24c_menus[] =
{

    {
        .name="R27C Counts",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r27c_counts_update,
        .help="Half-shutter events before feature handlers."
    },
    {
        .name="R27C Event 1",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r27c_e0_update,
        .help="0x47 and 0x61/0x18 upstream counters."
    },
    {
        .name="R27C Event 2",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r27c_e1_update,
        .help="First 0x47 minus R26Y origin time."
    },
    {
        .name="R27E Request",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r27e_req_update,
        .help="First 0x61/0x18 minus R26Y origin time."
    },
    {
        .name="R27E Close",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r27e_close_update,
        .help="Last half-shutter event type/arg/fake."
    },
    {
        .name="R27A Press",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r27a_pu_update,
        .help="Observed half-shutter press/release events."
    },
    {
        .name="R27A Raw",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r27a_raw_update,
        .help="Observed Canon event markers."
    },
    {
        .name="R27A Event",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r27a_event_update,
        .help="Last half-shutter event metadata."
    },
    {
        .name="R27A Lag",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r27a_lag_update,
        .help="Event vs first closure-origin time."
    },
    {
        .name="R26Y Origin",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r26y_origin_update,
        .help="Origin 1=redraw state, 2=button event."
    },
    {
        .name="R26Y Event",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r26y_event_update,
        .help="Original type, param, arg; K=fake."
    },
    {
        .name="R26Y Delta",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r26y_delta_update,
        .help="Milliseconds from origin to close."
    },
    {
        .name="R26W Arm",
        .priv=&gd5d4_r26w_arm,
        .max=1,
        .update=gd5d4_r26w_arm_update,
        .help="Capture the next ML menu closure."
    },
    {
        .name="R26W State",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r26w_state_update,
        .help="GUI mode and GUI state at close."
    },
    {
        .name="R26W Flags",
        .priv=&gd5d4_r26w_dummy,
        .max=0,
        .update=gd5d4_r26w_flags_update,
        .help="Close flags, poll reason, host guard."
    },
    {
        .name="R26T Signal",
        .priv=&gd5d4_r26t_age,
        .max=7,
        .update=gd5d4_r26t_signal_update,
        .help="Last 8 non-repetitive GUI events."
    },
    {
        .name="R26T Signal ARG",
        .priv=&gd5d4_r26t_dummy,
        .max=0,
        .update=gd5d4_r26t_arg_update,
        .help="ARG of selected R26T Signal age."
    },
    {
        .name="R26T Noise4",
        .priv=&gd5d4_r26t_dummy,
        .max=0,
        .update=gd5d4_r26t_noise_update,
        .help="Type4 param0 count and last ARG."
    },
    {
        .name="R26R Capture",
        .priv=&gd5d4_r26r_arm,
        .max=1,
        .help="Set ON, touch ML menu, then reopen Debug."
    },
    {
        .name="R26R Events",
        .priv=&gd5d4_r26r_dummy,
        .max=0,
        .update=gd5d4_r26r_count_update,
        .help="Menu GUI events recorded before Canon routing."
    },
    {
        .name="R26R History",
        .priv=&gd5d4_r26r_age,
        .max=7,
        .update=gd5d4_r26r_history_update,
        .help="0=newest, 7=oldest; T=type, P=param."
    },
    {
        .name="R24C Samples",
        .priv=&gd5d4_r24c_menu_dummy,
        .max=0,
        .update=gd5d4_r24c_count_update,
        .help="Combined graph samples, capped at 192."
    },
    {
        .name="R24C YUV avg/max",
        .priv=&gd5d4_r24c_menu_dummy,
        .max=0,
        .update=gd5d4_r24c_yuv_update,
        .help="hist_build execution time, microseconds."
    },
    {
        .name="R24C WF avg/max",
        .priv=&gd5d4_r24c_menu_dummy,
        .max=0,
        .update=gd5d4_r24c_wf_update,
        .help="Waveform cache section, microseconds."
    },
    {
        .name="R24C HIST avg/max",
        .priv=&gd5d4_r24c_menu_dummy,
        .max=0,
        .update=gd5d4_r24c_hist_update,
        .help="Histogram cache section, microseconds."
    },
    {
        .name="R24C Total avg/max",
        .priv=&gd5d4_r24c_menu_dummy,
        .max=0,
        .update=gd5d4_r24c_total_update,
        .help="Complete combined producer, microseconds."
    },
    {
        .name="R24C Period avg/max",
        .priv=&gd5d4_r24c_menu_dummy,
        .max=0,
        .update=gd5d4_r24c_interval_update,
        .help="Time between combined producer starts."
    },
    {
        .name="R24C Clock read",
        .priv=&gd5d4_r24c_menu_dummy,
        .max=0,
        .update=gd5d4_r24c_clock_update,
        .help="Two consecutive clock reads, microseconds."
    },
    {
        .name="R25B Sleep 33/200",
        .priv=&gd5d4_r24c_menu_dummy,
        .max=0,
        .update=gd5d4_r25b_sleep_update,
        .help="Number of 33ms / 200ms sleep choices."
    },

    {
        .name="R26D Fast/probe",
        .priv=&gd5d4_r24c_menu_dummy,
        .max=0,
        .update=gd5d4_r26d_debug_update,
        .help="Number of 33ms / 200ms sleep choices."
    },

};
#endif

static void zebra_init()
{
    precompute_yuv2rgb();

#ifdef CONFIG_5D4
    /*
     * LIVEGND13-R3:
     * Keep all Live GND code compiled and linked,
     * but suppress Shoot menu registration at runtime.
     */
    static volatile int livegnd13_register_menu = 0;

    if (livegnd13_register_menu)
    {
        menu_add(
            "Shoot",
            live_gnd_menus,
            COUNT(live_gnd_menus)
        );
    }
#endif

    menu_add( "Overlay", zebra_menus, COUNT(zebra_menus) );
    menu_add( "Debug", livev_dbg_menus, COUNT(livev_dbg_menus) );

#if defined(CONFIG_5D4) && defined(FEATURE_HISTOGRAM) && defined(FEATURE_WAVEFORM)
    /* The legacy probes include the only arm controls for R26R/R26W. */
    const int register_legacy_debug = 0;
    if (register_legacy_debug)
        menu_add("Debug", gd5d4_r24c_menus, COUNT(gd5d4_r24c_menus));
#endif
    //~ menu_add( "Movie", movie_menus, COUNT(movie_menus) );
    //~ menu_add( "Config", cfg_menus, COUNT(cfg_menus) );
    #ifdef FEATURE_CROPMARKS
    menu_add( "Overlay", cropmarks_menu, COUNT(cropmarks_menu) );
    #endif
}

INIT_FUNC(__FILE__, zebra_init);


static void make_overlay()
{
    clrscr();

    bmp_printf(FONT_MED, 0, 0, "Saving overlay...");

    struct vram_info * vram = get_yuv422_vram();
    uint8_t * const lvram = vram->vram;
    if (!lvram) return;

    uint8_t * const bvram = bmp_vram();
    if (!bvram) return;

    // difficulty: in play mode, image buffer may have different size/position than in LiveView
    // => normalized xn and yn will fix this
    for (int yn = 0; yn < 480; yn++)
    {
        int y = N2BM_Y(yn);
        //~ int k;
        uint16_t * const v_row = (uint16_t*)( lvram        + BM2LV_R(y)); // 1 pixel
        uint8_t  * const b_row = (uint8_t*) ( bvram        + BM_R(y));    // 1 pixel
        uint8_t  * const m_row = (uint8_t*) ( bvram_mirror + BM_R(yn));    // 1 pixel
        uint16_t* lvp; // that's a moving pointer through lv vram
        uint8_t* bp;   // through bmp vram
        uint8_t* mp;   // through bmp vram mirror
        for (int xn = 0; xn < 720; xn++)
        {
            int x = N2BM_X(xn);
            lvp = v_row + BM2LV_X(x);
            bp = b_row + x;
            mp = m_row + xn;
            *bp = *mp = ((*lvp) * 41 >> 16) + 38;
        }
    }
    FILE* f = FIO_CreateFile("ML/DATA/overlay.dat");
    if (f)
    {
        /* note: bvram_mirror's size is smaller than BMP_VRAM_SIZE */
        FIO_WriteFile( f, (const void *) bvram_mirror, BMPPITCH * 480);
        FIO_CloseFile(f);
        bmp_printf(FONT_MED, 0, 0, "Overlay saved.   ");
    }
    else
    {
        bmp_printf(FONT_MED, 0, 0, "Overlay error.   ");
    }
    msleep(1000);
}

static void show_overlay()
{
    const char * overlay_filename = "ML/DATA/overlay.dat";
    if (!is_file(overlay_filename))
    {
        /* no overlay configured yet */
        return;
    }

    get_yuv422_vram();
    uint8_t * const bvram = bmp_vram_real();
    if (!bvram) return;
    
    clrscr();

    int size = 0;
    void * overlay = read_entire_file(overlay_filename, &size);
    if (!overlay)
    {
        ASSERT(0);
        return;
    }

    for (int y = os.y0; y < os.y_max; y++)
    {
        int yn = BM2N_Y(y);
        int ym = yn - (int)transparent_overlay_offy; // normalized with offset applied
        uint8_t * const b_row = (uint8_t*)( bvram + y * BMPPITCH);     // 1 pixel
        uint8_t * const m_row = (uint8_t*)( overlay + ym * BMPPITCH);  // 1 pixel
        uint8_t* bp;  // through bmp vram
        uint8_t* mp;  // through our overlay
        if (ym < 0 || ym >= 480) continue;

        for (int x = os.x0; x < os.x_max; x++)
        {
            int xn = BM2N_X(x);
            int xm = xn - (int)transparent_overlay_offx;
            bp = b_row + x;
            mp = m_row + xm;
            if (((x+y) % 2) && xm >= 0 && xm < 720)
                *bp = *mp;
        }
    }

    bvram_mirror_clear();
    afframe_clr_dirty();

    free(overlay);
}

static void transparent_overlay_from_play()
{
    /* go to play mode if not already there */
    enter_play_mode();
    
    /* create overlay from current image */
    make_overlay();

    /* go to LiveView */
    force_liveview();
    
    /* the overlay will now be displayed from cropmarks.c */
}

PROP_HANDLER(PROP_LV_ACTION)
{
    zoom_overlay_triggered_by_focus_ring_countdown = 0;
    
    idle_globaldraw_disable = 0;
    if (buf[0] == 0) lv_paused = 0;
    
    #ifdef FEATURE_EXPO_OVERRIDE
    bv_auto_update();
    #endif
    
    #ifdef FEATURE_LV_ZOOM_SETTINGS
    zoom_sharpen_step();
    #endif

    #ifdef CONFIG_500D
    if (buf[0] == 0 && !is_manual_focus())
    {
        /* disable the "Perform autofocus with AE lock <*> button" message in LiveView */
        extern void FirstWarningTimer_CBR(void);
        FirstWarningTimer_CBR();
    }
    #endif
}

void peaking_benchmark()
{
    int old_lv = lv;
    int old_peaking = focus_peaking;
    focus_peaking = 1;
    msleep(1000);
    fake_simple_button(BGMT_PLAY);
    msleep(2000);
    int a = get_seconds_clock();
    lv = 1; // lie, to force using the liveview algorithm which is relevant for benchmarking
    for (int i = 0; i < 1000; i++)
    {
        draw_zebra_and_focus(0,1);
    }
    int b = get_seconds_clock();
    NotifyBox(10000, "%d seconds => %d fps", b-a, 1000 / (b-a));
    beep();
    lv = old_lv;
    focus_peaking = old_peaking;
}
