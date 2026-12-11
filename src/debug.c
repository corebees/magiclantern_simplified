/** \file
 * Magic Lantern debugging and reverse engineering code
 */
#include "dryos.h"
#include "bmp.h"
#include "tasks.h"
#include "debug.h"
#include "menu.h"
#include "powersave.h"
#include "property.h"
#include "config.h"
#include "gui.h"
#include "lens.h"
#include "fio-ml.h"
#include "version.h"
#include "edmac.h"
#include "asm.h"
#include "beep.h"
#include "screenshot.h"
#include "console.h"
#include "zebra.h"
#include "shoot.h"
#include "cropmarks.h"
#include "fw-signature.h"
#include "lvinfo.h"
#include "raw.h"
#if defined(CONFIG_5D4_133) && defined(CONFIG_RAWPHOTO01_RESEARCH)
#include "fio-ml.h"
#include "math.h"
#endif
#include "rom_values.h"

#ifdef CONFIG_DEBUG_INTERCEPT
#include "dm-spy.h"
#include "tp-spy.h"
#endif

#ifdef CONFIG_MODULES
#include "module.h"
#endif

#if defined(CONFIG_600D) && defined(CONFIG_AUDIO_600D_DEBUG)
void audio_reg_dump_once();
#endif

#if defined(CONFIG_EDMAC_MEMCPY)
#include "edmac-memcpy.h"
#endif

extern int config_autosave;
extern void config_autosave_toggle(void* unused, int delta);

static struct semaphore * beep_sem = 0;

static void debug_init_func()
{
    beep_sem = create_named_semaphore("beep_sem", SEM_CREATE_UNLOCKED);
}
INIT_FUNC("debug", debug_init_func);

void NormalDisplay();
void MirrorDisplay();
static void HijackFormatDialogBox_main();
void debug_menu_init();
void display_on();
void display_off();


void fake_halfshutter_step();

#ifdef CONFIG_DEBUG_INTERCEPT
void j_debug_intercept() { debug_intercept(); }
void j_tp_intercept() { tp_intercept(); }
#endif

#if CONFIG_DEBUGMSG
static int draw_prop = 0;

static int dbg_propn = 0;
static void
draw_prop_reset( void * priv )
{
    dbg_propn = 0;
}
#endif

void _card_led_on()
{
#ifdef CARD_LED_ADDRESS
    *(volatile uint32_t*) (CARD_LED_ADDRESS) = (LEDON);
#endif
}

void _card_led_off()
{
#ifdef CARD_LED_ADDRESS
    *(volatile uint32_t*) (CARD_LED_ADDRESS) = (LEDOFF);
#endif
}

void info_led_on()
{
    #ifdef CONFIG_VXWORKS
    LEDBLUE = LEDON;
    #elif defined(CONFIG_BLUE_LED)
    call("EdLedOn");
    #else
    _card_led_on();
    #endif
}
void info_led_off()
{
    #ifdef CONFIG_VXWORKS
    LEDBLUE = LEDOFF;
    #elif defined(CONFIG_BLUE_LED)
    call("EdLedOff");
    #else
    _card_led_off();
    #endif
}
void info_led_blink(int times, int delay_on, int delay_off)
{
    for (int i = 0; i < times; i++)
    {
        info_led_on();
        msleep(delay_on);
        info_led_off();
        msleep(delay_off);
    }
}

#ifdef CONFIG_DIGIC_8X
// This func is used when backing up ROM from Debug menu.
//
// These cams seem to disallow reads from ROM when using FIO_WriteFile().
// The check is explicit.  See "buf is ROM addr" string.
// Reason is unknown.  Possibly DMA related, these ranges might not be
// accessible to DMA on these cams?  Untested guess.
static void chunk_save(FILE *f, uint32_t src_addr, int chunk_size, int chunk_count, int y)
{
    if (src_addr == 0)
        return;

    char *buf = malloc(chunk_size);
    if (buf == NULL)
    {
        bmp_printf(FONT_LARGE, 0, y, "Couldn't alloc for chunk save");
        return;
    }

    for (int i = 0; i < chunk_count; i++)
    {
        bmp_printf(FONT_LARGE, 0, y, "chunk: %d", i);
        memcpy(buf, (uint32_t *)(src_addr + chunk_size * i), chunk_size);
        sync_caches();
        FIO_WriteFile(f, buf, chunk_size);
    }
    free(buf);
    buf = NULL;
}
#endif

static void dump_rom_task(void* priv, int unused)
{
    msleep(200);
    FILE * f = NULL;

// Digic 6 doesn't have ROM0
#if defined(ROM0_SIZE) && (ROM0_SIZE != 0)
    // this skips D6 by default, which we've never seen with ROM0
    f = FIO_CreateFile("ML/LOGS/ROM0.BIN");
    if (f)
    {
        bmp_printf(FONT_LARGE, 0, 100, "Writing ROM0");

        #ifdef CONFIG_DIGIC_8X // these can't FIO_WriteFile() direct from ROM
        const int chunk_count = 32;
        const int chunk_size = ROM0_SIZE / chunk_count;
        if (chunk_size * chunk_count != ROM0_SIZE) // didn't divide cleanly by chunk_count
        {
            bmp_printf(FONT_LARGE, 0, 130, "Err, unexpected ROM size: %d", ROM0_SIZE);
            return;
        }
        chunk_save(f, ROM0_ADDR, chunk_size, chunk_count, 130);

        #else // pre-D8 cams can write direct from ROM
        FIO_WriteFile(f, (void*)ROM0_ADDR, ROM0_SIZE);
        #endif

        FIO_CloseFile(f);
        bmp_printf(FONT_LARGE, 0, 160, "ROM0 done");
    }
    msleep(200);
#endif

#if defined(ROM1_SIZE) && (ROM1_SIZE != 0)
    f = FIO_CreateFile("ML/LOGS/ROM1.BIN");
    if (f)
    {
        bmp_printf(FONT_LARGE, 0, 190, "Writing ROM1");

        #ifdef CONFIG_DIGIC_8X
        const int chunk_count = 32;
        const int chunk_size = ROM1_SIZE / chunk_count;
        if (chunk_size * chunk_count != ROM1_SIZE) // didn't divide cleanly by chunk_count
        {
            bmp_printf(FONT_LARGE, 0, 220, "Err, unexpected ROM size: %d", ROM1_SIZE);
            return;
        }
        chunk_save(f, ROM1_ADDR, chunk_size, chunk_count, 220);

        #else // pre-D8 cams can write direct from ROM
        FIO_WriteFile(f, (void*)ROM1_ADDR, ROM1_SIZE);
        #endif

        FIO_CloseFile(f);
        bmp_printf(FONT_LARGE, 0, 250, "ROM1 done");
    }
    msleep(200);
#endif

    dump_big_seg(4, "ML/LOGS/RAM4.BIN");
}

static void dump_img_task(void* priv, int unused)
{
    for (int i = 5; i > 0; i--)
    {
        NotifyBox(1000, "Will dump VRAMs in %d s...", i);
        msleep(1000);
    }
    NotifyBox(5000, "Dumping VRAMs...");
    
    FILE * f = NULL;
    char pattern[0x80];
    char filename[0x80];
    
    char* video_mode = get_video_mode_name(0);
    char* display_device = get_display_device_name();
    

    int path_len = snprintf(pattern, sizeof(pattern), "%s/%s/%s/", CAMERA_MODEL, video_mode, display_device);
    
    /* make sure the VRAM parameters are updated */
    get_yuv422_vram();
    get_yuv422_hd_vram();

    snprintf(pattern + path_len, sizeof(pattern) - path_len, "LV-%%03d.422", 0);
    get_numbered_file_name(pattern, 999, filename, sizeof(filename));
    f = FIO_CreateFile(filename);
    if (f)
    {
        FIO_WriteFile(f, vram_lv.vram, vram_lv.height * vram_lv.pitch);
        FIO_CloseFile(f);
    }

    snprintf(pattern + path_len, sizeof(pattern) - path_len, "HD-%%03d.422", 0);
    get_numbered_file_name(pattern, 999, filename, sizeof(filename));
    f = FIO_CreateFile(filename);
    if (f)
    {
        FIO_WriteFile(f, vram_hd.vram, vram_hd.height * vram_hd.pitch);
        FIO_CloseFile(f);
    }

#ifdef CONFIG_RAW_LIVEVIEW
    snprintf(pattern + path_len, sizeof(pattern) - path_len, "RAW-%%03d.DNG", 0);
    get_numbered_file_name(pattern, 999, filename, sizeof(filename));
    
    if (lv) raw_lv_request();
    if (raw_update_params())
    {
        /* first frames right after enabling the raw buffer might be corrupted, figure out why */
        /* todo: fix it in the raw backend */
        wait_lv_frames(3);
        raw_set_dirty();
        raw_update_params();
        
        /* make a copy of the raw buffer, because it's being updated while we are saving it */
        void* buf = malloc(raw_info.frame_size);
        if (buf)
        {
            memcpy(buf, raw_info.buffer, raw_info.frame_size);
            struct raw_info local_raw_info = raw_info;
            local_raw_info.buffer = buf;
            save_dng(filename, &local_raw_info);
            free(buf);
        }
    }
    if (lv) raw_lv_release();
    
    if (!is_file(filename))
    {
        /* if we don't have any raw data, create an empty DNG just to keep file numbering consistent */
        f = FIO_CreateFile(filename);
        FIO_CloseFile(f);
    }
#endif

    /* create a log file with relevant settings */
    snprintf(pattern + path_len, sizeof(pattern) - path_len, "VRAM-%%03d.LOG", 0);
    get_numbered_file_name(pattern, 999, filename, sizeof(filename));
    f = FIO_CreateFile(filename);
    if (f)
    {
        my_fprintf(f, "display=%d (hdmi=%d code=%d rca=%d)\n", EXT_MONITOR_CONNECTED, ext_monitor_hdmi, hdmi_code, _ext_monitor_rca);
        my_fprintf(f, "lv=%d (zoom=%d dispmode=%d rec=%d)\n", lv, lv_dispsize, lv_disp_mode, RECORDING_H264);
        my_fprintf(f, "movie=%d (res=%d crop=%d fps=%d)\n", is_movie_mode(), video_mode_resolution, video_mode_crop, video_mode_fps);
        my_fprintf(f, "play=%d (ph=%d, mv=%d, qr=%d)\n", PLAY_MODE, is_pure_play_photo_mode(), is_pure_play_movie_mode(), QR_MODE);
        
        FIO_CloseFile(f);
    }

    NotifyBox(2000, "Done :)");
    beep();
}

#ifdef FEATURE_GUIMODE_TEST
// beware, might be dangerous, some gui modes will give errors
void guimode_test()
{
    msleep(1000);
    for (int i = 0; i < 99; i++)
    {
        // some GUI modes may lock-up the camera or reboot
        // if this is the case, the troublesome mode will be skipped at next reboot.
        char fn[50];
        snprintf(fn, sizeof(fn), "VRAM%d.BMP", i);

        if (FIO_GetFileSize_direct(fn) != 0xFFFFFFFF) // this gui mode was already tested?
            continue;

        NotifyBox(500, "Trying GUI mode %d...", i);
        save_mem_to_file(fn, 0, fn); // temporary flag to indicate that this GUI mode was tried (and probably found to be troublesome)
        msleep(200);

        SetGUIRequestMode(i);

        msleep(1000);
        FIO_RemoveFile(fn);

        take_screenshot(SCREENSHOT_FILENAME_AUTO, SCREENSHOT_BMP);

        // try to reset to initial gui mode
        SetGUIRequestMode(0);
        SetGUIRequestMode(1);
        SetGUIRequestMode(0);

        msleep(1000);
    }
}
#endif

static void run_test()
{
    DryosDebugMsg(0, 15, "run_test fired");

    // This is useful for devs, via normal users, as it dumps the internal
    // log to disk as log0000.log.  This holds DryosDebugMsg() messages,
    // before sending to uart.  Holds more events than you see on uart,
    // since dm_store is more permissive than dm_print.
    call("dumpf");

#if 0 && defined(CONFIG_200D)
    // Want to run a quick test?  You can hack it in here,
    // after modifying the above guards.  The guards allow
    // you to hack in whatever hard-coded per cam constants
    // you want, if you're doing that kind of thing.
#endif

}

#ifdef FEATURE_BOOTFLAG_MENU
static void bootflag_disable(void* priv, int delta)
{
    console_show();
    printf("Call DisableBootDisk()\n");

    call("DisableBootDisk");

    printf("done.\n");
}

static void bootflag_enable(void* priv, int delta)
{
  console_show();
  printf("Call EnableBootDisk()\n");

  call("EnableBootDisk");

  printf("done.\n");
}
#endif

static void unmount_sd_card()
{
    extern void FSUunMountDevice(int drive);
    
    msleep(1000);
    console_clear();
    console_show();
    
    /* call shutdown hooks that need to save configs */
    config_save_at_shutdown();

#if defined(CONFIG_MODULES)
    extern int module_shutdown();
    module_shutdown();
#endif
    
    /* unmount the SD card */
    FSUunMountDevice(2);
    
    printf("Unmounted SD card.\n");
    printf("You may now copy files remotely on your wifi card.\n");
    printf("Press shutter halfway to reboot.\n");
    
    while (!get_halfshutter_pressed())
    {
        info_led_on();
        msleep(10);
    }

    int reboot = 0;
    prop_request_change(PROP_REBOOT, &reboot, 4);
}

#if CONFIG_DEBUGMSG
static void dbg_draw_props(int changed);
static unsigned dbg_last_changed_propindex = 0;

void
memfilt(void* m, void* M, int value)
{
    int k = 0;
    bmp_printf(FONT_SMALL, 0, 0, "%8x", value);
    for (void* i = m; i < M; i ++)
    {
        if ((*(uint8_t*)i) == value)
        {
            int x =  10 + 4 * 22 * (k % 8);
            int y =  10 + 12 * (k / 8);
            bmp_printf(FONT_SMALL, x, y, "%8x", i);
            k = (k + 1) % 240;
        }
    }
    int x =  10 + 4 * 22 * (k % 8);
    int y =  10 + 12 * (k / 8);
    bmp_printf(FONT_SMALL, x, y, "        ");
}
#endif

static int screenshot_sec = 0;


#ifdef CONFIG_HEXDUMP

CONFIG_INT("hexdump", hexdump_addr, 0x24298);

int hexdump_enabled = 0;

static MENU_UPDATE_FUNC (hexdump_print_value_hex)
{
    MENU_SET_VALUE("0x%x",
        MEMX(hexdump_addr)
    );
}

static MENU_UPDATE_FUNC (hexdump_print_value_int32)
{
    MENU_SET_VALUE(
        "%d",
        MEMX(hexdump_addr)
    );
}

static MENU_UPDATE_FUNC (hexdump_print_value_int16)
{
    int value = MEMX(hexdump_addr);
    MENU_SET_VALUE(
        "%d %d",
        value & 0xFFFF, (value>>16) & 0xFFFF
    );
}

static MENU_UPDATE_FUNC (hexdump_print_value_int8)
{
    int value = MEMX(hexdump_addr);
    MENU_SET_VALUE(
        "%d %d %d %d",
        (int8_t)( value      & 0xFF),
        (int8_t)((value>>8 ) & 0xFF),
        (int8_t)((value>>16) & 0xFF),
        (int8_t)((value>>24) & 0xFF)
    );
}

static MENU_UPDATE_FUNC (hexdump_print_value_str)
{
    if (hexdump_addr & 0xF0000000) return;
    MENU_SET_VALUE(
        "%s",
        (char*)hexdump_addr
    );
}

static void
hexdump_toggle_value_int32(void * priv, int delta)
{
    MEM(hexdump_addr) += delta;
}

static void
hexdump_toggle_value_int16(void * priv, int delta)
{
    (*(int16_t*)(hexdump_addr+2)) += delta;
}

int hexdump_prev = 0;
void hexdump_back(void* priv, int dir)
{
    hexdump_addr = hexdump_prev;
}
void hexdump_deref(void* priv, int dir)
{
    if (dir < 0) hexdump_back(priv, dir);
    hexdump_prev = hexdump_addr;
    hexdump_addr = MEMX(hexdump_addr);
}
#endif

static int crash_log_requested = 0;
void request_crash_log(int type)
{
    crash_log_requested = type;
}

static int core_dump_requested = 0;
static int core_dump_req_from = 0;
static int core_dump_req_size = 0;
void request_core_dump(int from, int size)
{
    core_dump_req_from = from;
    core_dump_req_size = size;
    core_dump_requested = 1;
}

extern int GetFreeMemForAllocateMemory();

#ifdef CONFIG_CRASH_LOG
static void save_crash_log()
{
    static char log_filename[100];

    int log_number = 0;
    for (log_number = 0; log_number < 100; log_number++)
    {
        snprintf(log_filename, sizeof(log_filename), crash_log_requested == 1 ? "CRASH%02d.LOG" : "ASSERT%02d.LOG", log_number);
        uint32_t size;
        if( FIO_GetFileSize( log_filename, &size ) != 0 ) break;
        if (size == 0) break;
    }

    FILE* f = FIO_CreateFile(log_filename);
    if (f)
    {
        my_fprintf(f, "%s\n", get_assert_msg());
        my_fprintf(f,
            "Magic Lantern version: %s\n"
            "Git commit: %s\n"
            "Built on %s by %s.\n",
            build_version,
            build_id,
            build_date,
            build_user);

        int M = GetFreeMemForAllocateMemory();
        int m = GetFreeMemForMalloc();
        my_fprintf(f,
            "Free Memory  : %dK + %dK\n",
            m/1024, M/1024
        );

        FIO_CloseFile(f);
    }

    msleep(1000);

    if (crash_log_requested == 1)
    {
        NotifyBox(5000, "Crash detected - log file saved.\n"
                        "Pls send CRASH%02d.LOG to ML devs.\n"
                        "\n"
                        "%s", log_number, get_assert_msg());
    }
    else
    {
        printf("%s\n", get_assert_msg());
        console_show();
    }

}

static void crash_log_step()
{
    static int dmlog_saved = 0;
    if (crash_log_requested)
    {
        //~ beep();
        save_crash_log();
        crash_log_requested = 0;
        msleep(2000);
    }

    if (core_dump_requested)
    {
        NotifyBox(100000, "Saving core dump, please wait...\n");
        save_mem_to_file((void*)core_dump_req_from, core_dump_req_from + core_dump_req_size, "COREDUMP.DAT");
        NotifyBox(10000, "Pls send COREDUMP.DAT to ML devs.\n");
        core_dump_requested = 0;
    }

    //~ bmp_printf(FONT_MED, 100, 100, "%x ", get_current_dialog_handler());
    extern thunk ErrForCamera_handler;
    if (get_current_dialog_handler() == &ErrForCamera_handler)
    {
        if (!dmlog_saved)
        {
            beep();
            NotifyBox(10000, "Saving debug log...");
            call("dumpf");
        }
        dmlog_saved = 1;
    }
    else dmlog_saved = 0;
}
#endif

static void
debug_loop_task( void* unused ) // screenshot, draw_prop
{
    TASK_LOOP
    {
#ifdef CONFIG_HEXDUMP
        if (hexdump_enabled)
            bmp_hexdump(FONT_SMALL, 0, 480-120, (void*) hexdump_addr, 32*10);
#endif

        #ifdef FEATURE_SCREENSHOT
        if (screenshot_sec)
        {
            info_led_blink(1, 20, 1000-20-200);
            screenshot_sec--;
            if (!screenshot_sec)
                take_screenshot(SCREENSHOT_FILENAME_AUTO, SCREENSHOT_BMP | SCREENSHOT_YUV);
        }
        #endif

        #ifdef CONFIG_RESTORE_AFTER_FORMAT
        if (MENU_MODE)
        {
            HijackFormatDialogBox_main();
        }
        #endif

        #if CONFIG_DEBUGMSG
        if (draw_prop)
        {
            dbg_draw_props(dbg_last_changed_propindex);
            continue;
        }
        #endif

        #ifdef CONFIG_CRASH_LOG
        crash_log_step();
        #endif

        msleep(200);
    }
}

static void screenshot_start(void* priv, int delta)
{
    screenshot_sec = 10;
}

#ifdef FEATURE_SHOW_IMAGE_BUFFERS_INFO
static MENU_UPDATE_FUNC(image_buf_display)
{
    MENU_SET_VALUE(
        "%dx%d, %dx%d",
        vram_lv.width, vram_lv.height,
        vram_hd.width, vram_hd.height
    );
}
#endif

static MENU_UPDATE_FUNC(shuttercount_display)
{
#if defined(CONFIG_DIGIC_8X)
    // just shutter count value
    MENU_SET_VALUE("%d", shutter_count);
#else
    MENU_SET_VALUE(
        "%dK = %d+%d",
        (shutter_count_plus_lv_actuations + 500) / 1000,
        shutter_count, shutter_count_plus_lv_actuations - shutter_count
    );
#endif

    if (shutter_count_plus_lv_actuations > CANON_SHUTTER_RATING*2)
    {
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Lets break Guiness World Records (rated lifespan %d).", CANON_SHUTTER_RATING);
    }
    else if (shutter_count_plus_lv_actuations > CANON_SHUTTER_RATING)
    {
        MENU_SET_WARNING(MENU_WARN_INFO, "Lifespans are for wimps (rated lifespan %d).", CANON_SHUTTER_RATING);
    }
    else if (shutter_count_plus_lv_actuations > CANON_SHUTTER_RATING/2)
    {
        MENU_SET_WARNING(MENU_WARN_INFO, "I hope I get to rated lifespan (rated lifespan %d).", CANON_SHUTTER_RATING);
    }
    else
    {
        MENU_SET_WARNING(MENU_WARN_INFO, "You may get around %d.", CANON_SHUTTER_RATING);
    }
}

#if defined(CONFIG_DIGIC_8X)
static MENU_UPDATE_FUNC(totalshutter_display)
{
    MENU_SET_VALUE("%d", shutter_count);
    MENU_SET_WARNING(
        MENU_WARN_ADVICE,
        "May drift a bit - check after restart for accurate values.");
}
static MENU_UPDATE_FUNC(totalmirror_display)
{
    MENU_SET_VALUE("%d", total_mirror_count);
    MENU_SET_WARNING(
        MENU_WARN_ADVICE,
        "May drift a bit - check after restart for accurate values.");
}
static MENU_UPDATE_FUNC(totalshoot_display)
{
    MENU_SET_VALUE("%d", total_shots_count);
    MENU_SET_WARNING(
        MENU_WARN_ADVICE,
        "May drift a bit - check after restart for accurate values.");
}
#endif

#ifdef FEATURE_SHOW_CMOS_TEMPERATURE
#ifdef EFIC_CELSIUS
#define FAHRENHEIT (EFIC_CELSIUS * 9 / 5 + 32)
static MENU_UPDATE_FUNC(efictemp_display)
{
    MENU_SET_VALUE(
        "%d C, %d F, %d raw",
        EFIC_CELSIUS, FAHRENHEIT, efic_temp
    );
}
#else
static MENU_UPDATE_FUNC(efictemp_display)
{
    MENU_SET_VALUE(
        "%d raw (help needed)",
        efic_temp
    );
}
#endif
#endif

#if 0 // CONFIG_5D2
static void ambient_display(
    void *            priv,
    int            x,
    int            y,
    int            selected
)
{
    extern int lightsensor_raw_value;
    int ev = gain_to_ev_scaled(lightsensor_raw_value, 10);
    bmp_printf(
        selected ? MENU_FONT_SEL : MENU_FONT,
        x, y,
        "Ambient light: %d.%d EV",
        ev/10, ev%10
    );
    menu_draw_icon(x, y, MNI_ON, 0);
}
#endif

#ifdef FEATURE_DEBUG_PROP_DISPLAY
static CONFIG_INT("prop.i", prop_i, 0);
static CONFIG_INT("prop.j", prop_j, 0);
static CONFIG_INT("prop.k", prop_k, 0);

static MENU_UPDATE_FUNC (prop_display)
{
    unsigned prop = (prop_i << 24) | (prop_j << 16) | (prop_k);
    int* data = 0;
    size_t len = 0;
    int err = prop_get_value(prop, (void **) &data, &len);
    MENU_SET_VALUE(
    "%8x: %d: %x %x %x %x\n"
        "'%s' ",
        prop,
        len,
        len > 0x00 ? data[0] : 0,
        len > 0x04 ? data[1] : 0,
        len > 0x08 ? data[2] : 0,
        len > 0x0c ? data[3] : 0,
        strlen((const char *) data) < 100 ? (const char *) data : ""
    );
}

void prop_dump()
{
    FILE* f = FIO_CreateFile("ML/LOGS/PROP.LOG");
    if (!f)
    {
        return;
    }

    FILE* g = FIO_CreateFile("ML/LOGS/PROP-STR.LOG");
    if (!g)
    {
        FIO_CloseFile(f);
        return;
    }

    unsigned i, j, k;

    for( i=0 ; i<256 ; i++ )
    {
        if (i > 0x10 && i != 0x80) continue;
        for( j=0 ; j<=0xA ; j++ )
        {
            for( k=0 ; k<0x50 ; k++ )
            {
                unsigned prop = 0
                    | (i << 24)
                    | (j << 16)
                    | (k <<  0);

                bmp_printf(FONT_LARGE, 0, 0, "PROP %x...", prop);
                int* data = 0;
                size_t len = 0;
                int err = prop_get_value(prop, (void **) &data, &len);
                if (!err)
                {
                    my_fprintf(f, "\nPROP %8x: %5d:", prop, len );
                    my_fprintf(g, "\nPROP %8x: %5d:", prop, len );
                    for (unsigned int i = 0; i < (MIN(len,40)+3)/4; i++)
                    {
                        my_fprintf(f, "%8x ", data[i]);
                    }
                    if (strlen((const char *) data) < 100) my_fprintf(g, "'%s'", data);
                }
            }
        }
    }
    FIO_CloseFile(f);
    FIO_CloseFile(g);
    beep();
    redraw();
}

static void prop_toggle_i(void* priv, int unused) {prop_i = prop_i < 5 ? prop_i + 1 : prop_i == 5 ? 0xE : prop_i == 0xE ? 0x80 : 0; }
static void prop_toggle_j(void* priv, int unused) {prop_j = MOD(prop_j + 1, 0x10); }
static void prop_toggle_k(void* priv, int dir) {if (dir < 0) prop_toggle_j(priv, dir); prop_k = MOD(prop_k + 1, 0x51); }
#endif

#ifdef CONFIG_KILL_FLICKER
void menu_kill_flicker()
{
    gui_stop_menu();
    canon_gui_disable_front_buffer();
}
#endif


extern MENU_UPDATE_FUNC(tasks_print);
extern MENU_UPDATE_FUNC(batt_display);
extern MENU_SELECT_FUNC(tasks_toggle_flags);

extern int show_cpu_usage_flag;

static int gui_events_show = 0;
static MENU_SELECT_FUNC(gui_events_toggle);

#ifdef CONFIG_5D4_133

CONFIG_INT("post.deflicker.classic.target",
           rawphoto_classic_target, -4);

/* C05: reflect the actual armed backend state. */
int rawphoto_classic_ui_on;

static int rawphoto_classic_session;
static int rawphoto_adaptive_mode;
static int rawphoto_adaptive_abort;

/* ADP-A04: session-local Adaptive parameters. */
static const unsigned rawphoto_adaptive_windows[] =
    {3, 5, 7, 9, 15, 21, 31};

static const int rawphoto_adaptive_guard_tenths[] =
    {0, 4, 5, 6, 8, 10, 12};

static int rawphoto_adaptive_window_choice = 2;
static int rawphoto_adaptive_guard_choice = 3;

static unsigned rawphoto_adaptive_session_window = 7;
static float rawphoto_adaptive_session_guard = 0.6f;

/* UX03-A03: observational UI state.
 * No intervention in capture, guards or XMP publication.
 */
enum
{
    RP_UI_READY = 0,
    RP_UI_ARMING,
    RP_UI_CAPTURING,
    RP_UI_EXPORTING,
    RP_UI_COMPLETED,
    RP_UI_ABORTED
};

static unsigned rawphoto_ui_state;
static unsigned rawphoto_ui_frames;
static unsigned rawphoto_ui_published;
static unsigned rawphoto_ui_preserved;
static unsigned rawphoto_ui_skipped;

static void rawphoto_ui_set_state(unsigned state)
{
    __atomic_store_n(&rawphoto_ui_state, state,
                     __ATOMIC_RELEASE);
}

static unsigned rawphoto_ui_get_state(void)
{
    return __atomic_load_n(&rawphoto_ui_state,
                           __ATOMIC_ACQUIRE);
}

static void rawphoto_ui_reset(unsigned state)
{
    __atomic_store_n(&rawphoto_ui_frames, 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&rawphoto_ui_published, 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&rawphoto_ui_preserved, 0,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&rawphoto_ui_skipped, 0,
                     __ATOMIC_RELEASE);
    rawphoto_ui_set_state(state);
}

static void rawphoto_ui_record_frame(void)
{
    __atomic_add_fetch(&rawphoto_ui_frames, 1,
                       __ATOMIC_RELAXED);
}

static void rawphoto_ui_record_publish(int result)
{
    if (result == 1)
        __atomic_add_fetch(&rawphoto_ui_published, 1,
                           __ATOMIC_RELAXED);
    else if (result == 2)
        __atomic_add_fetch(&rawphoto_ui_preserved, 1,
                           __ATOMIC_RELAXED);
}
static int rawphoto_classic_session_target;
static int rawphoto_auto_stop_requested;
static int rawphoto_auto_probe_ok;
static int rawphoto_auto_publish_result;
static unsigned rawphoto_auto_idle_since;

#define RAWPHOTO_CLASS_SHTSS 0xA5
#define RAWPHOTO_STORE_LEVEL 2
#define RAWPHOTO_TIMEOUT_MS 60000u
#define RAWPHOTO_WRITER22_ADDR 0xD0058008u
#define RAWPHOTO_WRITER22_CHANGES 32
#define RAWPHOTO_WRITER22_DELTA (4548u * (0x17920u / 8))
#define RAWPHOTO_MPU_MAX_REGIONS 16

struct rawphoto_writer_sample
{
    unsigned timestamp;
    uint32_t address_word;
    int file_number;
    int valid;
};

struct rawphoto_mpu_region
{
    uint32_t base;
    uint32_t size;
    uint32_t access;
};

struct rawphoto_mpu_snapshot
{
    struct rawphoto_writer_sample terminal;
    uint32_t cpsr;
    uint32_t midr;
    uint32_t mpidr;
    uint32_t sctlr;
    uint32_t mpuir;
    unsigned count;
    struct rawphoto_mpu_region region[RAWPHOTO_MPU_MAX_REGIONS];
};

static void rawphoto_snapshot_mpu(struct rawphoto_mpu_snapshot *snapshot)
{
    asm volatile("mrs %0, cpsr" : "=r"(snapshot->cpsr));
    if ((snapshot->cpsr & 0x1f) == 0x10)
        return;

    uint32_t irq = cli();
    uint32_t selector;
    asm volatile(
        "mrc p15, 0, %0, c0, c0, 0\n"
        "mrc p15, 0, %1, c0, c0, 5\n"
        "mrc p15, 0, %2, c1, c0, 0\n"
        "mrc p15, 0, %3, c0, c0, 4\n"
        "mrc p15, 0, %4, c6, c2, 0"
        : "=r"(snapshot->midr), "=r"(snapshot->mpidr),
          "=r"(snapshot->sctlr), "=r"(snapshot->mpuir), "=r"(selector)
        :
        : "memory");

    snapshot->count = MIN((snapshot->mpuir >> 8) & 0xff, RAWPHOTO_MPU_MAX_REGIONS);
    for (unsigned i = 0; i < snapshot->count; i++)
    {
        struct rawphoto_mpu_region *region = &snapshot->region[i];
        asm volatile(
            "mcr p15, 0, %3, c6, c2, 0\n"
            "isb\n"
            "mrc p15, 0, %0, c6, c1, 0\n"
            "mrc p15, 0, %1, c6, c1, 2\n"
            "mrc p15, 0, %2, c6, c1, 4"
            : "=r"(region->base), "=r"(region->size), "=r"(region->access)
            : "r"(i)
            : "memory");
    }
    asm volatile("mcr p15, 0, %0, c6, c2, 0\n"
                 "isb" :: "r"(selector) : "memory");
    sei(irq);
}

struct rawphoto_mocom_snapshot
{
    unsigned timestamp;
    unsigned row;
    uint32_t callback;
    uint32_t context;
    uint32_t table;
    int valid;
};

static void rawphoto_snapshot_mocom(struct rawphoto_mocom_snapshot *snapshot)
{
    snapshot->timestamp = (unsigned)get_ms_clock();
    snapshot->row = *(const volatile uint8_t *)0xA1C1u;
    snapshot->table = *(const volatile uint32_t *)0x284C8u;
    if (snapshot->row == 2)
    {
        const volatile uint32_t *slot = (const volatile uint32_t *)0x3F378u;
        snapshot->callback = slot[0];
        snapshot->context = slot[1];
        snapshot->valid = 1;
    }
}

static void rawphoto_log_mocom(unsigned id, const char *stage,
                               const struct rawphoto_mocom_snapshot *snapshot)
{
    DryosDebugMsg(0, 15, "R34 %08x MOCom %s valid=%d ms=%08x row=%d",
                  id, stage, snapshot->valid, snapshot->timestamp, (int)snapshot->row);
    DryosDebugMsg(0, 15, "R34 %08x MOCom %s cb=%08x ctx=%08x table=%08x",
                  id, stage, snapshot->callback, snapshot->context, snapshot->table);
}

#define RAWPHOTO_MOCOM_ORIGINAL 0xFE48CD75u
#define RAWPHOTO_MOCOM_CLEAR 0xFE4EF889u
#define RAWPHOTO_USEC_TIMER 0xD400000Cu

enum rawphoto_ack_state
{
    RAWPHOTO_ACK_OFF,
    RAWPHOTO_ACK_ARMED,
    RAWPHOTO_ACK_WRITING,
    RAWPHOTO_ACK_READY,
};

static unsigned rawphoto_ack_state;
static struct
{
    uint32_t timer;
    uint32_t payload;
    uint32_t destination;
    uint32_t capture_valid;
    uint32_t writer_word;
    int fields_valid;
    uint32_t mpidr;
    uint32_t cpsr;
} rawphoto_ack;

static unsigned rawphoto_lossless_state;
static struct
{
    uint32_t timer;
    uint32_t job;
    uint32_t status;
    uint32_t quantity;
    uint32_t writer_word;
    uint32_t mpidr;
    uint32_t dictionary_lock;
    uint32_t descriptor;
    uint32_t rd_bay_address;
    int descriptor_result;
    uint32_t primary;
    uint32_t phase_done;
    uint32_t phase_expected;
    uint32_t stage_flags;
    uint32_t stage_busy;
    uint32_t stage_hold;
    uint32_t lossless_stage;
    uint32_t stage_ec;
    uint32_t stage_f0;
    uint32_t stage_type;
    uint32_t stage_index;
    uint32_t stage_count;
    uint32_t stage_mode;
    uint32_t extra_guard;
    uint32_t global_gate;
    uint32_t global_fallback;
} rawphoto_lossless;

static const volatile uint32_t *rawphoto_words(uint32_t address, unsigned bytes)
{
    /* Main-core RAM views observed in the port. Never normalize an address. */
    if ((address & 3u) || address < 0x4000u || address > 0x80000000u - bytes ||
        (address < 0x40000000u && address > 0x40000000u - bytes))
        return NULL;
    return (const volatile uint32_t *)(uintptr_t)address;
}

static int rawphoto_snapshot_descriptor(uint32_t handle)
{
    static const char name[] = "DEVELOP_COMPONENT";
    const volatile uint32_t *job = rawphoto_words(handle, 0x14);
    if (!job || job[0] != *(const volatile uint32_t *)0xFE852880u)
        return -1;

    const volatile uint32_t *job_data = rawphoto_words(job[1], 0x1438);
    if (!job_data)
        return -2;

    /* FE49A900 and FE49B138 derive their job base from handle[1]+0x250. */
    rawphoto_lossless.primary = job_data[0x1434 / 4];
    rawphoto_lossless.phase_done = job_data[0x1424 / 4];
    rawphoto_lossless.phase_expected = job_data[0xA40 / 4];
    const volatile uint8_t *job_bytes = (const volatile uint8_t *)job_data;
    rawphoto_lossless.stage_flags = (job_bytes[0x49B] << 16) |
                                    (job_bytes[0x4A4] << 8) | job_bytes[0x4B8];
    rawphoto_lossless.stage_busy = job_data[0x10B4 / 4];
    rawphoto_lossless.stage_hold = job_data[0x3B4 / 4];
    rawphoto_lossless.stage_ec = job_data[0x33C / 4];
    rawphoto_lossless.stage_f0 = job_data[0x340 / 4];
    rawphoto_lossless.stage_type = job[0x10 / 4];
    rawphoto_lossless.stage_index = job_data[0xA34 / 4];
    rawphoto_lossless.stage_count = job_bytes[0x28B];
    rawphoto_lossless.stage_mode = job_bytes[0x28C];
    rawphoto_lossless.extra_guard = job_bytes[0x648];
    rawphoto_lossless.global_gate = *(const volatile uint32_t *)0x506Cu;
    rawphoto_lossless.global_fallback = *(const volatile uint32_t *)0x4F28u;


    const volatile uint32_t *properties = rawphoto_words(job_data[0x1410 / 4], 12);
    if (!properties ||
        properties[0] != *(const volatile uint32_t *)0xFEB7EC28u)
        return -3;

    const volatile uint32_t *dictionary = rawphoto_words(properties[2], 24);
    if (!dictionary || dictionary[0] != *(const volatile uint32_t *)0x95ACu)
        return -4;

    rawphoto_lossless.dictionary_lock = dictionary[2];
    if (!(rawphoto_lossless.dictionary_lock & 1u))
        return -5;

    unsigned buckets = dictionary[3];
    if (!buckets || buckets > 256 ||
        !rawphoto_words(properties[2], 24 + buckets * 4))
        return -6;

    uint32_t hash = 0;
    for (unsigned i = 0; i < sizeof(name) - 1; i++)
        hash = hash * 19u + (unsigned char)name[i];

    uint32_t node_address = dictionary[6 + hash % buckets];
    for (unsigned limit = 0; node_address && limit < 16; limit++)
    {
        const volatile uint32_t *node = rawphoto_words(node_address, 8 + sizeof(name));
        if (!node)
            return -7;
        const volatile char *key = (const volatile char *)(node + 2);
        unsigned i = 0;
        while (i < sizeof(name) && key[i] == name[i])
            i++;
        if (i != sizeof(name))
        {
            node_address = node[0];
            continue;
        }

        const volatile uint32_t *property = rawphoto_words(node[1], 16);
        const volatile uint32_t *record =
            property ? rawphoto_words(property[3], 0xF8) : NULL;
        if (!record)
            return -8;
        if (record[0] != handle)
            record += 0xF0 / 4;
        if (record[0] != handle || !rawphoto_words((uintptr_t)record, 0xC4))
            return -9;
        rawphoto_lossless.lossless_stage = record[0xC0 / 4];

        const volatile uint32_t *component = rawphoto_words(record[1], 0x30);
        const volatile uint32_t *outer =
            component ? rawphoto_words(component[0x2C / 4], 0x24) : NULL;
        if (!outer || outer[0x20 / 4] != handle)
            return -10;
        const volatile uint32_t *inner = rawphoto_words(outer[0], 0x40);
        if (!inner)
            return -11;
        rawphoto_lossless.descriptor = outer[0];
        rawphoto_lossless.rd_bay_address = inner[0x3C / 4];
        return 1;
    }
    return -12;
}

#include "rawphoto_capture_plan.h"
#include "rawphoto_stats.h"
#include "rawphoto_combined.h"
#include "rawphoto_ev.h"
#include "rawphoto_ev_sequence.h"
/* Armamento e raccolta del frame tengono rawphoto_log_sem. */
static uint16_t rawphoto_r46_reference;
#define RAWPHOTO_R45_TEST_REFERENCE 442u
#define RAWPHOTO_BAYER_PITCH 12068u
#define RAWPHOTO_BAYER_ROW_BYTES 14u
#define RAWPHOTO_BAYER_ROWS 2u

static const uint16_t rawphoto_region_xy[][2] = {{144, 52}, {2600, 1300}, {6000, 4100}};
static uint8_t rawphoto_bayer[COUNT(rawphoto_region_xy)][RAWPHOTO_BAYER_ROWS][RAWPHOTO_BAYER_ROW_BYTES];
static int rawphoto_bayer_result;
static struct rawphoto_mpu_snapshot rawphoto_bayer_mpu;

#define RAWPHOTO_GRID_COLS 32u
#define RAWPHOTO_GRID_ROWS 24u
#define RAWPHOTO_GRID_BUDGET_US 3000u

static uint16_t rawphoto_grid[RAWPHOTO_GRID_ROWS][RAWPHOTO_GRID_COLS][RAWPHOTO_BAYER_ROW_BYTES / 2u];
static uint16_t rawphoto_black_grid[RAWPHOTO_GRID_ROWS][RAWPHOTO_BAYER_ROW_BYTES / 2u];
static struct
{
    uint16_t x;
    uint16_t y;
} rawphoto_grid_positions[RAWPHOTO_GRID_ROWS][RAWPHOTO_GRID_COLS];

static uint32_t rawphoto_grid_offsets[RAWPHOTO_GRID_ROWS][RAWPHOTO_GRID_COLS];
static uint32_t rawphoto_black_offsets[RAWPHOTO_GRID_ROWS];
static uint32_t rawphoto_region_offsets[COUNT(rawphoto_region_xy)][RAWPHOTO_BAYER_ROWS];
static int rawphoto_plan_valid;

static void rawphoto_init_grid_positions(void)
{
    rawphoto_plan_valid = 0;
    for (unsigned row = 0; row < RAWPHOTO_GRID_ROWS; row++)
        for (unsigned col = 0; col < RAWPHOTO_GRID_COLS; col++)
        {
            uint32_t jitter = (row * RAWPHOTO_GRID_COLS + col + 1u) * 0x9E3779B1u;
            jitter = (jitter ^ (jitter >> 16)) * 0x85EBCA6Bu;
            jitter = (jitter ^ (jitter >> 13)) * 0xC2B2AE35u;
            jitter ^= jitter >> 16;

            unsigned left = col * 843u / RAWPHOTO_GRID_COLS;
            unsigned right = (col + 1u) * 843u / RAWPHOTO_GRID_COLS;
            unsigned top = row * 4502u / RAWPHOTO_GRID_ROWS;
            unsigned bottom = (row + 1u) * 4502u / RAWPHOTO_GRID_ROWS;
            rawphoto_grid_positions[row][col].x =
                136u + 8u * (left + (jitter & 0xFFFFu) % (right - left));
            rawphoto_grid_positions[row][col].y =
                42u + top + (jitter >> 16) % (bottom - top);
        }

    for (unsigned row = 0; row < RAWPHOTO_GRID_ROWS; row++)
    {
        for (unsigned col = 0; col < RAWPHOTO_GRID_COLS; col++)
        {
            if (!rp_plan_offset(
                    rawphoto_grid_positions[row][col].x,
                    rawphoto_grid_positions[row][col].y,
                    &rawphoto_grid_offsets[row][col]))
                return;
        }

        if (!rp_plan_offset(
                32u, 100u + row * 184u,
                &rawphoto_black_offsets[row]))
            return;
    }

    for (unsigned i = 0; i < COUNT(rawphoto_region_xy); i++)
        for (unsigned row = 0; row < RAWPHOTO_BAYER_ROWS; row++)
            if (!rp_plan_offset(
                    rawphoto_region_xy[i][0],
                    rawphoto_region_xy[i][1] + row,
                    &rawphoto_region_offsets[i][row]))
                return;

    rawphoto_plan_valid = 1;
}

static unsigned rawphoto_grid_rows;
static unsigned rawphoto_black_level;
static uint32_t rawphoto_grid_start;
static uint32_t rawphoto_grid_elapsed;
static uint32_t rawphoto_photometry_start;
static uint32_t rawphoto_photometry_elapsed;
static unsigned rawphoto_green_median;
static int rawphoto_photometry_done;

static uint32_t rawphoto_usec_timer(void);

/* R41-B: S768 distributed diagnostic capture, exact R41-A host plan.
 * No allocator, FIO, photometry, or Canon pointer publication here.
 * A complete 24 x 32 grid is required for task-context CRC publication.
 */
static const uint32_t rawphoto_r41_cols[RAWPHOTO_GRID_COLS] = {
    420u, 784u, 1148u, 1526u, 1890u, 2254u, 2632u, 2996u, 3360u, 3738u, 4102u, 4466u, 4844u, 5208u, 5572u, 5950u, 6314u, 6692u, 7056u, 7420u, 7798u, 8162u, 8526u, 8904u, 9268u, 9632u, 10010u, 10374u, 10738u, 11116u, 11480u, 11844u
};
static const uint32_t rawphoto_r41_rows[RAWPHOTO_GRID_ROWS] = {
    2751504u, 2763572u, 7289072u, 7301140u, 11802504u, 11814572u, 16340072u, 16352140u, 20877640u, 20889708u, 25391072u, 25403140u, 29928640u, 29940708u, 34442072u, 34454140u, 38979640u, 38991708u, 43517208u, 43529276u, 48030640u, 48042708u, 52568208u, 52580276u
};


/* R43: substitute 32 groups, never extend the capture. */
static inline int rawphoto_r43_black_row(unsigned row)
{
    return (0x00C0C0C3u >> row) & 1u;
}

static const uint32_t
rawphoto_r43_cols[RAWPHOTO_GRID_COLS] = {
    42u, 84u, 126u, 168u, 1890u, 2254u, 2632u, 2996u, 3360u, 3738u, 4102u, 4466u, 4844u, 5208u, 5572u, 5950u, 6314u, 6692u, 7056u, 7420u, 7798u, 8162u, 8526u, 8904u, 9268u, 9632u, 10010u, 10374u, 10738u, 11116u, 11480u, 11844u
};

static void rawphoto_copy_grid(uint32_t bay)
{
    rawphoto_grid_rows = 0;
    rawphoto_grid_start = rawphoto_usec_timer();

    const uint32_t max_off =
        rawphoto_r41_rows[RAWPHOTO_GRID_ROWS - 1u] +
        rawphoto_r41_cols[RAWPHOTO_GRID_COLS - 1u];

    if ((bay & 1u) ||
        max_off > RP_AVAILABLE - RAWPHOTO_BAYER_ROW_BYTES ||
        max_off > UINT32_MAX - bay ||
        RAWPHOTO_BAYER_ROW_BYTES > UINT32_MAX - bay - max_off)
        goto done;

    const uint32_t terminal =
        (rawphoto_lossless.primary & 0x3fffffffu) +
        RAWPHOTO_WRITER22_DELTA;

    for (unsigned row = 0; row < RAWPHOTO_GRID_ROWS; row++)
    {
        const uint32_t *cols = rawphoto_r43_black_row(row)
            ? rawphoto_r43_cols : rawphoto_r41_cols;

        for (unsigned col = 0; col < RAWPHOTO_GRID_COLS; col++)
        {
            if (rawphoto_usec_timer() - rawphoto_grid_start >=
                    RAWPHOTO_GRID_BUDGET_US ||
                *(const volatile uint32_t *)RAWPHOTO_WRITER22_ADDR != terminal)
                goto fail;

            const volatile uint16_t *source =
                (const volatile uint16_t *)(uintptr_t)
                (bay + rawphoto_r41_rows[row] + cols[col]);

            for (unsigned j = 0; j < RAWPHOTO_BAYER_ROW_BYTES / 2u; j++)
                rawphoto_grid[row][col][j] = *source++;
        }

        if (*(const volatile uint32_t *)RAWPHOTO_WRITER22_ADDR != terminal)
            goto fail;

        rawphoto_grid_rows++;
    }

    goto done;

fail:
    rawphoto_grid_rows = 0;

done:
    rawphoto_grid_elapsed =
        rawphoto_usec_timer() - rawphoto_grid_start;

    /* A timer check cannot interrupt a stalled bus load. */
    if (rawphoto_grid_elapsed >= RAWPHOTO_GRID_BUDGET_US ||
        rawphoto_grid_rows != RAWPHOTO_GRID_ROWS)
        rawphoto_grid_rows = 0;
}

/* IEEE CRC32 over copied bytes only, in task context before rearm. */
static uint32_t rawphoto_r39_crc(const unsigned char *p, unsigned n)
{
    uint32_t crc = 0xffffffffu;
    for (unsigned i = 0; i < n; i++)
    {
        crc ^= p[i];
        for (unsigned bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static void rawphoto_green_values(const uint16_t *word, unsigned green[4])
{
    /* Even row, even origin, RGGB. Select samples b, d, f, h. */
    green[0] = ((word[0] & 3u) << 12) | (word[1] >> 4);
    green[1] = ((word[2] & 63u) << 8) | (word[3] >> 8);
    green[2] = ((word[4] & 1023u) << 4) | (word[5] >> 12);
    green[3] = word[6] & 0x3FFFu;
}

static void rawphoto_green_odd_row(const uint16_t *word, unsigned green[4])
{
    /* Odd row, even origin, RGGB. Select samples a, c, e, g. */
    green[0] = word[0] >> 2;
    green[1] = ((word[1] & 15u) << 10) | (word[2] >> 6);
    green[2] = ((word[3] & 255u) << 6) | (word[4] >> 10);
    green[3] = ((word[5] & 4095u) << 2) | (word[6] >> 14);
}


/* R42-B: diagnostic statistics from private S768 storage only.
 * Called in task context, under rawphoto_log_sem, before rearm.
 * Never enables the historical sidecar writer.
 */
struct rawphoto_r42_result
{
    uint16_t count;
    uint16_t minimum;
    uint16_t maximum;
    uint16_t p10;
    uint16_t p50;
    uint16_t p90;
    uint16_t p99;
    uint32_t elapsed;
    uint32_t hist_crc;
};

static struct rp42_stats rawphoto_r42_workspace;


/* Private-buffer black diagnostic, never Canon memory. */
static void rawphoto_r43_measure(
    const uint8_t *data,
    size_t bytes,
    unsigned rows,
    int valid,
    struct rawphoto_r42_result *out)
{
    memset(out, 0, sizeof(*out));

    if (!data || bytes != RP42_BYTES ||
        rows != RP42_ROWS || valid != 1)
        return;

    struct rp42_stats *s = &rawphoto_r42_workspace;
    memset(s->hist, 0, sizeof(s->hist));

    unsigned n = 0;

    for (unsigned row = 0; row < RP42_ROWS; row++)
    {
        if (!rawphoto_r43_black_row(row))
            continue;

        for (unsigned col = 0; col < 4u; col++)
        {
            uint16_t pixels[8];

            rp42_unpack(
                data + (row * RP42_COLS + col)
                       * RP42_GROUP_BYTES,
                pixels);

            for (unsigned i = 1u - (row & 1u);
                 i < 8u; i += 2u)
            {
                if (n >= 128u)
                    return;

                unsigned v = pixels[i];
                s->green[n++] = (uint16_t)v;
                s->hist[v >> 6]++;
            }
        }
    }

    if (n != 128u)
        return;

    /* Bounded insertion sort over 128 private values. */
    for (unsigned i = 1; i < n; i++)
    {
        uint16_t v = s->green[i];
        unsigned j = i;

        while (j && s->green[j-1] > v)
        {
            s->green[j] = s->green[j-1];
            j--;
        }

        s->green[j] = v;
    }

    out->minimum = s->green[0];
    out->maximum = s->green[127];
    out->p10 = s->green[12];
    out->p50 = s->green[63];
    out->p90 = s->green[115];
    out->p99 = s->green[126];

    out->hist_crc = rawphoto_r39_crc(
        (const unsigned char *)s->hist,
        sizeof(s->hist));

    out->count = (uint16_t)n;
}

static void rawphoto_measure_photometry(void)
{
    /* R39 diagnostic data is not a photometry grid. */
    return;
    if (rawphoto_photometry_done ||
        __atomic_load_n(&rawphoto_lossless_state, __ATOMIC_ACQUIRE) != RAWPHOTO_ACK_READY ||
        rawphoto_grid_rows != RAWPHOTO_GRID_ROWS)
        return;

    rawphoto_photometry_start = rawphoto_usec_timer();
    uint16_t bins[256] = {0};
    unsigned target = (RAWPHOTO_GRID_COLS * RAWPHOTO_GRID_ROWS * 4u - 1u) / 2u;
    unsigned bucket = 0;

    for (unsigned pass = 0; pass < 2; pass++)
    {
        for (unsigned row = 0; row < RAWPHOTO_GRID_ROWS; row++)
            for (unsigned col = 0; col < RAWPHOTO_GRID_COLS; col++)
            {
                unsigned green[4];
                if (rawphoto_grid_positions[row][col].y & 1u)
                    rawphoto_green_odd_row(rawphoto_grid[row][col], green);
                else
                    rawphoto_green_values(rawphoto_grid[row][col], green);
                for (unsigned i = 0; i < COUNT(green); i++)
                {
                    if (!pass)
                        bins[green[i] >> 6]++;
                    else if ((green[i] >> 6) == bucket)
                        bins[green[i] & 63u]++;
                }
            }

        unsigned index = 0;
        while (target >= bins[index])
            target -= bins[index++];
        if (!pass)
        {
            bucket = index;
            memset(bins, 0, sizeof(bins));
        }
        else
            rawphoto_green_median = bucket * 64u + index;
    }
    unsigned sum = 0;
    for (unsigned row = 0; row < RAWPHOTO_GRID_ROWS; row++)
    {
        unsigned green[4];
        rawphoto_green_values(rawphoto_black_grid[row], green);
        for (unsigned i = 0; i < COUNT(green); i++)
            sum += green[i];
    }
    rawphoto_black_level = (sum + RAWPHOTO_GRID_ROWS * 2u) / (RAWPHOTO_GRID_ROWS * 4u);
    rawphoto_photometry_elapsed = rawphoto_usec_timer() - rawphoto_photometry_start;
    rawphoto_photometry_done = 1;
}

static int rawphoto_copy_bayer(void)
{
    if (!rawphoto_plan_valid)
        return -5;
    uint32_t base = rawphoto_lossless.primary;
    uint32_t bay = rawphoto_lossless.rd_bay_address;
    if (rawphoto_lossless.descriptor_result != 1 ||
        !rawphoto_ack.fields_valid || rawphoto_ack.capture_valid != 1 ||
        base != rawphoto_ack.destination ||
        base < 0x40000000u || base > 0x80000000u - RAWPHOTO_WRITER22_DELTA ||
        bay != base + 0xBC9Eu || rawphoto_lossless.stage_type != 0x10000u)
        return -1;

    uint32_t terminal = (base & 0x3FFFFFFFu) + RAWPHOTO_WRITER22_DELTA;
    if (rawphoto_ack.writer_word != terminal || rawphoto_lossless.writer_word != terminal)
        return -2;

    /* R49: two exact observed capture profiles. */
    const int raw_jpeg_profile =
        rawphoto_lossless.stage_ec == 7 &&
        rawphoto_lossless.stage_f0 == 7 &&
        rawphoto_lossless.phase_expected == 0x10004u;

    const int raw_only_profile =
        rawphoto_lossless.stage_ec == 6 &&
        rawphoto_lossless.stage_f0 == 6 &&
        rawphoto_lossless.phase_expected == 0x10000u;

    if (rawphoto_lossless.stage_mode != 0 ||
        rawphoto_lossless.lossless_stage != 1 ||
        rawphoto_lossless.phase_done != 0 ||
        !(raw_jpeg_profile || raw_only_profile))
        return -3;

    rawphoto_snapshot_mpu(&rawphoto_bayer_mpu);
    const struct rawphoto_mpu_snapshot *mpu = &rawphoto_bayer_mpu;
    if (mpu->mpidr != 0 || !(mpu->sctlr & 1) || mpu->count != 8 ||
        mpu->region[0].base || mpu->region[0].size != 0x3F ||
        mpu->region[0].access != 0x320)
        return -4;

    /* Reject any higher-priority region intersecting the allocation. */
    for (unsigned i = 1; i < mpu->count; i++)
    {
        const struct rawphoto_mpu_region *region = &mpu->region[i];
        if (!(region->size & 1u))
            continue;
        unsigned exponent = ((region->size >> 1) & 31u) + 1u;
        if (exponent < 5 || exponent >= 32)
            return -4;
        uint32_t size = 1u << exponent;
        uint32_t start = region->base & ~(size - 1);
        if (start < base + RAWPHOTO_WRITER22_DELTA &&
            (start >= base || base - start < size))
            return -4;
    }

    for (unsigned i = 0; i < COUNT(rawphoto_region_xy); i++)
    {
        for (unsigned row = 0; row < RAWPHOTO_BAYER_ROWS; row++)
        {
            uint32_t address = bay + rawphoto_region_offsets[i][row];
            const volatile uint8_t *source = (const volatile uint8_t *)(uintptr_t)address;
            for (unsigned j = 0; j < RAWPHOTO_BAYER_ROW_BYTES; j++)
                rawphoto_bayer[i][row][j] = source[j];
        }
    }
    /* All grid x coordinates are multiples of eight and pitch is even. */
    if (!(bay & 1u))
        rawphoto_copy_grid(bay);
    return 1;
}

static uint32_t rawphoto_usec_timer(void)
{
    return *(const volatile uint32_t *)RAWPHOTO_USEC_TIMER;
}


/* R37-A: diagnostic early probe.
 * No Bayer read in the default configuration.
 * Never use this as a full-frame ownership guarantee.
 */
#ifndef RAWPHOTO_EARLY_READ_ENABLE
#define RAWPHOTO_EARLY_READ_ENABLE 1
#endif

#define RAWPHOTO_EARLY_BUDGET_US 250u

static uint8_t rawphoto_early_data[sizeof(rawphoto_bayer)];
static struct rawphoto_mpu_snapshot rawphoto_early_mpu;

static uint32_t rawphoto_early_base;
static uint32_t rawphoto_early_us;
static int rawphoto_early_rc;

static int rawphoto_probe_early(void)
{
    uint32_t base = rawphoto_ack.destination;

    if (!rawphoto_plan_valid ||
        !rawphoto_ack.fields_valid ||
        rawphoto_ack.capture_valid != 1 ||
        rawphoto_ack.mpidr != 0 ||
        (rawphoto_ack.cpsr & 0x1fu) != 0x13u ||
        base < 0x40000000u ||
        base > 0x80000000u - RAWPHOTO_WRITER22_DELTA)
        return -1;

    uint32_t terminal =
        (base & 0x3fffffffu) + RAWPHOTO_WRITER22_DELTA;

    if (rawphoto_ack.writer_word != terminal)
        return -2;

    uint32_t start = rawphoto_usec_timer();

    memset(&rawphoto_early_mpu, 0, sizeof(rawphoto_early_mpu));
    rawphoto_snapshot_mpu(&rawphoto_early_mpu);

    const struct rawphoto_mpu_snapshot *mpu =
        &rawphoto_early_mpu;

    if (mpu->mpidr != 0 || !(mpu->sctlr & 1) || mpu->count != 8 ||
        mpu->region[0].base || mpu->region[0].size != 0x3F ||
        mpu->region[0].access != 0x320)
        return -4;

    /* Reject any higher-priority region intersecting the allocation. */
    for (unsigned i = 1; i < mpu->count; i++)
    {
        const struct rawphoto_mpu_region *region = &mpu->region[i];
        if (!(region->size & 1u))
            continue;
        unsigned exponent = ((region->size >> 1) & 31u) + 1u;
        if (exponent < 5 || exponent >= 32)
            return -4;
        uint32_t size = 1u << exponent;
        uint32_t start = region->base & ~(size - 1);
        if (start < base + RAWPHOTO_WRITER22_DELTA &&
            (start >= base || base - start < size))
            return -4;
    }


    uint32_t bay = base + 0xBC9Eu;

    if (bay & 1u)
        return -3;

    rawphoto_early_base = base;

    /* Validate every span before the optional memory read. */
    for (unsigned i = 0; i < COUNT(rawphoto_region_xy); i++)
    {
        for (unsigned row = 0; row < RAWPHOTO_BAYER_ROWS; row++)
        {
            uint32_t off = rawphoto_region_offsets[i][row];

            if (off > RP_AVAILABLE - RAWPHOTO_BAYER_ROW_BYTES)
                return -5;
        }
    }

    if (rawphoto_usec_timer() - start >= RAWPHOTO_EARLY_BUDGET_US)
        return -6;

#if RAWPHOTO_EARLY_READ_ENABLE
    unsigned n = 0;

    for (unsigned i = 0; i < COUNT(rawphoto_region_xy); i++)
    {
        for (unsigned row = 0; row < RAWPHOTO_BAYER_ROWS; row++)
        {
            if (rawphoto_usec_timer() - start >= RAWPHOTO_EARLY_BUDGET_US)
                return -6;

            if (*(const volatile uint32_t *)RAWPHOTO_WRITER22_ADDR != terminal)
                return -7;

            uint32_t address =
                bay + rawphoto_region_offsets[i][row];

            const volatile uint8_t *source =
                (const volatile uint8_t *)(uintptr_t)address;

            for (unsigned j = 0; j < RAWPHOTO_BAYER_ROW_BYTES; j++)
                rawphoto_early_data[n++] = source[j];
        }
    }

    if (n != sizeof(rawphoto_early_data))
        return -8;

    if (*(const volatile uint32_t *)RAWPHOTO_WRITER22_ADDR != terminal)
        return -7;

    if (rawphoto_usec_timer() - start >= RAWPHOTO_EARLY_BUDGET_US)
        return -6;

    return 1;
#else
    /* Metadata/geometry gate only; no Bayer dereference. */
    return 2;
#endif
}

static void rawphoto_collect_early_probe(void)
{
    rawphoto_early_base = 0;
    rawphoto_early_rc = 0;
    rawphoto_early_us = 0;

    uint32_t start = rawphoto_usec_timer();

    rawphoto_early_rc = rawphoto_probe_early();
    rawphoto_early_us = rawphoto_usec_timer() - start;
}

static int rawphoto_compare_early_late(void)
{
    if (rawphoto_early_rc != 1 ||
        rawphoto_bayer_result != 1 ||
        rawphoto_early_base != rawphoto_lossless.primary ||
        rawphoto_lossless.rd_bay_address != rawphoto_early_base + 0xBC9Eu)
        return -1;

    const uint8_t *late = (const uint8_t *)rawphoto_bayer;
    int equal_groups = 0;

    for (unsigned off = 0;
         off < sizeof(rawphoto_early_data);
         off += RAWPHOTO_BAYER_ROW_BYTES)
    {
        int equal = 1;

        for (unsigned j = 0; j < RAWPHOTO_BAYER_ROW_BYTES; j++)
        {
            if (rawphoto_early_data[off+j] != late[off+j])
                equal = 0;
        }

        equal_groups += equal;
    }

    return equal_groups;
}

static void rawphoto_mocom_wrapper(uint32_t context, uint32_t message, uint32_t payload)
{
    if (message == 6u && payload && context && !(context & 3u) &&
        __atomic_load_n(&rawphoto_ack_state, __ATOMIC_ACQUIRE) == RAWPHOTO_ACK_ARMED &&
        context == *(const volatile uint32_t *)0x284C8u &&
        *(const volatile uint32_t *)(uintptr_t)context == RAWPHOTO_MOCOM_CLEAR &&
        payload == *(const volatile uint32_t *)0xA044u)
    {
        unsigned expected = RAWPHOTO_ACK_ARMED;
        if (__atomic_compare_exchange_n(&rawphoto_ack_state, &expected,
                                        RAWPHOTO_ACK_WRITING, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        {
            rawphoto_ack.timer = rawphoto_usec_timer();
            rawphoto_ack.payload = payload;
            rawphoto_ack.writer_word = *(const volatile uint32_t *)RAWPHOTO_WRITER22_ADDR;
            rawphoto_ack.destination = 0;
            rawphoto_ack.capture_valid = 0;
            /* This is the still-live object passed back to the main CAPC
             * waiter, which reads +0xC8 after this callback signals it. */
            rawphoto_ack.fields_valid = !(payload & 3u) &&
                payload >= 0x40000000u && payload <= 0x80000000u - 0xCCu;
            if (rawphoto_ack.fields_valid)
            {
                const volatile uint32_t *object = (const volatile uint32_t *)(uintptr_t)payload;
                rawphoto_ack.destination = object[0x98 / 4];
                rawphoto_ack.capture_valid = object[0xC8 / 4];
            }
            asm volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(rawphoto_ack.mpidr));
            asm volatile("mrs %0, cpsr" : "=r"(rawphoto_ack.cpsr));
            rawphoto_collect_early_probe();
            __atomic_store_n(&rawphoto_ack_state, RAWPHOTO_ACK_READY, __ATOMIC_RELEASE);
        }
    }

    if (message == 0x307u && context && !(context & 3u) &&
        payload >= 0x4000u && payload <= 0x80000000u - 12u && !(payload & 3u) &&
        __atomic_load_n(&rawphoto_ack_state, __ATOMIC_ACQUIRE) == RAWPHOTO_ACK_READY &&
        __atomic_load_n(&rawphoto_lossless_state, __ATOMIC_ACQUIRE) == RAWPHOTO_ACK_ARMED &&
        context == *(const volatile uint32_t *)0x284C8u &&
        ((const volatile uint32_t *)(uintptr_t)context)[3] == 0xFE55E529u &&
        *(const volatile uint32_t *)0xA054u == 0xFE4EC875u)
    {
        unsigned expected = RAWPHOTO_ACK_ARMED;
        if (__atomic_compare_exchange_n(&rawphoto_lossless_state, &expected,
                                        RAWPHOTO_ACK_WRITING, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        {
            const volatile uint32_t *words = (const volatile uint32_t *)(uintptr_t)payload;
            rawphoto_lossless.timer = rawphoto_usec_timer();
            rawphoto_lossless.quantity = words[0];
            rawphoto_lossless.status = words[1];
            rawphoto_lossless.job = words[2];
            rawphoto_lossless.writer_word = *(const volatile uint32_t *)RAWPHOTO_WRITER22_ADDR;
            asm volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(rawphoto_lossless.mpidr));
            rawphoto_lossless.dictionary_lock = 0;
            rawphoto_lossless.descriptor = 0;
            rawphoto_lossless.rd_bay_address = 0;
            rawphoto_lossless.descriptor_result = 0;
            rawphoto_lossless.primary = 0;
            rawphoto_lossless.phase_done = 0;
            rawphoto_lossless.phase_expected = 0;
            rawphoto_lossless.stage_flags = 0;
            rawphoto_lossless.stage_busy = 0;
            rawphoto_lossless.stage_hold = 0;
            rawphoto_lossless.lossless_stage = UINT32_MAX;
            rawphoto_lossless.stage_ec = 0;
            rawphoto_lossless.stage_f0 = 0;
            rawphoto_lossless.stage_type = 0;
            rawphoto_lossless.stage_index = 0;
            rawphoto_lossless.stage_count = 0;
            rawphoto_lossless.stage_mode = 0;
            rawphoto_lossless.extra_guard = 0;
            rawphoto_lossless.global_gate = 0;
            rawphoto_lossless.global_fallback = 0;
            if (rawphoto_lossless.mpidr == 0 && rawphoto_lossless.status == 0 &&
                rawphoto_lossless.quantity && rawphoto_lossless.quantity != UINT32_MAX)
                rawphoto_lossless.descriptor_result =
                    rawphoto_snapshot_descriptor(rawphoto_lossless.job);
            rawphoto_bayer_result = rawphoto_copy_bayer();
            __atomic_store_n(&rawphoto_lossless_state, RAWPHOTO_ACK_READY, __ATOMIC_RELEASE);
        }
    }

    void (*original)(uint32_t, uint32_t, uint32_t) =
        (void *)RAWPHOTO_MOCOM_ORIGINAL;
    original(context, message, payload);
}

static int rawphoto_install_mocom(void)
{
    uint32_t mpidr;
    asm volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(mpidr));
    if (mpidr != 0)
        return 0;

    uint32_t irq = cli();
    volatile uint32_t *slot = (volatile uint32_t *)0x3F378u;
    uint32_t context = *(const volatile uint32_t *)0x284C8u;
    uintptr_t wrapper = (uintptr_t)rawphoto_mocom_wrapper;
    uint32_t installed = slot[0];
    int valid = *(const volatile uint8_t *)0xA1C1u == 2 &&
                context && !(context & 3) && slot[1] == context &&
                (installed == RAWPHOTO_MOCOM_ORIGINAL || installed == wrapper);
    if (valid && installed == RAWPHOTO_MOCOM_ORIGINAL)
    {
        slot[0] = wrapper;
        asm volatile("dsb sy" ::: "memory");
        valid = slot[0] == wrapper;
    }
    sei(irq);
    return valid;
}

static void rawphoto_disarm_ack(void)
{
    unsigned expected = RAWPHOTO_ACK_ARMED;
    __atomic_compare_exchange_n(&rawphoto_ack_state, &expected, RAWPHOTO_ACK_OFF,
                                0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
    expected = RAWPHOTO_ACK_ARMED;
    __atomic_compare_exchange_n(&rawphoto_lossless_state, &expected, RAWPHOTO_ACK_OFF,
                                0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}

static struct semaphore *rawphoto_log_sem;
static struct
{
    uintptr_t logger;
    unsigned id;
    struct card_info *card;
    int file_before;
    int original;
    int armed;
    int arm_rc;
    int r40_original00;
    int r40_armed00;
    int r40_arm_rc00;
    struct rawphoto_writer_sample idle;
    struct rawphoto_writer_sample review;
    struct rawphoto_writer_sample changes[RAWPHOTO_WRITER22_CHANGES];
    unsigned change_count;
    unsigned dropped_changes;
    uint32_t last_word;
    struct rawphoto_mpu_snapshot mpu;
    uint32_t terminal_timer;
    struct rawphoto_mocom_snapshot mocom_idle;
    struct rawphoto_mocom_snapshot mocom_review;
} rawphoto_log;

/* FW 1.3.3 publishes a 0x324-byte DryOS allocation at 0x5414. */
static uintptr_t rawphoto_logger(void)
{
    return *(volatile uint32_t *)0x5414;
}

static int rawphoto_store_level_at(uintptr_t state, unsigned offset)
{
    if (offset != 0x213u && offset != 0x24u)
        return -1;
    if (state < 0x4000 || state > 0x40000000 - 0x324 || (state & 3) ||
        state != rawphoto_logger())
        return -1;

    const volatile uint32_t *header = (const volatile uint32_t *)state;
    if (header[0] != *(volatile uint32_t *)0x2C04 || !header[3])
        return -1;

    int level = *(const volatile uint8_t *)(state + offset);
    return state == rawphoto_logger() && level <= 15 ? level : -1;
}

static int rawphoto_store_level(uintptr_t state)
{
    return rawphoto_store_level_at(state, 0x213u);
}

static int rawphoto_r40_level00(uintptr_t state)
{
    return rawphoto_store_level_at(state, 0x24u);
}

/* Serialized by rawphoto_log_sem. Keep the original value on failure
 * so Cancel can retry on the same logger instance. */
static int rawphoto_restore(const char *reason, int file_after)
{
    rawphoto_disarm_ack();
    int before = rawphoto_store_level(rawphoto_log.logger);
    int restore_rc = 0;

    if (before >= 0 && before != rawphoto_log.original)
        restore_rc = call("dmstore", RAWPHOTO_CLASS_SHTSS, rawphoto_log.original);

    int restored = rawphoto_store_level(rawphoto_log.logger);
    int before00 = rawphoto_r40_level00(rawphoto_log.logger);
    int restore_rc00 = 0;
    if (before00 >= 0 && before00 != rawphoto_log.r40_original00)
        restore_rc00 = call("dmstore", 0, rawphoto_log.r40_original00);
    int restored00 = rawphoto_r40_level00(rawphoto_log.logger);
    DryosDebugMsg(0, 15, "R40 %08x %s C00 orig=%d arm=%d pre=%d restored=%d",
                  rawphoto_log.id, reason, rawphoto_log.r40_original00,
                  rawphoto_log.r40_armed00, before00, restored00);
    DryosDebugMsg(0, 15, "R40 %08x C00 arm_rc=%d restore_rc=%d",
                  rawphoto_log.id, rawphoto_log.r40_arm_rc00, restore_rc00);
    DryosDebugMsg(0, 15, "R34 %08x %s A5 orig=%d arm=%d pre=%d restored=%d",
                  rawphoto_log.id, reason, rawphoto_log.original,
                  rawphoto_log.armed, before, restored);
    DryosDebugMsg(0, 15, "R34 %08x dmstore arm_rc=%d restore_rc=%d files=%d/%d",
                  rawphoto_log.id, rawphoto_log.arm_rc, restore_rc,
                  rawphoto_log.file_before, file_after);

    if (restored != rawphoto_log.original || restored00 != rawphoto_log.r40_original00)
    {
        NotifyBox(8000, "R40 %08x restore failed A5=%d C00=%d", rawphoto_log.id,
                  restored, restored00);
        return 0;
    }

    rawphoto_log.logger = 0;
    __atomic_store_n(&rawphoto_classic_ui_on, 0,
                     __ATOMIC_RELEASE);
    return 1;
}

static int rawphoto_lock(void)
{
    return rawphoto_log_sem && take_semaphore(rawphoto_log_sem, 0) == 0;
}

#define RAWPHOTO_SEQUENCE_SHOTS 10u

#include "rawphoto_adaptive.h"
#include "rawphoto_adaptive_storage.h"
#include "rawphoto_low_signal.h"

/* Adaptive storage belongs to the arm task only. */
static void *rawphoto_adaptive_allocate(size_t bytes)
{
    return ml_alloc_persistent_am(bytes, __FILE__, __LINE__);
}

static void rawphoto_adaptive_release(void *ptr)
{
    free(ptr);
}
static uint32_t rawphoto_adaptive_expected_bytes;

static struct rawphoto_sequence_record
{
    int file;
    int bayer_result;
    unsigned rows;
    int photometry_done;
    unsigned median;
    uint32_t ack_timer;
    int early_rc;
    int early_equal_groups;
    uint32_t early_us;
    uint32_t early_base;
    uint32_t copy_start;
    uint32_t copy_elapsed;
    uint32_t r39_crc;
    struct rawphoto_r42_result r42;
    struct rp44_result r44;
    uint32_t r44_elapsed;
    uint32_t r44_valid;
    int32_t r45_q16;
    uint32_t r45_elapsed;
    uint32_t r45_valid;
    int32_t r46_q16;
    uint16_t r46_ref;
    uint16_t r46_valid;
    char r47_cr2[40];
    uint8_t r47f_eligible;
    uint32_t worker_start;
    uint32_t worker_elapsed;
    uint32_t job;
    uint32_t status;
    uint32_t quantity;
    uint32_t sidecar_at;
    uint32_t sidecar_elapsed;
    int sidecar_result;
    unsigned sidecar_bytes;
    unsigned black_level;
    int ev_x100000;
    int via_export;
    uint32_t queued_at;
    uint32_t check_us;
    uint32_t create_us;
    uint32_t write_us;
    uint32_t close_us;
    uint8_t bayer[sizeof(rawphoto_bayer)];
} rawphoto_sequence[RAWPHOTO_SEQUENCE_SHOTS];
static unsigned rawphoto_sequence_count;
static int rawphoto_sequence_last_file;
static struct semaphore *rawphoto_writer_sem;
static int rawphoto_writer_started;
static unsigned rawphoto_writer_published;
static unsigned rawphoto_writer_done;
static unsigned rawphoto_writer_peak;
static uint32_t rawphoto_writer_hold_start;
static uint32_t rawphoto_writer_hold_end;

static void rawphoto_arm_next_frame(void)
{
    rawphoto_grid_rows = 0;
    rawphoto_grid_start = 0;
    rawphoto_grid_elapsed = 0;
    rawphoto_photometry_start = 0;
    rawphoto_photometry_elapsed = 0;
    rawphoto_green_median = 0;
    rawphoto_black_level = 0;
    rawphoto_photometry_done = 0;
    rawphoto_bayer_result = 0;
    __atomic_store_n(&rawphoto_lossless_state, RAWPHOTO_ACK_ARMED, __ATOMIC_RELEASE);
    __atomic_store_n(&rawphoto_ack_state, RAWPHOTO_ACK_ARMED, __ATOMIC_RELEASE);
}

/* Export a diagnostic exposure correction, isolated from production sidecars. */
static int rawphoto_r47_arm_folder;
static int rawphoto_r47f_baseline_ok;
static unsigned rawphoto_r47f_existing;
static char rawphoto_r47f_dcim[24];
static struct
{
    unsigned count;
    char name[13];
} rawphoto_r47f_index[RAWPHOTO_SEQUENCE_SHOTS];

static int rawphoto_r47f_slot(const char *name)
{
    for (unsigned i = 0; i < 12; i++)
    {
        char c = name[i];
        if (!c || c == '/' || c == '\\' || c == ':')
            return -1;
    }
    if (name[12] || strcasecmp(name + 8, ".CR2"))
        return -1;

    int number = 0;
    for (unsigned i = 4; i < 8; i++)
    {
        if (name[i] < '0' || name[i] > '9')
            return -1;
        number = number * 10 + name[i] - '0';
    }
    int slot = number - rawphoto_log.file_before - 1;
    return slot >= 0 && slot < (int)RAWPHOTO_SEQUENCE_SHOTS ? slot : -1;
}

/* Called only by the manual arm/export tasks. */
static int rawphoto_r47f_index_dcim(void)
{
    memset(rawphoto_r47f_index, 0, sizeof(rawphoto_r47f_index));
    struct fio_file file;
    struct fio_dirent *dir = FIO_FindFirstEx(rawphoto_r47f_dcim, &file);
    if (!dir || IS_ERROR(dir))
        return 0;

    uint32_t started = rawphoto_usec_timer();
    unsigned entries = 0;
    do
    {
        if (++entries > 20000u || rawphoto_usec_timer() - started > 2000000u)
        {
            FIO_FindClose(dir);
            return 0;
        }
        int slot = (file.mode & 0x10u) ? -1 : rawphoto_r47f_slot(file.name);
        if (slot >= 0 && ++rawphoto_r47f_index[slot].count == 1)
            memcpy(rawphoto_r47f_index[slot].name, file.name, 13);
    } while (FIO_FindNextEx(dir, &file) == 0);
    FIO_FindClose(dir);
    return 1;
}

static int rawphoto_r47f_index_stable(int expected_file)
{
    const volatile struct card_info *card = rawphoto_log.card;
    return card && get_shooting_card() == rawphoto_log.card &&
           card->file_number == expected_file &&
           card->folder_number == rawphoto_r47_arm_folder &&
           rawphoto_r47f_index_dcim() &&
           get_shooting_card() == rawphoto_log.card &&
           card->file_number == expected_file &&
           card->folder_number == rawphoto_r47_arm_folder;
}

static void rawphoto_r47f_snapshot(unsigned id)
{
    int size = snprintf(rawphoto_r47f_dcim, sizeof(rawphoto_r47f_dcim),
                        "%s", get_dcim_dir());
    rawphoto_r47f_existing = 0;
    rawphoto_r47f_baseline_ok = size > 0 && size < (int)sizeof(rawphoto_r47f_dcim) &&
        rawphoto_r47_arm_folder >= 100 && rawphoto_r47_arm_folder <= 999 &&
        rawphoto_r47f_index_stable(rawphoto_log.file_before);
    if (rawphoto_r47f_baseline_ok)
        for (unsigned i = 0; i < RAWPHOTO_SEQUENCE_SHOTS; i++)
            if (rawphoto_r47f_index[i].count)
                rawphoto_r47f_existing |= 1u << i;
    DryosDebugMsg(0, 15, "R47F %08x BASE ok=%d existing=%08x dir=%s",
                  id, rawphoto_r47f_baseline_ok, rawphoto_r47f_existing, rawphoto_r47f_dcim);
}

static void rawphoto_r47f_resolve(struct rawphoto_sequence_record *record, unsigned id)
{
    int slot = record->file - rawphoto_log.file_before - 1;
    if (!record->r47f_eligible || slot < 0 || slot >= (int)RAWPHOTO_SEQUENCE_SHOTS)
        return;

    int existed = (rawphoto_r47f_existing >> slot) & 1u;
    unsigned matches = rawphoto_r47f_index[slot].count;
    DryosDebugMsg(0, 15, "R47F %08x MATCH file=%d old=%d count=%d",
                  id, record->file, existed, (int)matches);
    if (existed || matches != 1u)
        return;

    int size = snprintf(record->r47_cr2, sizeof(record->r47_cr2),
                        "%s/%s", rawphoto_r47f_dcim, rawphoto_r47f_index[slot].name);
    if (size <= 0 || size >= (int)sizeof(record->r47_cr2))
        record->r47_cr2[0] = 0;
}

static int rawphoto_auto_identity(int file)
{
    const volatile struct card_info *card = rawphoto_log.card;
    return card &&
           get_shooting_card() == rawphoto_log.card &&
           card->folder_number == rawphoto_r47_arm_folder &&
           card->file_number == file &&
           !lens_info.job_state;
}

/* Deferred export checks the last captured identity and each CR2 size. */
static int rawphoto_adaptive_identity(
    const char *path, uint32_t expected)
{
    uint32_t bytes = 0;

    return !lv && !ml_shutdown_requested &&
        rawphoto_auto_identity(rawphoto_sequence_last_file) &&
        expected &&
        !FIO_GetFileSize(path, &bytes) &&
        bytes == expected &&
        rawphoto_auto_identity(rawphoto_sequence_last_file);
}

/* Use the native 5D4 operation. FIO_RenameFile can fall back to copy/delete. */
extern int _FIO_RenameFile(const char *src, const char *dst);

static int rawphoto_r48_matches(const char *path, uint32_t expected)
{
    uint32_t size = 0;
    if (FIO_GetFileSize(path, &size) || size != sizeof(expected))
        return 0;

    FILE *file = FIO_OpenFile(path, O_RDONLY);
    if (!file)
        return 0;
    uint32_t actual = 0;
    int count = FIO_ReadFile(file, &actual, sizeof(actual));
    FIO_CloseFile(file);
    return count == (int)sizeof(actual) && actual == expected;
}

static int rawphoto_r48_write_probe(const char *path, uint32_t marker)
{
    FILE *file = FIO_CreateFile(path);
    if (!file)
        return 0;
    int count = FIO_WriteFile(file, &marker, sizeof(marker));
    FIO_CloseFile(file);
    return count == (int)sizeof(marker) && rawphoto_r48_matches(path, marker);
}

/* Check collision and successful cross-directory rename on the shooting card. */
static int rawphoto_r48_probe(unsigned id)
{
    char src[48], dst[48];
    unsigned suffix = id & 0x0FFFFFFFu;
    int s = snprintf(src, sizeof(src), "%s:/ML/LOGS/P%07X.TMP",
                     rawphoto_log.card->drive_letter, suffix);
    int d = snprintf(dst, sizeof(dst), "%s/P%07X.TMP", rawphoto_r47f_dcim, suffix);
    int result = -1, collision = 0, moved = -1;
    const uint32_t source_marker = 0x53383452u, target_marker = 0x44383452u;

    if (s <= 0 || s >= (int)sizeof(src) || d <= 0 || d >= (int)sizeof(dst) ||
        get_shooting_card() != rawphoto_log.card || is_file(src) || is_file(dst))
        goto report;

    result = -2;
    if (!rawphoto_r48_write_probe(src, source_marker) ||
        !rawphoto_r48_write_probe(dst, target_marker))
        goto cleanup;

    result = -3;
    collision = _FIO_RenameFile(src, dst);
    if (!collision || !rawphoto_r48_matches(src, source_marker) ||
        !rawphoto_r48_matches(dst, target_marker))
        goto cleanup;

    result = -4;
    if (FIO_RemoveFile(dst))
        goto cleanup;

    result = -5;
    moved = _FIO_RenameFile(src, dst);
    if (!moved && !is_file(src) && rawphoto_r48_matches(dst, source_marker))
        result = 1;

cleanup:
    if (is_file(src) && FIO_RemoveFile(src))
        result = -6;
    if (is_file(dst) && FIO_RemoveFile(dst))
        result = -6;
report:
    DryosDebugMsg(0, 15, "R48A %08x PROBE rc=%d collision=%d move=%d",
                  id, result, collision, moved);
    return result == 1;
}

static void rawphoto_r48_publish(const struct rawphoto_sequence_record *record,
                                 unsigned id, const char *staged, uint32_t size)
{
    char dst[sizeof(record->r47_cr2)];
    size_t len = strlen(record->r47_cr2);
    if (len < 4 || len >= sizeof(dst) || get_shooting_card() != rawphoto_log.card)
        return;

    if (rawphoto_classic_session == 2 &&
        !rawphoto_auto_identity(record->file))
        return;

    if (rawphoto_classic_session == 3 &&
        !rawphoto_adaptive_identity(record->r47_cr2,
                                    rawphoto_adaptive_expected_bytes))
        return;

    memcpy(dst, record->r47_cr2, len - 4);
    memcpy(dst + len - 4, ".XMP", 5);
    int result = 2;  /* preexisting destination preserved */
    if (!is_file(dst))
    {
        int rc = _FIO_RenameFile(staged, dst);
        uint32_t written = 0;
        result = rc ? -1 : -2;
        if (!rc && !is_file(staged) && !FIO_GetFileSize(dst, &written) && written == size)
            result = 1;
    }
    if (rawphoto_classic_session >= 2)
        rawphoto_auto_publish_result = result;
    DryosDebugMsg(0, 15, "R48A %08x PUBLISH file=%d rc=%d %s",
                  id, record->file, result, dst);
}

/* Runs during manual export, with staging retained if publication is skipped. */
static void rawphoto_r47_stage_xmp(struct rawphoto_sequence_record *record,
                                  unsigned id, int publish)
{
    static const char format[] =
        "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\" x:xmptk=\"Magic Lantern\">\n"
        "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">\n"
        "<rdf:Description rdf:about=\"\" "
        "xmlns:crs=\"http://ns.adobe.com/camera-raw-settings/1.0/\" "
        "xmlns:bench=\"https://magiclantern.fm/ns/rawphoto/1.0/\" "
        "crs:ProcessVersion=\"6.7\" crs:Exposure2012=\"%s%d.%05d\" "
        "bench:Session=\"%08x\" bench:FileNumber=\"%d\" bench:GreenP50=\"%d\"/>\n"
        "</rdf:RDF>\n</x:xmpmeta>\n";
    if (!record->r46_valid || !record->r47_cr2[0] ||
        get_shooting_card() != rawphoto_log.card)
    {
        record->sidecar_result = -6;
        return;
    }
    uint32_t raw_bytes = 0;
    int rc = FIO_GetFileSize(record->r47_cr2, &raw_bytes);
    DryosDebugMsg(0, 15, "R47D %08x PATH file=%d %s",
                  id, record->file, record->r47_cr2);
    DryosDebugMsg(0, 15, "R47D %08x CR2 file=%d rc=%d bytes=%d",
                  id, record->file, rc, (int)raw_bytes);
    if (rc || !raw_bytes || get_shooting_card() != rawphoto_log.card)
    {
        record->sidecar_result = -7;
        return;
    }

    char path[80];
    char xml[512];
    snprintf(path, sizeof(path), "%s:/ML/LOGS/R%03X%04d.XMP",
             rawphoto_log.card->drive_letter, rawphoto_log.id & 0xFFFu, record->file);
    int64_t q16 = record->r46_q16;

    if (rawphoto_classic_session &&
        rawphoto_classic_session != 3)
    {
        const int black = (int)record->r44.black;
        const int net = (int)record->r44.corrected[1];

        if (!record->r44_valid ||
            black <= 0 || black >= 15000 || net <= 0)
        {
            record->sidecar_result = -8;
            return;
        }

        const int range = 15000 - black;
        const int signal = COERCE(net, 1, range);

        const float ev =
            (float)rawphoto_classic_session_target
            + log2f((float)range)
            - log2f((float)signal);

        const float scaled = ev * 65536.0f;

        q16 = (int32_t)(scaled >= 0.0f
                      ? scaled + 0.5f
                      : scaled - 0.5f);

        DryosDebugMsg(0, 15,
            "CL01 %08x EV file=%d target=%d black=%d net=%d q16=%d",
            id, record->file,
            rawphoto_classic_session_target,
            black, net, (int)q16);
    }
    uint64_t magnitude_q16 = q16 < 0 ? -q16 : q16;
    int magnitude = (int)((magnitude_q16 * 100000u + 32768u) >> 16);
    record->ev_x100000 = q16 < 0 ? -magnitude : magnitude;
    int size = snprintf(xml, sizeof(xml), format, q16 < 0 ? "-" : "+",
                        magnitude / 100000, magnitude % 100000, id,
                        record->file, (int)record->r44.corrected[1]);
    if (size <= 0 || size >= (int)sizeof(xml))
    {
        record->sidecar_result = -1;
        return;
    }

    record->sidecar_at = rawphoto_usec_timer();
    if (is_file(path))
    {
        record->sidecar_result = -2;
        return;
    }

    uint32_t phase = rawphoto_usec_timer();
    record->check_us = phase - record->sidecar_at;
    FILE *out = FIO_CreateFile(path);
    uint32_t opened_at = rawphoto_usec_timer();
    record->create_us = opened_at - phase;
    if (!out)
    {
        record->sidecar_elapsed = rawphoto_usec_timer() - record->sidecar_at;
        record->sidecar_result = -3;
        return;
    }
    int written = FIO_WriteFile(out, xml, size);
    uint32_t written_at = rawphoto_usec_timer();
    FIO_CloseFile(out);
    uint32_t closed_at = rawphoto_usec_timer();
    record->write_us = written_at - opened_at;
    record->close_us = closed_at - written_at;
    record->sidecar_elapsed = closed_at - record->sidecar_at;
    uint32_t file_size = 0;
    if (written != size)
        record->sidecar_result = -4;
    else if (FIO_GetFileSize(path, &file_size) || file_size != (unsigned)size)
        record->sidecar_result = -5;
    if (record->sidecar_result < 0)
    {
        if (get_shooting_card() == rawphoto_log.card)
            DryosDebugMsg(0, 15, "R47 %08x XMP cleanup=%d path=%s",
                          id, FIO_RemoveFile(path), path);
        return;
    }
    record->sidecar_result = 1;
    record->sidecar_bytes = file_size;
    DryosDebugMsg(0, 15, "R47 %08x XMP file=%d ev100k=%d path=%s",
                  id, record->file, record->ev_x100000, path);
    if (publish)
        rawphoto_r48_publish(record, id, path, file_size);
}

static void rawphoto_sidecar_task(void *unused)
{
    (void)unused;
    for (;;)
    {
        if (take_semaphore(rawphoto_writer_sem, 0) != 0)
            continue;
        for (;;)
        {
            unsigned done = __atomic_load_n(&rawphoto_writer_done, __ATOMIC_ACQUIRE);
            unsigned count = __atomic_load_n(&rawphoto_writer_published, __ATOMIC_ACQUIRE);
            if (done >= count)
                break;

            if (done == 0)
            {
                /* Exercise backlog across one 2 s shot interval, outside FIO. */
                rawphoto_writer_hold_start = rawphoto_usec_timer();
                msleep(2700);
                rawphoto_writer_hold_end = rawphoto_usec_timer();
            }
            __atomic_store_n(&rawphoto_writer_done, done + 1, __ATOMIC_RELEASE);
        }
    }
}

static int rawphoto_prepare_writer(void)
{
    if (!rawphoto_writer_sem)
        rawphoto_writer_sem = create_named_semaphore("r34_xmp", SEM_CREATE_LOCKED);
    if (!rawphoto_writer_sem)
        return 0;
    if (!rawphoto_writer_started)
    {
        uint32_t task = task_create("r34_sidecar", 0x1B, 0x2000,
                                    rawphoto_sidecar_task, NULL);
        if (!task || task == UINT32_MAX || (task & 1u))
            return 0;
        rawphoto_writer_started = 1;
    }
    return __atomic_load_n(&rawphoto_writer_done, __ATOMIC_ACQUIRE) ==
           __atomic_load_n(&rawphoto_writer_published, __ATOMIC_ACQUIRE);
}

/* Runs only in a task holding rawphoto_log_sem. */
static void rawphoto_collect_frame(int file_number, int rearm)
{
    if (rawphoto_sequence_count >= RAWPHOTO_SEQUENCE_SHOTS ||
        __atomic_load_n(&rawphoto_lossless_state, __ATOMIC_ACQUIRE) != RAWPHOTO_ACK_READY)
        return;

    rawphoto_measure_photometry();
    if (file_number == rawphoto_sequence_last_file)
        return;

    struct rawphoto_sequence_record *record = &rawphoto_sequence[rawphoto_sequence_count++];
    memset(record, 0, sizeof(*record));
    record->file = file_number;
    const volatile struct card_info *card = rawphoto_log.card;
    record->r47f_eligible = card && get_shooting_card() == rawphoto_log.card &&
        card->folder_number == rawphoto_r47_arm_folder && card->file_number == file_number &&
        file_number == rawphoto_sequence_last_file + 1;
    record->bayer_result = rawphoto_bayer_result;
    record->rows = rawphoto_grid_rows;
    if (record->bayer_result == 1 && record->rows == RAWPHOTO_GRID_ROWS)
    {
        record->r39_crc = rawphoto_r39_crc((const unsigned char *)&rawphoto_grid,
                                         sizeof(rawphoto_grid));

        uint32_t r42_start = rawphoto_usec_timer();

        rawphoto_r43_measure(
            (const uint8_t *)&rawphoto_grid,
            sizeof(rawphoto_grid),
            record->rows,
            record->bayer_result,
            &record->r42);

        if (record->r42.count == 128u)
            record->r42.elapsed =
                rawphoto_usec_timer() - r42_start;

        /* R43 has saved its histogram CRC. Reuse its private workspace. */
        if (record->r42.count == 128u)
        {
            uint32_t start = rawphoto_usec_timer();
            record->r44_valid = rp44_measure(
                (const uint8_t *)&rawphoto_grid, sizeof(rawphoto_grid),
                record->rows, record->bayer_result,
                &rawphoto_r42_workspace, &record->r44);
            record->r44_elapsed = rawphoto_usec_timer() - start;
            if (record->r44_valid)
            {
                record->r45_q16 = 0;
                start = rawphoto_usec_timer();
                record->r45_valid = rp45_ev_q16(
                    RAWPHOTO_R45_TEST_REFERENCE, record->r44.corrected[1],
                    &record->r45_q16);
                record->r45_elapsed = rawphoto_usec_timer() - start;
                record->r46_valid = rp46_measure(
                    &rawphoto_r46_reference, record->r44.corrected[1],
                    &record->r46_q16);
                record->r46_ref = rawphoto_r46_reference;
            }
        }
    }
    record->photometry_done = 0; /* R39: sidecar writer must not run FIO. */
    record->median = rawphoto_green_median;
    record->black_level = rawphoto_black_level;
    record->ev_x100000 = 0;
    record->ack_timer = rawphoto_ack.timer;
    record->early_rc = rawphoto_early_rc;
    record->early_equal_groups = rawphoto_compare_early_late();
    record->early_us = rawphoto_early_us;
    record->early_base = rawphoto_early_base;
    record->copy_start = rawphoto_grid_start;
    record->copy_elapsed = rawphoto_grid_elapsed;
    record->worker_start = rawphoto_photometry_start;
    record->worker_elapsed = rawphoto_photometry_elapsed;
    record->job = rawphoto_lossless.job;
    record->status = rawphoto_lossless.status;
    record->quantity = rawphoto_lossless.quantity;
    if (record->bayer_result == 1)
        memcpy(record->bayer, rawphoto_bayer, sizeof(record->bayer));
    rawphoto_sequence_last_file = file_number;

    record->via_export = !rearm;
    record->sidecar_at = 0;
    record->sidecar_elapsed = 0;
    record->sidecar_result = 0;
    record->sidecar_bytes = 0;
    if (rearm && rawphoto_sequence_count < RAWPHOTO_SEQUENCE_SHOTS)
        rawphoto_arm_next_frame();
    record->queued_at = rawphoto_usec_timer();

    if (rawphoto_classic_session >= 2)
        return;

    unsigned depth = rawphoto_sequence_count -
        __atomic_load_n(&rawphoto_writer_done, __ATOMIC_ACQUIRE);
    rawphoto_writer_peak = MAX(rawphoto_writer_peak, depth);
    __atomic_store_n(&rawphoto_writer_published, rawphoto_sequence_count, __ATOMIC_RELEASE);
    give_semaphore(rawphoto_writer_sem);
}

static void rawphoto_log_sequence(unsigned id)
{
    static const char hex[] = "0123456789abcdef";
    DryosDebugMsg(0, 15, "R34 %08x SEQ count=%d",
                  id, (int)rawphoto_sequence_count);
    DryosDebugMsg(0, 15, "R34 %08x QUEUE peak=%d done=%d cap=%d",
                  id, (int)rawphoto_writer_peak,
                  (int)__atomic_load_n(&rawphoto_writer_done, __ATOMIC_ACQUIRE),
                  (int)RAWPHOTO_SEQUENCE_SHOTS);
    DryosDebugMsg(0, 15, "R34 %08x HOLD start=%08x end=%08x",
                  id, rawphoto_writer_hold_start, rawphoto_writer_hold_end);
    int indexed = rawphoto_r47f_baseline_ok &&
        rawphoto_r47f_index_stable(rawphoto_sequence_last_file);
    DryosDebugMsg(0, 15, "R47F %08x INDEX ok=%d", id, indexed);
    int publish = indexed && rawphoto_sequence_count && rawphoto_r48_probe(id);
    for (unsigned frame = 0; frame < rawphoto_sequence_count; frame++)
    {
        struct rawphoto_sequence_record *record = &rawphoto_sequence[frame];
        if (indexed)
            rawphoto_r47f_resolve(record, id);
        rawphoto_r47_stage_xmp(record, id, publish);
        DryosDebugMsg(0, 15, "R37 %08x EARLY file=%d rc=%d groups=%d",
                      id, record->file, record->early_rc,
                      record->early_equal_groups);
        DryosDebugMsg(0, 15, "R37 %08x EARLY us=%d base=%08x",
                      id, record->early_us, record->early_base);
        DryosDebugMsg(0, 15, "R34 %08x FRAME file=%d job=%08x ack=%08x",
                      id, record->file, record->job, record->ack_timer);
        DryosDebugMsg(0, 15, "R34 %08x LOSSLESS status=%08x qty=%08x",
                      id, record->status, record->quantity);
        DryosDebugMsg(0, 15, "R34 %08x BAYER rc=%d file=%d pitch=%d",
                      id, record->bayer_result, record->file, RAWPHOTO_BAYER_PITCH);
        if (record->bayer_result == 1)
        {
            for (unsigned i = 0; i < COUNT(rawphoto_region_xy); i++)
                for (unsigned row = 0; row < RAWPHOTO_BAYER_ROWS; row++)
                {
                    const uint8_t *packed = record->bayer +
                        (i * RAWPHOTO_BAYER_ROWS + row) * RAWPHOTO_BAYER_ROW_BYTES;
                    char text[RAWPHOTO_BAYER_ROW_BYTES * 2 + 1];
                    for (unsigned j = 0; j < RAWPHOTO_BAYER_ROW_BYTES; j++)
                    {
                        text[j * 2] = hex[packed[j] >> 4];
                        text[j * 2 + 1] = hex[packed[j] & 15];
                    }
                    text[sizeof(text) - 1] = 0;
                    DryosDebugMsg(0, 15, "R34 %08x BAYER x=%d y=%d %s",
                                  id, rawphoto_region_xy[i][0],
                                  rawphoto_region_xy[i][1] + row, text);
                }
        }
        DryosDebugMsg(0, 15, "R43 %08x GRID file=%d bytes=%d crc=%08x",
                      id, record->file,
                      record->bayer_result == 1 && record->rows == RAWPHOTO_GRID_ROWS ?
                          (int)sizeof(rawphoto_grid) : 0, record->r39_crc);
        DryosDebugMsg(0, 15, "R43 %08x BLACK file=%d n=%d p50=%d us=%d",
                      id, record->file, (int)record->r42.count,
                      (int)record->r42.p50, (int)record->r42.elapsed);
        DryosDebugMsg(0, 15, "R43 %08x RANGE min=%d max=%d p10=%d",
                      id, (int)record->r42.minimum,
                      (int)record->r42.maximum, (int)record->r42.p10);
        DryosDebugMsg(0, 15, "R43 %08x TAIL p90=%d p99=%d hist=%08x",
                      id, (int)record->r42.p90,
                      (int)record->r42.p99, record->r42.hist_crc);
        DryosDebugMsg(0, 15, "R44 %08x COMBINED file=%d valid=%d us=%d",
                      id, record->file, (int)record->r44_valid,
                      (int)record->r44_elapsed);
        if (record->r44_valid)
        {
            DryosDebugMsg(0, 15, "R44 %08x BLACK measured=%d reference_r43=%d",
                          id, (int)record->r44.black, (int)record->r42.p50);
            DryosDebugMsg(0, 15, "R44 %08x RAW p10=%d p50=%d p90=%d p99=%d",
                          id, (int)record->r44.raw[0], (int)record->r44.raw[1],
                          (int)record->r44.raw[2], (int)record->r44.raw[3]);
            DryosDebugMsg(0, 15, "R44 %08x NET p10=%d p50=%d p90=%d p99=%d",
                          id, (int)record->r44.corrected[0], (int)record->r44.corrected[1],
                          (int)record->r44.corrected[2], (int)record->r44.corrected[3]);
            DryosDebugMsg(0, 15, "R45 %08x EV valid=%d ref=%d p50=%d q16=%d us=%d",
                          id, (int)record->r45_valid, (int)RAWPHOTO_R45_TEST_REFERENCE,
                          (int)record->r44.corrected[1], (int)record->r45_q16,
                          (int)record->r45_elapsed);
            DryosDebugMsg(0, 15, "R46 %08x REL file=%d valid=%d ref=%d q16=%d",
                          id, record->file, (int)record->r46_valid,
                          (int)record->r46_ref, (int)record->r46_q16);
        }
        DryosDebugMsg(0, 15, "R34 %08x BENCH rows=%d copy_us=%d copy_at=%08x",
                      id, (int)record->rows, (int)record->copy_elapsed, record->copy_start);
        DryosDebugMsg(0, 15, "R34 %08x BENCH done=%d green_p50=%d cpu_us=%d",
                      id, record->photometry_done, (int)record->median,
                      (int)record->worker_elapsed);
        DryosDebugMsg(0, 15, "R34 %08x BENCH worker_at=%08x", id, record->worker_start);
        DryosDebugMsg(0, 15, "R34 %08x EV black=%d correction=%d",
                      id, (int)record->black_level, record->ev_x100000);
        DryosDebugMsg(0, 15, "R34 %08x XMP rc=%d bytes=%d us=%d",
                      id, record->sidecar_result, (int)record->sidecar_bytes,
                      (int)record->sidecar_elapsed);
        DryosDebugMsg(0, 15, "R34 %08x XMP start=%08x export=%d",
                      id, record->sidecar_at, record->via_export);
        DryosDebugMsg(0, 15, "R34 %08x FIO queued=%08x check=%d create=%d",
                      id, record->queued_at, (int)record->check_us, (int)record->create_us);
        DryosDebugMsg(0, 15, "R34 %08x FIO write=%d close=%d",
                      id, (int)record->write_us, (int)record->close_us);
    }
}

static int rawphoto_check_sidecar_path(const struct card_info *card, unsigned id)
{
    char path[80];
    snprintf(path, sizeof(path), "%s:/ML/LOGS/T%07X.TST", card->drive_letter,
             id & 0x0FFFFFFFu);
    if (is_file(path))
        return -1;

    FILE *out = FIO_CreateFile(path);
    if (!out)
        return -2;
    char probe[] = "R33";
    int written = FIO_WriteFile(out, probe, sizeof(probe) - 1);
    FIO_CloseFile(out);

    uint32_t size = 0;
    int checked = FIO_GetFileSize(path, &size);
    int removed = FIO_RemoveFile(path);
    return written == sizeof(probe) - 1 && !checked &&
           size == sizeof(probe) - 1 && !removed ? 1 : -3;
}


/* C03: one reusable slot, no global session timeout.
 * Runs in the existing arm task, holding rawphoto_log_sem.
 * Return 0: continue; 2: stop; -1: guard failure.
 */
static int rawphoto_adaptive_capture(
    struct rp_adaptive_storage *storage,
    const struct rawphoto_sequence_record *record,
    int low)
{
    unsigned i = storage->count;
    uint32_t bytes = 0;
    unsigned net = record->r44.corrected[1];

    if (!record->r44_valid ||
        (!low && (!record->r46_valid || !net)) ||
        net > 16383u ||
        record->r44.black <= 0 ||
        record->r44.black >= 15000 ||
        !rawphoto_auto_identity(record->file) ||
        FIO_GetFileSize(record->r47_cr2, &bytes) ||
        !bytes ||
        !rawphoto_auto_identity(record->file))
        return 0;

    unsigned old_capacity = storage->capacity;

    if (i == (unsigned)-1 ||
        !rp_adaptive_storage_reserve(
            storage, i + 1,
            rawphoto_adaptive_allocate,
            rawphoto_adaptive_release))
    {
        storage->oom = 1;

        DryosDebugMsg(0, 15,
            "AD05 %08x OOM count=%d capacity=%d",
            rawphoto_log.id, i, storage->capacity);

        return 0;
    }

    if (storage->capacity != old_capacity)
        DryosDebugMsg(0, 15,
            "AD05 %08x GROW old=%d new=%d bytes=%d",
            rawphoto_log.id, old_capacity,
            storage->capacity,
            (int)(storage->capacity *
                  rp_adaptive_bytes_per_frame()));

    if (!rawphoto_auto_identity(record->file))
        return 0;

    storage->frames[i].file = record->file;
    storage->frames[i].bytes = bytes;

    memcpy(storage->frames[i].cr2,
           record->r47_cr2,
           sizeof(record->r47_cr2));

    /* Keep frame identity and position even when excluded. */
    storage->p50[i] = low ? 0u : net;
    storage->count++;

    DryosDebugMsg(0, 15,
        "AD03 %08x CAP file=%d p50=%d count=%d",
        rawphoto_log.id, record->file, net,
        storage->count);

    return 1;
}

static int rawphoto_adaptive_finish(
    struct rp_adaptive_storage *storage)
{
    unsigned n = storage->count;
    unsigned id = rawphoto_log.id;

    if (!n)
        return 1;

    /* Validate the complete batch before the first publication. */
    for (unsigned i = 0; i < n; ++i)
    {
        if (!rawphoto_adaptive_identity(
                storage->frames[i].cr2,
                storage->frames[i].bytes))
            return 0;
    }

    int cuts = rp_low_signal_fit(
        storage->p50, n,
        storage->ev,
        storage->corr,
        storage->cuts,
        rawphoto_adaptive_session_window,
        rawphoto_adaptive_session_guard);

    if (cuts < 0)
        return 0;

    unsigned published = 0;
    unsigned preserved = 0;
    unsigned skipped = 0;

    for (unsigned i = 0; i < n; ++i)
    {
        if (!rawphoto_adaptive_identity(
                storage->frames[i].cr2,
                storage->frames[i].bytes))
            break;

        if (!storage->p50[i])
        {
            ++skipped;
            continue;
        }

        struct rawphoto_sequence_record *r =
            &rawphoto_sequence[0];

        memset(r, 0, sizeof(*r));
        r->file = storage->frames[i].file;
        r->r46_valid = 1;
        r->r44.corrected[1] = storage->p50[i];

        memcpy(r->r47_cr2,
               storage->frames[i].cr2,
               sizeof(r->r47_cr2));

        float q = storage->corr[i] * 65536.0f;
        r->r46_q16 = (int32_t)(
            q >= 0.0f ? q + 0.5f : q - 0.5f);

        rawphoto_adaptive_expected_bytes =
            storage->frames[i].bytes;

        rawphoto_auto_publish_result = -99;

        rawphoto_r47_stage_xmp(r, id, 1);

        DryosDebugMsg(0, 15,
            "AD03 %08x XMP file=%d cut=%d ev100k=%d stage=%d publish=%d",
            id, r->file, storage->cuts[i],
            r->ev_x100000, r->sidecar_result,
            rawphoto_auto_publish_result);

        if (r->sidecar_result != 1)
            break;

        if (rawphoto_auto_publish_result == 1)
            ++published;
        else if (rawphoto_auto_publish_result == 2)
            ++preserved;
        else
            break;

        rawphoto_ui_record_publish(rawphoto_auto_publish_result);

        msleep(5);
    }

    DryosDebugMsg(0, 15,
        "AD03 %08x FINISH n=%d cuts=%d published=%d preserved=%d skipped=%d",
        id, n, cuts, published, preserved, skipped);

    return published + preserved + skipped == n;
}

static int rawphoto_auto_step(
    struct rp_adaptive_storage *storage)
{
    if (storage->oom)
        return -1;

    const volatile struct card_info *card = rawphoto_log.card;

    if (ml_shutdown_requested || lv ||
        !card || get_shooting_card() != rawphoto_log.card ||
        card->folder_number != rawphoto_r47_arm_folder ||
        !rawphoto_r47f_baseline_ok)
        return -1;

    const int before = rawphoto_log.file_before;
    const int file = card->file_number;
    const unsigned ack =
        __atomic_load_n(&rawphoto_ack_state, __ATOMIC_ACQUIRE);
    const unsigned lossless =
        __atomic_load_n(&rawphoto_lossless_state, __ATOMIC_ACQUIRE);

    if (file < before || file > before + 1)
        return -1;

    if (lens_info.job_state)
    {
        rawphoto_auto_idle_since = 0;
        return 0;
    }

    if (file == before && ack == RAWPHOTO_ACK_ARMED &&
        lossless == RAWPHOTO_ACK_ARMED)
    {
        rawphoto_auto_idle_since = 0;
        return rawphoto_auto_stop_requested ? 2 : 0;
    }

    const unsigned now = (unsigned)get_ms_clock();

    if (!rawphoto_auto_idle_since)
        rawphoto_auto_idle_since = now;

    const unsigned elapsed = now - rawphoto_auto_idle_since;

    /* Timeout applies only to an incomplete frame, not the session. */
    if (elapsed >= 20000u)
        return -1;

    if (file != before + 1 ||
        lossless != RAWPHOTO_ACK_READY ||
        elapsed < 200u)
        return 0;

    if (!rawphoto_auto_identity(file))
        return -1;

    rawphoto_collect_frame(file, 0);

    if (rawphoto_sequence_count != 1)
        return -1;

    struct rawphoto_sequence_record *record = &rawphoto_sequence[0];

    if (!record->r47f_eligible ||
        !rawphoto_r47f_index_stable(file))
        return -1;

    rawphoto_r47f_resolve(record, rawphoto_log.id);

    if (!record->r47_cr2[0])
        return -1;

    if (!rawphoto_auto_probe_ok)
        rawphoto_auto_probe_ok =
            rawphoto_r48_probe(rawphoto_log.id);

    if (!rawphoto_auto_probe_ok ||
        !rawphoto_auto_identity(file))
        return -1;

    /*
     * A valid near-black measurement is not a capture error.
     * All file identity and acquisition guards remain active.
     */
    const int low =
        record->r44_valid &&
        record->r44.black > 0 &&
        record->r44.black < 15000 &&
        rp_low_signal(record->r44.corrected[1]);

    if (rawphoto_classic_session == 3)
    {
        if (!rawphoto_adaptive_capture(storage, record, low))
            return -1;

        rawphoto_ui_record_frame();

    }
    else if (low)
    {
        uint32_t bytes = 0;

        if (FIO_GetFileSize(record->r47_cr2, &bytes) ||
            !bytes ||
            !rawphoto_auto_identity(file))
            return -1;

        rawphoto_ui_record_frame();
    }
    else
    {
        rawphoto_auto_publish_result = -99;

        rawphoto_r47_stage_xmp(record, rawphoto_log.id, 1);

        DryosDebugMsg(0, 15,
            "CL03 %08x FRAME file=%d stage=%d publish=%d",
            rawphoto_log.id, file, record->sidecar_result,
            rawphoto_auto_publish_result);

        /* rc=2: an existing XMP was preserved. */
        if (record->sidecar_result != 1 ||
            (rawphoto_auto_publish_result != 1 &&
             rawphoto_auto_publish_result != 2))
            return -1;

        rawphoto_ui_record_frame();
        rawphoto_ui_record_publish(rawphoto_auto_publish_result);
    }

    if (low)
    {
        __atomic_add_fetch(&rawphoto_ui_skipped, 1,
                           __ATOMIC_RELAXED);

        DryosDebugMsg(0, 15,
            "LSG01 %08x SKIP file=%d p50=%d p90=%d p99=%d black=%d",
            rawphoto_log.id, file,
            (int)record->r44.corrected[1],
            (int)record->r44.corrected[2],
            (int)record->r44.corrected[3],
            (int)record->r44.black);
    }

    if (rawphoto_auto_stop_requested)
        return 2;

    if (!rawphoto_auto_identity(file))
        return -1;

    /* Rebase the validated CR2 identity window. */
    rawphoto_log.file_before = file;
    rawphoto_sequence_last_file = file;
    rawphoto_r47f_snapshot(rawphoto_log.id);

    if (!rawphoto_r47f_baseline_ok ||
        !rawphoto_auto_identity(file))
        return -1;

    rawphoto_sequence_count = 0;
    rawphoto_r46_reference = 0;
    rawphoto_auto_idle_since = 0;

    rawphoto_arm_next_frame();

    DryosDebugMsg(0, 15,
        "CL03 %08x REARM file=%d",
        rawphoto_log.id, file);

    return 0;
}

static void rawphoto_arm_session(int classic)
{
    struct rp_adaptive_storage adaptive = {0};

    if (!rawphoto_lock())
        return;

    if (classic >= 2 &&
        (lens_info.job_state || lv || ml_shutdown_requested))
    {
        give_semaphore(rawphoto_log_sem);
        NotifyBox(4000, "Classic Auto: camera busy or LV");
        return;
    }

    if (rawphoto_log.logger)
    {
        give_semaphore(rawphoto_log_sem);
        NotifyBox(3000, "R34 already armed or restore pending");
        return;
    }

    uintptr_t state = rawphoto_logger();
    int original = rawphoto_store_level(state);
    int original00 = rawphoto_r40_level00(state);
    struct card_info *card = get_shooting_card();
    if (original < 0 || original00 < 0 || !card)
    {
        give_semaphore(rawphoto_log_sem);
        NotifyBox(5000, "R34 logger or shooting card unavailable");
        return;
    }

    if (__atomic_load_n(&rawphoto_ack_state, __ATOMIC_ACQUIRE) == RAWPHOTO_ACK_WRITING ||
        __atomic_load_n(&rawphoto_lossless_state, __ATOMIC_ACQUIRE) == RAWPHOTO_ACK_WRITING ||
        !rawphoto_install_mocom())
    {
        give_semaphore(rawphoto_log_sem);
        NotifyBox(5000, "R34 MOCom guard failed");
        return;
    }

    if (!rawphoto_prepare_writer())
    {
        give_semaphore(rawphoto_log_sem);
        NotifyBox(5000, "R34 XMP worker unavailable or still busy");
        return;
    }
    unsigned id = (unsigned)get_ms_clock();
    int fio_probe = rawphoto_check_sidecar_path(card, id);
    DryosDebugMsg(0, 15, "R34 %08x FIO probe=%d drive=%s", id, fio_probe, card->drive_letter);
    if (fio_probe != 1)
    {
        give_semaphore(rawphoto_log_sem);
        NotifyBox(6000, "R34 XMP test failed (%d)", fio_probe);
        return;
    }

    rawphoto_log.logger = state;
    rawphoto_log.id = id;
    rawphoto_log.card = card;
    rawphoto_log.file_before = card->file_number;
    rawphoto_r47_arm_folder = ((const volatile struct card_info *)card)->folder_number;
    rawphoto_r47f_snapshot(id);
    rawphoto_log.original = original;
    rawphoto_log.arm_rc = 0;
    rawphoto_log.r40_original00 = original00;
    rawphoto_log.r40_armed00 = original00;
    rawphoto_log.r40_arm_rc00 = 0;
    rawphoto_log.idle.valid = 0;
    rawphoto_log.review.valid = 0;
    rawphoto_log.change_count = 0;
    rawphoto_log.dropped_changes = 0;
    memset(&rawphoto_log.mpu, 0, sizeof(rawphoto_log.mpu));
    rawphoto_log.terminal_timer = 0;
    memset(&rawphoto_log.mocom_idle, 0, sizeof(rawphoto_log.mocom_idle));
    memset(&rawphoto_log.mocom_review, 0, sizeof(rawphoto_log.mocom_review));

    int target = MIN(original, RAWPHOTO_STORE_LEVEL);
    if (target != original)
        rawphoto_log.arm_rc = call("dmstore", RAWPHOTO_CLASS_SHTSS, target);
    rawphoto_log.armed = rawphoto_store_level(state);
    int target00 = MIN(original00, 3);
    /* Only the historically tested class 00, never the all-class 0xff. */
    if (rawphoto_log.armed == target && target00 != original00 &&
        rawphoto_r40_level00(state) == original00)
        rawphoto_log.r40_arm_rc00 = call("dmstore", 0, target00);
    rawphoto_log.r40_armed00 = rawphoto_r40_level00(state);
    DryosDebugMsg(0, 15, "R40 %08x ARM C00 orig=%d armed=%d rc=%d",
                  id, original00, rawphoto_log.r40_armed00, rawphoto_log.r40_arm_rc00);
    if (rawphoto_log.armed != target || rawphoto_log.r40_armed00 != target00)
    {
        int restored = rawphoto_restore("ARM_FAIL", rawphoto_log.file_before);
        give_semaphore(rawphoto_log_sem);
        if (restored)
            NotifyBox(5000, "R34 %08x arm failed, restored", id);
        return;
    }

    rawphoto_classic_session = classic;

    if (classic == 3)
    {
        rawphoto_adaptive_session_window =
            rawphoto_adaptive_windows[
                COERCE(rawphoto_adaptive_window_choice, 0, 6)];

        int guard_tenths =
            rawphoto_adaptive_guard_tenths[
                COERCE(rawphoto_adaptive_guard_choice, 0, 6)];

        rawphoto_adaptive_session_guard =
            (float)guard_tenths / 10.0f;

        DryosDebugMsg(0, 15,
            "AD04 %08x CONFIG window=%d guard10=%d",
            id, (int)rawphoto_adaptive_session_window,
            guard_tenths);
    }

    rawphoto_adaptive_abort = 0;
    rawphoto_auto_stop_requested = 0;
    rawphoto_auto_probe_ok = 0;
    rawphoto_auto_publish_result = -99;
    rawphoto_auto_idle_since = 0;
    rawphoto_classic_session_target =
        COERCE(rawphoto_classic_target, -8, -1);

    DryosDebugMsg(0, 15,
        "CL01 %08x ARM mode=%d target=%d",
        id, classic, rawphoto_classic_session_target);

    rawphoto_r46_reference = 0;
    rawphoto_sequence_count = 0;
    rawphoto_writer_peak = 0;
    rawphoto_writer_hold_start = 0;
    rawphoto_writer_hold_end = 0;
    __atomic_store_n(&rawphoto_writer_published, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&rawphoto_writer_done, 0, __ATOMIC_RELEASE);
    rawphoto_init_grid_positions();
    rawphoto_sequence_last_file = rawphoto_log.file_before;
    rawphoto_arm_next_frame();
    DryosDebugMsg(0, 15, "R34 %08x ARM A5 orig=%d armed=%d file=%d",
                  id, original, rawphoto_log.armed, rawphoto_log.file_before);
    if (classic >= 2)
    {
        __atomic_store_n(&rawphoto_classic_ui_on, 1,
                         __ATOMIC_RELEASE);
        rawphoto_ui_set_state(RP_UI_CAPTURING);
    }
    else
        NotifyBox(4000, "R34 %08x armed for 10 shots, 60s", id);
    give_semaphore(rawphoto_log_sem);

    for (;;)
    {
        msleep(5);
        if (!rawphoto_lock())
        {
            rp_adaptive_storage_release(
                &adaptive, rawphoto_adaptive_release);
            return;
        }

        int pending = rawphoto_log.logger && rawphoto_log.id == id;
        if (!pending)
        {
            rp_adaptive_storage_release(
                &adaptive, rawphoto_adaptive_release);
            give_semaphore(rawphoto_log_sem);
            return;
        }

        if (classic >= 2)
        {
            int result = rawphoto_auto_step(&adaptive);

            if (result != 0)
            {
                rawphoto_disarm_ack();

                if (__atomic_load_n(&rawphoto_ack_state,
                        __ATOMIC_ACQUIRE) == RAWPHOTO_ACK_WRITING ||
                    __atomic_load_n(&rawphoto_lossless_state,
                        __ATOMIC_ACQUIRE) == RAWPHOTO_ACK_WRITING)
                {
                    rawphoto_auto_stop_requested = 1;
                    give_semaphore(rawphoto_log_sem);
                    continue;
                }

                if (classic == 3 && result == 2 &&
                    !adaptive.oom &&
                    !rawphoto_adaptive_abort)
                {
                    rawphoto_ui_set_state(RP_UI_EXPORTING);

                    if (!rawphoto_adaptive_finish(&adaptive))
                        result = -1;
                }

                if (classic == 3)
                {
                    if (adaptive.oom)
                        result = -1;

                    DryosDebugMsg(0, 15,
                        "AD05 %08x RELEASE count=%d capacity=%d oom=%d",
                        id, adaptive.count,
                        adaptive.capacity, adaptive.oom);

                    rp_adaptive_storage_release(
                        &adaptive, rawphoto_adaptive_release);
                }

                int restored = rawphoto_restore(
                    result == 2 ? "AUTO_STOP" : "AUTO_GUARD",
                    rawphoto_sequence_last_file);

                rawphoto_ui_set_state(
                    restored && result == 2 &&
                    !(classic == 3 && rawphoto_adaptive_abort)
                    ? RP_UI_COMPLETED : RP_UI_ABORTED);

                DryosDebugMsg(0, 15,
                    "CL03 %08x STOP result=%d restored=%d",
                    id, result, restored);

                /* Normal sessions do not create Canon log files.
                 * Keep diagnostic dumps on abnormal termination.
                 * Logger restoration and manual Debug export are unchanged.
                 */
                if (restored && !ml_shutdown_requested &&
                    (result != 2 ||
                     (classic == 3 && rawphoto_adaptive_abort)))
                {
                    call("dumpf");
                    NotifyBox(5000, "Post Deflicker aborted");
                }

                give_semaphore(rawphoto_log_sem);
                return;
            }

            give_semaphore(rawphoto_log_sem);
            continue;
        }

        if ((unsigned)get_ms_clock() - id >= RAWPHOTO_TIMEOUT_MS)
        {
            int restored = rawphoto_restore("TIMEOUT", rawphoto_log.card->file_number);
            give_semaphore(rawphoto_log_sem);
            if (restored)
                NotifyBox(5000, "R34 %08x timeout, restored", id);
            return;
        }
        int gui = gui_state;
        int file_number = rawphoto_log.card->file_number;
        rawphoto_collect_frame(file_number, 1);
        int baseline = !rawphoto_log.idle.valid && gui == GUISTATE_IDLE && !lv &&
                       !gui_menu_shown() && file_number == rawphoto_log.file_before;
        if (baseline || (rawphoto_log.idle.valid && !rawphoto_log.review.valid))
        {
            struct rawphoto_writer_sample sample = {
                .timestamp = (unsigned)get_ms_clock(),
                .address_word = *(const volatile uint32_t *)RAWPHOTO_WRITER22_ADDR,
                .file_number = file_number,
                .valid = 1,
            };

            if (baseline)
            {
                rawphoto_log.idle = sample;
                rawphoto_snapshot_mocom(&rawphoto_log.mocom_idle);
            }
            else if (sample.address_word != rawphoto_log.last_word)
            {
                if (rawphoto_log.change_count < RAWPHOTO_WRITER22_CHANGES)
                    rawphoto_log.changes[rawphoto_log.change_count++] = sample;
                else
                    rawphoto_log.dropped_changes++;
            }

            if (!rawphoto_log.mpu.terminal.valid && rawphoto_log.change_count >= 2 &&
                rawphoto_log.changes[0].address_word != 0 &&
                sample.file_number == rawphoto_log.changes[0].file_number &&
                sample.address_word - rawphoto_log.changes[0].address_word ==
                    RAWPHOTO_WRITER22_DELTA)
            {
                rawphoto_log.terminal_timer = rawphoto_usec_timer();
                rawphoto_log.mpu.terminal = sample;
                rawphoto_snapshot_mpu(&rawphoto_log.mpu);
            }

            if (!baseline && gui == GUISTATE_QR)
            {
                rawphoto_log.review = sample;
                rawphoto_snapshot_mocom(&rawphoto_log.mocom_review);
            }
            rawphoto_log.last_word = sample.address_word;
        }
        give_semaphore(rawphoto_log_sem);
    }
}

static void rawphoto_arm(int unused)
{
    (void) unused;
    rawphoto_arm_session(0);
}

static void rawphoto_classic_arm(int unused)
{
    (void) unused;
    rawphoto_arm_session(1);
}

static void rawphoto_classic_auto_arm(int unused)
{
    (void) unused;
    rawphoto_arm_session(
        rawphoto_adaptive_mode ? 3 : 2);
}

static void rawphoto_classic_auto_stop(int unused)
{
    (void) unused;

    if (!rawphoto_lock())
        return;

    if (rawphoto_log.logger && rawphoto_classic_session >= 2)
        rawphoto_auto_stop_requested = 1;

    give_semaphore(rawphoto_log_sem);
}

/* C06: asynchronous dispatcher without gui_stop_menu().
 * Keep the existing capture backend and menu host untouched.
 */
static int rawphoto_classic_menu_arm_active;
static int rawphoto_classic_menu_stop_active;

static void rawphoto_classic_menu_task(void *arg)
{
    if (arg)
    {
        rawphoto_classic_auto_stop(0);

        __atomic_store_n(
            &rawphoto_classic_menu_stop_active, 0,
            __ATOMIC_RELEASE);
    }
    else
    {
        powersave_prohibit();

        rawphoto_classic_auto_arm(0);

        unsigned state = rawphoto_ui_get_state();

        if (state == RP_UI_ARMING ||
            state == RP_UI_CAPTURING ||
            state == RP_UI_EXPORTING)
            rawphoto_ui_set_state(RP_UI_ABORTED);

        powersave_permit();

        __atomic_store_n(
            &rawphoto_classic_menu_arm_active, 0,
            __ATOMIC_RELEASE);
    }
}

MENU_SELECT_FUNC(rawphoto_classic_toggle_select)
{
    (void) priv;
    (void) delta;

    int stop = __atomic_load_n(
        &rawphoto_classic_ui_on, __ATOMIC_ACQUIRE);

    int *busy = stop
        ? &rawphoto_classic_menu_stop_active
        : &rawphoto_classic_menu_arm_active;

    int expected = 0;

    if (!__atomic_compare_exchange_n(
            busy, &expected, 1, 0,
            __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return;

    if (!stop)
        rawphoto_ui_reset(RP_UI_ARMING);

    uint32_t task = task_create(
        stop ? "cl06_stop" : "cl06_arm",
        0x1a, 0x8000,
        rawphoto_classic_menu_task,
        (void *)(uintptr_t)stop);

    if (!task || task == UINT32_MAX || (task & 1u))
    {
        if (!stop)
            rawphoto_ui_set_state(RP_UI_ABORTED);

        __atomic_store_n(busy, 0, __ATOMIC_RELEASE);
        NotifyBox(3000, "Classic: task unavailable");
    }
}

static void rawphoto_cancel(int unused)
{
    (void) unused;
    if (!rawphoto_lock())
        return;

    unsigned id = rawphoto_log.id;
    int pending = rawphoto_log.logger != 0;

    if (pending && rawphoto_classic_session >= 2)
    {
        if (rawphoto_classic_session == 3)
            rawphoto_adaptive_abort = 1;
        rawphoto_auto_stop_requested = 1;
        give_semaphore(rawphoto_log_sem);
        return;
    }

    int restored = pending && rawphoto_restore("CANCEL", rawphoto_log.card->file_number);
    give_semaphore(rawphoto_log_sem);
    if (restored)
        NotifyBox(5000, "R34 %08x cancelled, restored", id);
    else if (!pending)
        NotifyBox(3000, "R34 idle");
}

static void rawphoto_export(int unused)
{
    (void) unused;
    if (!rawphoto_lock())
        return;

    unsigned id = rawphoto_log.id;
    struct card_info *card = get_shooting_card();

    if (rawphoto_log.logger && rawphoto_classic_session >= 2)
    {
        give_semaphore(rawphoto_log_sem);
        NotifyBox(3000, "Use Post Deflicker OFF");
        return;
    }

    if (!rawphoto_log.logger || !card || card != rawphoto_log.card ||
        card->file_number == rawphoto_log.file_before)
    {
        give_semaphore(rawphoto_log_sem);
        NotifyBox(5000, "R34 requires an armed shot on the same card");
        return;
    }

    rawphoto_collect_frame(card->file_number, 0);
    rawphoto_disarm_ack();
    const uint32_t drain_start = rawphoto_usec_timer();
    while (__atomic_load_n(&rawphoto_writer_done, __ATOMIC_ACQUIRE) < rawphoto_sequence_count)
    {
        if (rawphoto_usec_timer() - drain_start >= 20000000u)
        {
            give_semaphore(rawphoto_log_sem);
            NotifyBox(5000, "R34 XMP pending, retry export");
            return;
        }
        msleep(20);
    }
    if (!rawphoto_restore("EXPORT", card->file_number))
    {
        give_semaphore(rawphoto_log_sem);
        return;
    }

    DryosDebugMsg(0, 15, "R34 %08x WR34 idle valid=%d ms=%08x file=%d word=%08x",
                  id, rawphoto_log.idle.valid, rawphoto_log.idle.timestamp,
                  rawphoto_log.idle.file_number, rawphoto_log.idle.address_word);
    DryosDebugMsg(0, 15, "R34 %08x WR34 QR valid=%d ms=%08x file=%d word=%08x",
                  id, rawphoto_log.review.valid, rawphoto_log.review.timestamp,
                  rawphoto_log.review.file_number, rawphoto_log.review.address_word);
    DryosDebugMsg(0, 15, "R34 %08x WR34 timeline count=%d dropped=%d",
                  id, (int)rawphoto_log.change_count, (int)rawphoto_log.dropped_changes);
    for (unsigned i = 0; i < rawphoto_log.change_count; i++)
    {
        const struct rawphoto_writer_sample *sample = &rawphoto_log.changes[i];
        DryosDebugMsg(0, 15, "R34 %08x WR34 change=%d ms=%08x file=%d word=%08x",
                      id, (int)i, sample->timestamp, sample->file_number,
                      sample->address_word);
    }
    const struct rawphoto_mpu_snapshot *mpu = &rawphoto_log.mpu;
    DryosDebugMsg(0, 15, "R34 %08x MPU terminal=%d ms=%08x file=%d word=%08x",
                  id, mpu->terminal.valid, mpu->terminal.timestamp,
                  mpu->terminal.file_number, mpu->terminal.address_word);
    if (mpu->terminal.valid)
    {
        DryosDebugMsg(0, 15, "R34 %08x CPU midr=%08x mpidr=%08x cpsr=%08x",
                      id, mpu->midr, mpu->mpidr, mpu->cpsr);
        DryosDebugMsg(0, 15, "R34 %08x MPU sctlr=%08x mpuir=%08x count=%d",
                      id, mpu->sctlr, mpu->mpuir, (int)mpu->count);
        for (unsigned i = 0; i < mpu->count; i++)
        {
            const struct rawphoto_mpu_region *region = &mpu->region[i];
            DryosDebugMsg(0, 15, "R34 %08x MPU region=%d base=%08x size=%08x access=%08x",
                          id, (int)i, region->base, region->size, region->access);
        }
    }
    struct rawphoto_mocom_snapshot mocom_export = {0};
    rawphoto_snapshot_mocom(&mocom_export);
    rawphoto_log_mocom(id, "idle", &rawphoto_log.mocom_idle);
    rawphoto_log_mocom(id, "QR", &rawphoto_log.mocom_review);
    rawphoto_log_mocom(id, "export", &mocom_export);
    unsigned ack_state = __atomic_load_n(&rawphoto_ack_state, __ATOMIC_ACQUIRE);
    DryosDebugMsg(0, 15, "R34 %08x ACK state=%d terminal_us=%08x",
                  id, (int)ack_state, rawphoto_log.terminal_timer);
    if (ack_state == RAWPHOTO_ACK_READY)
    {
        DryosDebugMsg(0, 15, "R34 %08x ACK us=%08x object=%08x mpidr=%08x cpsr=%08x",
                      id, rawphoto_ack.timer, rawphoto_ack.payload,
                      rawphoto_ack.mpidr, rawphoto_ack.cpsr);
        DryosDebugMsg(0, 15, "R34 %08x CAPC fields=%d dest=%08x valid=%08x writer=%08x",
                      id, rawphoto_ack.fields_valid, rawphoto_ack.destination,
                      rawphoto_ack.capture_valid, rawphoto_ack.writer_word);
    }
    rawphoto_log_sequence(id);
    DryosDebugMsg(0, 15, "RAWPHOTO01 R34 MOCOM DUMPF %08x clock=%08x",
                  id, (unsigned)get_ms_clock());
    int rc = call("dumpf");
    NotifyBox(8000, "R34 %08x dumpf rc=%d A5=%d", id, rc, rawphoto_log.original);
    give_semaphore(rawphoto_log_sem);
}

/* C01: normal Shoot menu, bounded manual session. */
/* UX03-A02: mode-specific native submenu visibility. */
extern struct menu_entry rawphoto_classic_children[];

enum
{
    RP_DF_MODE = 0,
    RP_DF_TARGET,
    RP_DF_SMOOTHING,
    RP_DF_SCENE_GUARD
};

static void rawphoto_mode_visibility(void)
{
    const int adaptive = !!rawphoto_adaptive_mode;

    rawphoto_classic_children[RP_DF_TARGET].shidden = adaptive;
    rawphoto_classic_children[RP_DF_SMOOTHING].shidden = !adaptive;
    rawphoto_classic_children[RP_DF_SCENE_GUARD].shidden = !adaptive;
}

static MENU_SELECT_FUNC(rawphoto_adaptive_mode_select)
{
    (void)priv;
    (void)delta;

    if (__atomic_load_n(&rawphoto_classic_ui_on,
                        __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&rawphoto_classic_menu_arm_active,
                        __ATOMIC_ACQUIRE))
        return;

    rawphoto_adaptive_mode = !rawphoto_adaptive_mode;
    rawphoto_mode_visibility();
    rawphoto_ui_reset(RP_UI_READY);
}


static MENU_UPDATE_FUNC(rawphoto_adaptive_mode_update)
{
    int locked =
        __atomic_load_n(&rawphoto_classic_ui_on,
                        __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&rawphoto_classic_menu_arm_active,
                        __ATOMIC_ACQUIRE);

    MENU_SET_ENABLED(!locked);

    if (locked)
    {
        MENU_SET_VALUE("%s (Locked)",
            rawphoto_adaptive_mode ? "Adaptive" : "Classic");

        MENU_SET_WARNING(MENU_WARN_INFO,
            "Turn Post Deflicker OFF to change mode.");
    }
}

static MENU_SELECT_FUNC(rawphoto_fixed_setting_select)
{
    (void)priv;
    (void)delta;
}

static int rawphoto_adaptive_settings_locked(void)
{
    return __atomic_load_n(&rawphoto_classic_ui_on,
                           __ATOMIC_ACQUIRE) ||
           __atomic_load_n(&rawphoto_classic_menu_arm_active,
                           __ATOMIC_ACQUIRE);
}

static MENU_SELECT_FUNC(rawphoto_adaptive_setting_select)
{
    if (rawphoto_adaptive_settings_locked() || !delta)
        return;

    int *choice = (int *)priv;

    if (choice != &rawphoto_adaptive_window_choice &&
        choice != &rawphoto_adaptive_guard_choice)
        return;

    int current = COERCE(*choice, 0, 6);
    *choice = (current + (delta > 0 ? 1 : 6)) % 7;
}

static MENU_UPDATE_FUNC(rawphoto_adaptive_setting_update)
{
    int locked = rawphoto_adaptive_settings_locked();

    MENU_SET_ENABLED(!locked);

    if (locked)
        MENU_SET_WARNING(MENU_WARN_INFO,
            "Turn Post Deflicker OFF to change settings.");
}

static MENU_UPDATE_FUNC(rawphoto_frames_info)
{
    unsigned n = __atomic_load_n(
        &rawphoto_ui_frames, __ATOMIC_ACQUIRE);

    MENU_SET_VALUE("%d", (int)n);
}

static MENU_UPDATE_FUNC(rawphoto_status_info)
{
    unsigned state = rawphoto_ui_get_state();
    unsigned frames = __atomic_load_n(
        &rawphoto_ui_frames, __ATOMIC_ACQUIRE);
    unsigned published = __atomic_load_n(
        &rawphoto_ui_published, __ATOMIC_ACQUIRE);
    unsigned preserved = __atomic_load_n(
        &rawphoto_ui_preserved, __ATOMIC_ACQUIRE);

    unsigned skipped = __atomic_load_n(
        &rawphoto_ui_skipped, __ATOMIC_ACQUIRE);

    unsigned to_export =
        frames >= skipped ? frames-skipped : 0;

    switch (state)
    {
        case RP_UI_READY:
            MENU_SET_VALUE("Ready");
            break;

        case RP_UI_ARMING:
            MENU_SET_VALUE("Arming...");
            break;

        case RP_UI_CAPTURING:
            if (skipped)
                MENU_SET_VALUE("Capturing: %d skip",
                               (int)skipped);
            else
                MENU_SET_VALUE("Capturing...");
            break;

        case RP_UI_EXPORTING:
            MENU_SET_VALUE("Export: %d/%d",
                (int)(published+preserved),
                (int)to_export);
            break;

        case RP_UI_COMPLETED:
            if (skipped)
                MENU_SET_VALUE("%d XMP, %d skipped",
                    (int)(published+preserved),
                    (int)skipped);
            else if (preserved)
                MENU_SET_VALUE("%d new, %d kept",
                               (int)published, (int)preserved);
            else
                MENU_SET_VALUE("Done: %d XMP", (int)published);
            break;

        case RP_UI_ABORTED:
            if (__atomic_load_n(&rawphoto_classic_ui_on,
                                __ATOMIC_ACQUIRE))
                MENU_SET_VALUE("Restore pending");
            else
                MENU_SET_VALUE("Aborted");
            break;

        default:
            MENU_SET_VALUE("Unknown");
            break;
    }
}

struct menu_entry rawphoto_classic_children[] = {
    {
        .name = "Mode",
        .priv = &rawphoto_adaptive_mode,
        .max = 1,
        .choices = CHOICES("Classic", "Adaptive"),
        .icon_type = IT_DICE,
        .edit_mode = EM_FORCE_PICKBOX,
        .select = rawphoto_adaptive_mode_select,
        .update = rawphoto_adaptive_mode_update,
        .help = "Adaptive: OFF exports the sequence.",
    },
    {
        .name = "Target EV",
        .priv = &rawphoto_classic_target,
        .min = -8,
        .max = -1,
        .choices = CHOICES(
            "-8 EV", "-7 EV", "-6 EV", "-5 EV",
            "-4 EV", "-3 EV", "-2 EV", "-1 EV"),
        .help = "Fixed target. Applies on next ON.",
    },
    {
        .name = "Smoothing",
        .priv = &rawphoto_adaptive_window_choice,
        .min = 0,
        .max = 6,
        .choices = CHOICES(
            "3 frames", "5 frames", "7 frames",
            "9 frames", "15 frames", "21 frames", "31 frames"),
        .icon_type = IT_DICE,
        .edit_mode = EM_FORCE_PICKBOX,
        .shidden = 1,
        .select = rawphoto_adaptive_setting_select,
        .update = rawphoto_adaptive_setting_update,
        .help = "Local linear smoothing window. Next session.",
    },
    {
        .name = "Scene Guard",
        .priv = &rawphoto_adaptive_guard_choice,
        .min = 0,
        .max = 6,
        .choices = CHOICES(
            "OFF", "0.4 EV", "0.5 EV", "0.6 EV",
            "0.8 EV", "1.0 EV", "1.2 EV"),
        .icon_type = IT_DICE,
        .edit_mode = EM_FORCE_PICKBOX,
        .shidden = 1,
        .select = rawphoto_adaptive_setting_select,
        .update = rawphoto_adaptive_setting_update,
        .help = "Protect scene transitions. Next session.",
    },
    {
        .name = "Frames",
        .icon_type = IT_ACTION,
        .select = rawphoto_fixed_setting_select,
        .update = rawphoto_frames_info,
        .help = "Accepted frames in the current or last session.",
    },
    {
        .name = "Status",
        .icon_type = IT_ACTION,
        .select = rawphoto_fixed_setting_select,
        .update = rawphoto_status_info,
        .help = "Capture and XMP export status.",
    },
    MENU_EOL,
};

#endif

static struct menu_entry debug_menus[] = {
#ifdef CONFIG_5D4_133
    {
        .name = "Arm writer 22",
        .priv = rawphoto_arm,
        .select = run_in_separate_task,
        .help = "Benchmark up to ten single RAW shots in 60 seconds.",
    },
    {
        .name = "Arm Classic (manual)",
        .priv = rawphoto_classic_arm,
        .select = run_in_separate_task,
        .help = "Diagnostic: up to 10 RAW+JPEG shots in 60s.",
    },
    {
        .name = "Export Canon log",
        .priv = rawphoto_export,
        .select = run_in_separate_task,
        .help = "After saving the RAW, restore SHTSS and export the Canon log.",
    },
    {
        .name = "Cancel SHTSS log",
        .priv = rawphoto_cancel,
        .select = run_in_separate_task,
        .help = "Restore the original Canon threshold.",
    },
#endif
    MENU_PLACEHOLDER("File Manager"),
#ifdef CONFIG_HEXDUMP
    {
        .name = "Memory Browser",
        .priv = &hexdump_enabled,
        .max = 1,
        .help = "Display memory contents in real-time (hexdump).",
        .children =  (struct menu_entry[]) {
            {
                .name = "HexDump",
                .priv = &hexdump_addr,
                .max = 0x20000000,
                .unit = UNIT_HEX,
                .icon_type = IT_PERCENT,
                .help = "Address to be analyzed. Press Q to select the digit to edit."
            },
            {
                .name = "Pointer dereference",
                .select = hexdump_deref,
                .help = "Changes address to *(int*)addr [SET] or goes back [PLAY]."
            },
            {
                .name = "Val hex32",
                .update = hexdump_print_value_hex,
                .select = hexdump_toggle_value_int32,
                .help = "Value as hex."
            },
            {
                .name = "Val int32",
                .update = hexdump_print_value_int32,
                .select = hexdump_toggle_value_int32,
                .help = "Value as int32."
            },
            {
                .name = "Val int16",
                .update = hexdump_print_value_int16,
                .select = hexdump_toggle_value_int16,
                .help = "Value as 2 x int16. Toggle: changes second value."
            },
            {
                .name = "Val int8",
                .update = hexdump_print_value_int8,
                .help = "Value as 4 x int8."
            },
            {
                .name = "Val string",
                .update = hexdump_print_value_str,
                .help = "Value as string."
            },
            MENU_EOL
        },
    },
#endif
    /*{
        .name        = "Flashlight",
        .select        = flashlight_lcd,
        .select_reverse = flashlight_frontled,
        .help = "Turn on the front LED [PLAY] or make display bright [SET]."
    },*/
    #ifdef FEATURE_SCREENSHOT
    {
        .name   = "Screenshot - 10s",
        .select = screenshot_start,
        .help   = "Screenshot after 10 seconds => VRAMx.BMP.",
        .help2  = "The screenshot will contain BMP and YUV overlays."
    },
    #endif
/*    {
        .name = "Menu screenshots",
        .select     = (void (*)(void*,int))run_in_separate_task,
        .priv = screenshots_for_menu,
        .help = "Take a screenshot for each ML menu.",
    }, */
#if CONFIG_DEBUGMSG
    #if 0
    {
        .name = "Draw palette",
        .select        = bmp_draw_palette,
        .help = "Display a test pattern to see the color palette."
    },
    #endif
    {
        .name = "Spy properties",
        .priv = &draw_prop,
        .max = 1,
        .help = "Show properties as they change."
    },
/*    {
        .name        = "Dialog test",
        .select        = dlg_test,
        .help = "Dialog templates (up/dn) and color palettes (left/right)"
    },*/
#endif
    {
        .name        = "Dump ROM and RAM",
        .priv        = dump_rom_task,
        .select      = run_in_separate_task,
    #if defined(CONFIG_DIGIC_45)
        .help = "ROM0.BIN:F0000000, ROM1.BIN:F8000000, RAM4.BIN"
    #elif defined(CONFIG_DIGIC_6)
        .help = "ROM0.BIN:      NA, ROM1.BIN:FE000000, RAM4.BIN"
    #elif defined(CONFIG_DIGIC_78X)
        .help = "ROM0.BIN:E0000000, ROM1.BIN:F0000000, RAM4.BIN"
    #endif
    },
    {
        .name        = "Dump image buffers",
        .priv        = dump_img_task,
        .select      = run_in_separate_task,
        .help = "Dump all image buffers (LV, HD, RAW) from current video mode."
    },
#ifdef FEATURE_UNMOUNT_SD_CARD
    {
        .name        = "Unmount SD card",
        .priv        = unmount_sd_card,
        .select      = run_in_separate_task,
        .help        = "Run before uploading files to a Wi-Fi card, to avoid data corruption.",
        .help2       = "No further writes will be performed on your card from the camera.",
    },
#endif
#ifdef FEATURE_DONT_CLICK_ME
    {
        .name        = "Don't click me!",
        .priv =         run_test,
        .select        = run_in_separate_task,
        .help = "The camera may turn into a 1DX or it may explode."
    },
#endif
#ifdef FEATURE_BOOTFLAG_MENU
    {
        .name       = "Bootflag settings",
        .select     = menu_open_submenu,
        .help       = "Change camera bootflag status",
        .children =  (struct menu_entry[]) {
            {
                .name   = "Disable bootflag",
                .select = bootflag_disable,
                .help   = "Calls DisableBootDisk EvProc"
            },
            {
                .name   = "Enable bootflag",
                .select = bootflag_enable,
                .help   = "Calls EnableBootDisk EvProc"
            },
            MENU_EOL,
        },
    },
#endif
#ifdef CONFIG_DEBUG_INTERCEPT
    {
        .name        = "DM Log",
        .priv        = j_debug_intercept,
        .select      = run_in_separate_task,
        .help = "Log DebugMessages"
    },
    {
        .name        = "TryPostEvent Log",
        .priv        = j_tp_intercept,
        .select      = run_in_separate_task,
        .help = "Log TryPostEvents"
    },
#endif
#ifdef FEATURE_SHOW_TASKS
    {
        .name = "Show tasks",
        .select = menu_open_submenu,
        .help = "Displays the tasks started by Canon and Magic Lantern.",
        .children =  (struct menu_entry[]) {
            {
                .name = "Task list",
                .update = tasks_print,
                .select = tasks_toggle_flags,
                #ifdef CONFIG_VXWORKS
                .help = "Task info: name, priority, stack memory usage.",
                #else
                .help = "Task info: ID, name, priority, wait_id, mem, state.",
                #endif
            },
            MENU_EOL
        }
    },
#endif
#ifdef FEATURE_SHOW_CPU_USAGE
#ifdef CONFIG_TSKMON
    {
        .name = "Show CPU usage",
        .priv = &show_cpu_usage_flag,
        .max = 3,
        .choices = (const char *[]) {"OFF", "Percentage", "Busy tasks (ABS)", "Busy tasks (REL)"},
        .help = "Display total CPU usage (percentage).",
    },
#endif
#endif
#ifdef FEATURE_SHOW_GUI_EVENTS
    {
        .name   = "Show GUI events",
        .priv   = &gui_events_show,
        .select = gui_events_toggle,
        .max    = 1,
        .help   = "Display GUI events (button codes).",
    },
#endif
#ifdef FEATURE_GUIMODE_TEST
    {
        .name = "Test GUI modes (DANGEROUS!!!)",
        .select = run_in_separate_task,
        .priv = guimode_test,
        .help = "Cycle through all GUI modes and take screenshots.",
    },
#endif
    MENU_PLACEHOLDER("Free Memory"),
#ifdef FEATURE_SHOW_IMAGE_BUFFERS_INFO
    {
        .name = "Image buffers",
        .update = image_buf_display,
        .icon_type = IT_ALWAYS_ON,
        .help = "Display the image buffer sizes (LiveView and Craw).",
        //.essential = 0,
    },
#endif
#ifdef FEATURE_SHOW_SHUTTER_COUNT
    {
        .name = "Shutter Count",
        .update = shuttercount_display,
        //.essential = FOR_MOVIE | FOR_PHOTO,
        #if defined(CONFIG_DIGIC_8X)
        .help = "Number of shutter actions. Open submenu to learn more.",
        .select = menu_open_submenu,
        .submenu_width = 710,
        .children =  (struct menu_entry[]) {
            {
                .name = "Total Shutter",
                .update = totalshutter_display,
                .icon_type = IT_ALWAYS_ON,
                .help = "Number of mechanical shutter actions (incl. sensor cleaning)",
            },
            {
                .name = "Total Mirror",
                .update = totalmirror_display,
                .icon_type = IT_ALWAYS_ON,
                .help = "Number of mirror move actions (DSLR, 0 on mirrorless)",
            },
            {
                .name = "Total Shots",
                .update = totalshoot_display,
                .icon_type = IT_ALWAYS_ON,
                .help = "Number of photos made. Incl. silent (electronic) shots",
            },
            MENU_EOL,
        },
        #else // no submenu, classic style
        .help = "Number of pics taken + number of LiveView actuations",
        .icon_type = IT_ALWAYS_ON,
        #endif
    },
#endif

#ifdef FEATURE_SHOW_CMOS_TEMPERATURE
    {
        .name = "Internal Temp",
        .update = efictemp_display,
        .icon_type = IT_ALWAYS_ON,
	 #ifdef EFIC_CELSIUS
        .help = "EFIC chip temperature (somewhere on the mainboard).",
	 #else
	.help = "EFIC chip temperature (raw values).",
	.help2 = "http://www.magiclantern.fm/forum/index.php?topic=9673.0",
	 #endif
        //.essential = FOR_MOVIE | FOR_PHOTO,
    },
#endif
    #if 0 // CONFIG_5D2
    {
        .name = "Ambient light",
        //~.display = ambient_display,
        .help = "Ambient light from the sensor under LCD, in raw units.",
        //.essential = FOR_MOVIE | FOR_PHOTO,
    },
    #endif
#ifdef CONFIG_BATTERY_INFO
    {
        .name = "Battery level",
        .update = batt_display,
        .help = "Battery remaining. Wait for 2% discharge before reading.",
        .icon_type = IT_ALWAYS_ON,
    },
#endif
#ifdef FEATURE_DEBUG_PROP_DISPLAY
    {
        .name = "PROP Display",
        .update = prop_display,
        .select = prop_toggle_k,
        // .select_reverse = prop_toggle_j,
        .select_Q = prop_toggle_i,
        .help = "Raw property display (read-only)",
    },
#endif
};

#if CONFIG_DEBUGMSG

static void * debug_token;

static void
debug_token_handler(
    void *            token,
    void *            arg1,
    void *            arg2,
    void *            arg3
)
{
    debug_token = token;
    DebugMsg( DM_MAGIC, 3, "token %08x arg=%08x %08x %08x",
        (unsigned) token,
        (unsigned) arg1,
        (unsigned) arg2,
        (unsigned) arg3
    );
}

//~ static int dbg_propn = 0;
#define MAXPROP 30
static unsigned dbg_props[MAXPROP] = {0};
static unsigned dbg_props_len[MAXPROP] = {0};
static unsigned dbg_props_a[MAXPROP] = {0};
static unsigned dbg_props_b[MAXPROP] = {0};
static unsigned dbg_props_c[MAXPROP] = {0};
static unsigned dbg_props_d[MAXPROP] = {0};
static unsigned dbg_props_e[MAXPROP] = {0};
static unsigned dbg_props_f[MAXPROP] = {0};
static void dbg_draw_props(int changed)
{
    dbg_last_changed_propindex = changed;
    int i;
    for (i = 0; i < dbg_propn; i++)
    {
    	int x =  80;
        unsigned property = dbg_props[i];
        unsigned len = dbg_props_len[i];
#ifdef CONFIG_VXWORKS
        uint32_t fnt = FONT_MONO_20;
        unsigned y =  15 + i * 20;
#else
        uint32_t fnt = FONT_MONO_12;
        int y =  15 + i * 12;
#endif
        if (i == changed) fnt = FONT(fnt, 5, COLOR_BG);
        char msg[100];
        snprintf(msg, sizeof(msg),
#ifdef CONFIG_VXWORKS
            "%08x %04x: %8lx %8lx %8lx %8lx",
#else
            "%08x %04x: %8lx %8lx %8lx %8lx %8lx %8lx",
#endif
            property,
            len,
            len > 0x00 ? dbg_props_a[i] : 0,
            len > 0x04 ? dbg_props_b[i] : 0,
            len > 0x08 ? dbg_props_c[i] : 0,
            len > 0x0c ? dbg_props_d[i] : 0
            #ifndef CONFIG_VXWORKS
           ,len > 0x10 ? dbg_props_e[i] : 0,
            len > 0x14 ? dbg_props_f[i] : 0
            #endif
        );
        bmp_puts(fnt, &x, &y, msg);
    }
}


static void *
debug_property_handler(
    unsigned        property,
    void *            UNUSED_ATTR( priv ),
    void *            buf,
    unsigned        len
)
{
    const uint32_t * const addr = buf;

    /*printf("Prop %08x: %2x: %08x %08x %08x %08x\n",
        property,
        len,
        len > 0x00 ? addr[0] : 0,
        len > 0x04 ? addr[1] : 0,
        len > 0x08 ? addr[2] : 0,
        len > 0x0c ? addr[3] : 0
    );*/

    if( !draw_prop )
        goto ack;

    // maybe the property is already in the array
    int i;
    for (i = 0; i < dbg_propn; i++)
    {
        if (dbg_props[i] == property)
        {
            dbg_props_len[i] = len;
            dbg_props_a[i] = addr[0];
            dbg_props_b[i] = addr[1];
            dbg_props_c[i] = addr[2];
            dbg_props_d[i] = addr[3];
            dbg_props_e[i] = addr[4];
            dbg_props_f[i] = addr[5];
            dbg_draw_props(i);
            goto ack; // return with cleanup
        }
    }
    // new property
    if (dbg_propn >= MAXPROP) dbg_propn = MAXPROP-1; // too much is bad :)
    dbg_props[dbg_propn] = property;
    dbg_props_len[dbg_propn] = len;
    dbg_props_a[dbg_propn] = addr[0];
    dbg_props_b[dbg_propn] = addr[1];
    dbg_props_c[dbg_propn] = addr[2];
    dbg_props_d[dbg_propn] = addr[3];
    dbg_props_e[dbg_propn] = addr[4];
    dbg_props_f[dbg_propn] = addr[5];
    dbg_propn++;
    dbg_draw_props(dbg_propn);

ack:
    return (void*)_prop_cleanup( debug_token, property );
}

#endif

#if defined(CONFIG_500D)
#define num_properties 2048
#elif defined(CONFIG_5DC)
#define num_properties 202
#else
#define num_properties 8192
#endif

void
debug_init( void )
{
#if CONFIG_DEBUGMSG
    draw_prop = 0;
    static unsigned* property_list = 0;
    if (!property_list) property_list = malloc(num_properties * sizeof(unsigned));
    if (!property_list) return;
    unsigned i, j, k;
    unsigned actual_num_properties = 0;

    unsigned is[] = {0x2, 0x80, 0xe, 0x5, 0x4, 0x1, 0x0};
    for( i=0 ; i<COUNT(is) ; i++ )
    {
        for( j=0 ; j<=0xA ; j++ )
        {
            for( k=0 ; k<0x50 ; k++ )
            {
                unsigned prop = 0
                    | (is[i] << 24)
                    | (j << 16)
                    | (k <<  0);

                property_list[ actual_num_properties++ ] = prop;

                if( actual_num_properties >= num_properties )
                    goto thats_all;
            }
        }
    }

thats_all:
    prop_register_slave(
        property_list,
        actual_num_properties,
        debug_property_handler,
        0,
        0
    );
#endif

}

CONFIG_INT( "debug.timed-dump",        timed_dump, 0 );

//~ CONFIG_INT( "debug.dump_prop", dump_prop, 0 );
//~ CONFIG_INT( "debug.dumpaddr", dump_addr, 0 );
//~ CONFIG_INT( "debug.dumplen", dump_len, 0 );

/*
struct bmp_file_t * logo = (void*) -1;
void load_logo()
{
    if (logo == (void*) -1)
        logo = bmp_load("ML/DOC/logo.bmp",0);
}
void show_logo()
{
    load_logo();
    if ((int)logo > 0)
    {
        kill_flicker(); msleep(100);
        bmp_draw_scaled_ex(logo, 360 - logo->width/2, 240 - logo->height/2, logo->width, logo->height, 0, 0);
    }
}*/

// initialization done AFTER reading the config file,
// but BEFORE starting ML tasks
void
debug_init_stuff( void )
{
    //~ set_pic_quality(PICQ_RAW);

    #ifdef CONFIG_WB_WORKAROUND
    if (is_movie_mode())
    {
        extern void restore_kelvin_wb(); /* movtweaks.c */
        restore_kelvin_wb();
    }
    #endif

    #ifdef CONFIG_5D3
    _card_tweaks();
    #endif
}

TASK_CREATE( "debug_task", debug_loop_task, 0, 0x1e, 0x2000 );


#ifdef CONFIG_INTERMEDIATE_ISO_INTERCEPT_SCROLLWHEEL
    #ifndef FEATURE_EXPO_ISO
    #error This requires FEATURE_EXPO_ISO.
    #endif

int iso_intercept = 1;

void iso_adj(int prev_iso, int sign)
{
    if (sign)
    {
        lens_info.raw_iso = prev_iso;
        iso_intercept = 0;
        iso_toggle(0, sign);
        if (lens_info.iso > 6400) lens_set_rawiso(0);
        iso_intercept = 1;
    }
}

int iso_adj_flag = 0;
int iso_adj_old = 0;
int iso_adj_sign = 0;

void iso_adj_task(void* unused)
{
    TASK_LOOP
    {
        msleep(20);
        if (iso_adj_flag)
        {
            iso_adj_flag = 0;
            iso_adj(iso_adj_old, iso_adj_sign);
            lens_display_set_dirty();
        }
    }
}

TASK_CREATE("iso_adj_task", iso_adj_task, 0, 0x1a, 0);

PROP_HANDLER(PROP_ISO)
{
    static unsigned int prev_iso = 0;
    if (!prev_iso) prev_iso = lens_info.raw_iso;

    if (iso_intercept && ISO_ADJUSTMENT_ACTIVE && lv && lv_disp_mode == 0 && is_movie_mode())
    {
        if ((prev_iso && buf[0] && prev_iso < buf[0]) || // 100 -> 200 => +
            (prev_iso >= 112 && buf[0] == 0)) // 3200+ -> auto => +
        {
            //~ bmp_printf(FONT_LARGE, 50, 50, "[%d] ISO+", k++);
            iso_adj_old = prev_iso;
            iso_adj_sign = 1;
            iso_adj_flag = 1;
        }
        else if ((prev_iso && buf[0] && prev_iso > buf[0]) || // 200 -> 100 => -
            (prev_iso <= 88 && buf[0] == 0)) // 400- -> auto => -
        {
            //~ bmp_printf(FONT_LARGE, 50, 50, "[%d] ISO-", k++);
            iso_adj_old = prev_iso;
            iso_adj_sign = -1;
            iso_adj_flag = 1;
        }
    }
    prev_iso = buf[0];
}

#endif

#ifdef CONFIG_RESTORE_AFTER_FORMAT

static int keep_ml_after_format = 1;

static void HijackFormatDialogBox()
{
    if (MEM(DIALOG_MnCardFormatBegin) == 0) return;
    struct gui_task * current = gui_task_list.current;
    struct dialog * dialog = current->priv;
    if (dialog && !streq(dialog->type, "DIALOG")) return;

    if (keep_ml_after_format)
        dialog_set_property_str(dialog, 4, "Format card, keep ML " FORMAT_BTN_NAME);
    else
        dialog_set_property_str(dialog, 4, "Format card, remove ML " FORMAT_BTN_NAME);
    dialog_redraw(dialog);
}

static void HijackCurrentDialogBox(int string_id, char* msg)
{
    struct gui_task * current = gui_task_list.current;
    struct dialog * dialog = current->priv;
    if (dialog && !streq(dialog->type, "DIALOG")) return;
    dialog_set_property_str(dialog, string_id, msg);
    dialog_redraw(dialog);
}

int handle_keep_ml_after_format_toggle(struct event * event)
{
    if (event->param == FORMAT_BTN && MENU_MODE && MEM(DIALOG_MnCardFormatBegin))
    {
        keep_ml_after_format = !keep_ml_after_format;
        fake_simple_button(MLEV_HIJACK_FORMAT_DIALOG_BOX);
        return 0;
    }
    
    return 1;
}

/**
 * for testing dialogs and string IDs
 */

static void HijackDialogBox()
{
    struct gui_task * current = gui_task_list.current;
    struct dialog * dialog = current->priv;
    if (dialog && !streq(dialog->type, "DIALOG")) return;
    int i;
    for (i = 0; i<255; i++) {
            char s[30];
            snprintf(s, sizeof(s), "%d", i);
            dialog_set_property_str(dialog, i, s);
    }
    dialog_redraw(dialog);
}

struct tmp_file {
    char name[50];
    void* buf;
    int size;
    int sig;
};

static struct tmp_file * tmp_files = 0;
static int tmp_file_index = 0;
static void* tmp_buffer = 0;
static void* tmp_buffer_ptr = 0;
#define TMP_MAX_BUF_SIZE 15000000

static int TmpMem_Init()
{
    ASSERT(!tmp_buffer);
    ASSERT(!tmp_files);
    static int retries = 0;
    tmp_file_index = 0;
    if (!tmp_files) tmp_files = malloc(200 * sizeof(struct tmp_file));
    if (!tmp_files)
    {
        retries++;
        HijackCurrentDialogBox(4,
            retries > 2 ? "Restart your camera (malloc error)." :
                          "Format: malloc error :("
            );
        beep();
        msleep(2000);
        return 0;
    }

    if (!tmp_buffer) tmp_buffer = (void*)fio_malloc(TMP_MAX_BUF_SIZE);
    if (!tmp_buffer)
    {
        retries++;
        HijackCurrentDialogBox(4,
            retries > 2 ? "Restart your camera (fio_malloc err)." :
                          "Format: fio_malloc error, retrying..."
        );
        beep();
        msleep(2000);
        free(tmp_files); tmp_files = 0;
        return 0;
    }

    retries = 0;
    tmp_buffer_ptr = tmp_buffer;

    return 1;
}

static void TmpMem_Done()
{
    free(tmp_files); tmp_files = 0;
    fio_free(tmp_buffer); tmp_buffer = 0;
}

static void TmpMem_UpdateSizeDisplay(int counting)
{
    int size = tmp_buffer_ptr - tmp_buffer;
    int size_mb = size * 10 / 1024 / 1024;

    char msg[100];
    snprintf(msg, sizeof(msg), "Format       (ML size: %s%d.%d MB%s)", counting ? "> " : "", size_mb/10, size_mb%10, counting ? "..." : "");
    HijackCurrentDialogBox(3, msg);
}

static void TmpMem_AddFile(char* filename)
{
    if (!tmp_buffer) return;
    if (!tmp_buffer_ptr) return;

    int filesize = FIO_GetFileSize_direct(filename);
    if (filesize == -1) return;
    if (tmp_file_index >= 200) return;
    if (tmp_buffer_ptr + filesize + 10 >= tmp_buffer + TMP_MAX_BUF_SIZE) return;
    
    /* don't add the same file twice */
    for (int i = 0; i < tmp_file_index; i++)
        if (streq(tmp_files[i].name, filename))
            return;

    read_file(filename, tmp_buffer_ptr, filesize);
    snprintf(tmp_files[tmp_file_index].name, 50, "%s", filename);
    tmp_files[tmp_file_index].buf = tmp_buffer_ptr;
    tmp_files[tmp_file_index].size = filesize;
    tmp_files[tmp_file_index].sig = compute_signature(tmp_buffer_ptr, filesize/4);
    tmp_file_index++;
    tmp_buffer_ptr += ALIGN32SUP(filesize);

    /* no not update on every file, else it takes too long (90% of time updating display) */
    static int aux = 0;
    if(should_run_polling_action(500, &aux))
    {
        char msg[100];

        snprintf(msg, sizeof(msg), "Reading %s...", filename, tmp_buffer_ptr);
        HijackCurrentDialogBox(4, msg);
        TmpMem_UpdateSizeDisplay(1);
    }
}

static void CopyMLDirectoryToRAM_BeforeFormat(char* dir, int (*is_valid_filename)(char*), int recursive_levels)
{
    struct fio_file file;
    struct fio_dirent * dirent = FIO_FindFirstEx( dir, &file );
    if( IS_ERROR(dirent) )
        return;

    do {
        if (file.name[0] == '.' || file.name[0] == '_') continue;
        if (file.mode & ATTR_DIRECTORY)
        {
            if (recursive_levels > 0)
            {
                char new_dir[0x80];
                snprintf(new_dir, sizeof(new_dir), "%s%s/", dir, file.name);
                CopyMLDirectoryToRAM_BeforeFormat(new_dir, is_valid_filename, recursive_levels-1);
            }
            continue; // is a directory
        }
        
        if (is_valid_filename && !is_valid_filename(file.name))
        {
            continue;
        }

        char fn[0x80];
        snprintf(fn, sizeof(fn), "%s%s", dir, file.name);
        TmpMem_AddFile(fn);

    } while( FIO_FindNextEx( dirent, &file ) == 0);
    FIO_FindClose(dirent);
}

static int is_valid_fir_filename(char* filename)
{
    int n = strlen(filename);
    if ((n > 4) && (streq(filename + n - 4, ".FIR") || streq(filename + n - 4, ".fir")))
        return 1;
    return 0;
}

static int is_valid_log_filename(char* filename)
{
    int n = strlen(filename);
    if ((n > 4) && (streq(filename + n - 4, ".LOG") || streq(filename + n - 4, ".log")))
        return 1;
    return 0;
}

static void CopyMLFilesToRAM_BeforeFormat()
{
    /* this is the most important file, read it first */
    TmpMem_AddFile("AUTOEXEC.BIN");
    
    /* some important subdirectories from ML/ */
    CopyMLDirectoryToRAM_BeforeFormat("ML/FONTS/", 0, 0);
    CopyMLDirectoryToRAM_BeforeFormat("ML/MODULES/", 0, 0);
    CopyMLDirectoryToRAM_BeforeFormat("ML/SETTINGS/", 0, 1);

    /* FIR files from root dir */
    CopyMLDirectoryToRAM_BeforeFormat("", is_valid_fir_filename, 0);
    
    /* everything else from ML dir */
    CopyMLDirectoryToRAM_BeforeFormat("ML/", 0, 2);
    
    /* and, if we still have free space, also keep the LOG files from root dir */
    CopyMLDirectoryToRAM_BeforeFormat("", is_valid_log_filename, 0);
    
    /* restore Toshiba FlashAir files, if any */
    /* (normally, formatting this card from camera disables wifi operation) */
    /* (not sure which of those are strictly needed) */
    CopyMLDirectoryToRAM_BeforeFormat("B:/SD_WLAN/", 0, 0);
    CopyMLDirectoryToRAM_BeforeFormat("B:/GUPIXINF/", 0, 1);
    TmpMem_AddFile("B:/DCIM/100__TSB/FA000001.JPG");

    TmpMem_UpdateSizeDisplay(0);
}

// check if autoexec.bin is present on the card
static int check_autoexec()
{
    return is_file("AUTOEXEC.BIN");
}

static void CopyMLFilesBack_AfterFormat()
{
    int i;
    char msg[100];
    int aux = 0;
    for (i = 0; i < tmp_file_index; i++)
    {
        if(should_run_polling_action(500, &aux))
        {
            snprintf(msg, sizeof(msg), "Restoring %s...", tmp_files[i].name);
            HijackCurrentDialogBox(FORMAT_STR_LOC, msg);
        }
        save_mem_to_file(tmp_files[i].buf, tmp_files[i].size, tmp_files[i].name);
        int sig = compute_signature(tmp_files[i].buf, tmp_files[i].size/4);
        if (sig != tmp_files[i].sig)
        {
            snprintf(msg, sizeof(msg), "Could not restore %s :(", tmp_files[i].name);
            HijackCurrentDialogBox(FORMAT_STR_LOC, msg);
            msleep(2000);
            FIO_RemoveFile(tmp_files[i].name);
            if (i <= 1) return;
            //else: if it copies AUTOEXEC.BIN and fonts, ignore the error, it's safe to run
        }
    }

    /* make sure we don't enable bootflag when there is no autoexec.bin (anymore) */
    if(check_autoexec())
    {
        HijackCurrentDialogBox(FORMAT_STR_LOC, "Writing bootflags...");
        
        extern int bootflag_write_bootblock(void);
        if (!bootflag_write_bootblock())
        {
            beep_times(3);
            NotifyBox(5000, "Bootflags not written, use EosCard");
        }
    }

    HijackCurrentDialogBox(FORMAT_STR_LOC, "Magic Lantern restored :)");
    msleep(2000);
}

static void restart_after_format()
{
    /* restart the camera after formatting */
    HijackCurrentDialogBox(FORMAT_STR_LOC, "Restarting camera...");
    msleep(1000);
    
    int reboot = 0;
    prop_request_change(PROP_REBOOT, &reboot, 4);
}

static void HijackFormatDialogBox_main()
{
    if (!MENU_MODE) return;
    if (MEM(DIALOG_MnCardFormatBegin) == 0) return;
    // at this point, Format dialog box is active
    
    #ifdef CONFIG_DUAL_SLOT
    int ml_on_cf = (get_ml_card()->drive_letter[0] == 'A');
    if (ml_on_cf != FORMATTING_CF_CARD)
    {
        /* we are not formatting the ML card, no need to restore anything */
        return;
    }
    #endif

    // make sure we have something to restore :)
    if (!check_autoexec()) return;

    gui_uilock(UILOCK_EVERYTHING);
    
    while (!TmpMem_Init())  /* may fail because of not enough memory */
        msleep(100);

    // before user attempts to do something, copy ML files to RAM
    CopyMLFilesToRAM_BeforeFormat();
    gui_uilock(UILOCK_NONE);

    // all files copied, we can change the message in the format box and let the user know what's going on
    fake_simple_button(MLEV_HIJACK_FORMAT_DIALOG_BOX);

    // waiting to exit the format dialog somehow
    while (MEM(DIALOG_MnCardFormatBegin))
        msleep(200);

    // and maybe to finish formatting the card
    while (MEM(DIALOG_MnCardFormatExecute))
        msleep(50);

    // card was formatted (autoexec no longer there) => restore ML
    if (keep_ml_after_format && !check_autoexec())
    {
        gui_uilock(UILOCK_EVERYTHING);
        CopyMLFilesBack_AfterFormat();
        TmpMem_Done();
        restart_after_format();
        /* needed? */
        gui_uilock(UILOCK_NONE);
    }
    else
    {
        TmpMem_Done();
    }
}
#endif

void debug_menu_init()
{
#ifdef CONFIG_5D4_133
    rawphoto_log_sem = create_named_semaphore("rawphoto_log", SEM_CREATE_UNLOCKED);
    if ((uintptr_t)rawphoto_log_sem & 1)
        rawphoto_log_sem = NULL;
#endif
    #ifdef FEATURE_LV_DISPLAY_PRESETS
    extern struct menu_entry livev_cfg_menus[];
    menu_add( "Prefs", livev_cfg_menus,  1);
    #endif

    crop_factor_menu_init();
    customize_menu_init();
    menu_add( "Debug", debug_menus, COUNT(debug_menus) );
    
    #ifdef FEATURE_SHOW_FREE_MEMORY
    mem_menu_init();
    #endif
    
    movie_tweak_menu_init();
}

static MENU_SELECT_FUNC(gui_events_toggle)
{
    gui_events_show = !gui_events_show;

    if (gui_events_show) {
        console_show();
    } else {
        console_hide();
    }
}

void spy_event(struct event *event)
{
    if (!gui_events_show)
        return;

    if (event == NULL)
    {
        printf("Event NULL\n");
    }
    else
    {
        printf("Event param: %8x arg: %8x ", event->param, event->arg);
        if (event->obj == NULL)
        {
            printf(" obj:     NULL\n");
        }
        else
        {
            if ((int)event->obj & 0xf0000000)
            { // Old code avoids deref of these pointers.
              // There is no comment to explain why.  Possibly because if
              // they're an address, it would be in ROM?
                printf(" obj: %8x\n", event->obj);
            }
            else
            { // normal DryOS event
                // Old cams expect event->obj to be a valid pointer, but
                // it is not always on new cams.  Possibly, it wasn't always
                // on old cams...  but they don't crash on pointer derefs
                // to low memory locations.

                if ((int)event->obj < 0x4000)
                { // unpleasant hack, assume these are not valid pointers
                    printf(" obj: %8x\n", event->obj);
                }
                else
                {
                    // FIXME SJE work out what these fields are,
                    // at least enough to make them part of the event
                    // struct and stop doing dirty offsets reads through
                    // event->obj directly.
                    printf("*obj: %8x, %8x, %8x\n",
                           *(int*)(event->obj),
                           *(int*)(event->obj + 4),
                           *(int*)(event->obj + 8));
                }
            }
        }
    }
}

#ifdef CONFIG_5DC
static int halfshutter_pressed;
bool get_halfshutter_pressed() { return halfshutter_pressed; }
#else
bool get_halfshutter_pressed() { return HALFSHUTTER_PRESSED && !dofpreview; }
#endif

static int zoom_in_pressed = 0;
static int zoom_out_pressed = 0;
int get_zoom_out_pressed() { return zoom_out_pressed; }

int handle_buttons_being_held(struct event * event)
{
    // keep track of buttons being pressed
    #ifdef CONFIG_5DC
    if (event->param == BGMT_PRESS_HALFSHUTTER) halfshutter_pressed = 1;
    if (event->param == BGMT_UNPRESS_HALFSHUTTER) halfshutter_pressed = 0;
    #endif
    #ifdef BGMT_UNPRESS_ZOOM_IN
    if (event->param == BGMT_PRESS_ZOOM_IN) {zoom_in_pressed = 1; zoom_out_pressed = 0; }
    if (event->param == BGMT_UNPRESS_ZOOM_IN) {zoom_in_pressed = 0; zoom_out_pressed = 0; }
    #endif
    #ifdef BGMT_PRESS_ZOOM_OUT
    if (event->param == BGMT_PRESS_ZOOM_OUT) { zoom_out_pressed = 1; zoom_in_pressed = 0; }
    if (event->param == BGMT_UNPRESS_ZOOM_OUT) { zoom_out_pressed = 0; zoom_in_pressed = 0; }
    #endif
    
    (void)zoom_in_pressed; /* silence warning */

    return 1;
}

static void turn_on_display(void)
{
    #if defined(CONFIG_DIGIC_45)
    call("TurnOnDisplay");
    #elif defined(CONFIG_NO_DISPLAY_CALLS)
    extern void _turn_on_display(void);
    _turn_on_display();
    #endif
}

static void turn_off_display(void)
{
    #if defined(CONFIG_DIGIC_45)
    call("TurnOffDisplay");
    #elif defined(CONFIG_NO_DISPLAY_CALLS)
    extern void _turn_off_display(void);
    _turn_off_display();
    #endif
}

// those functions seem not to be thread safe
// calling them from gui_main_task seems to sync them with other Canon calls properly
int handle_tricky_canon_calls(struct event *event)
{
    // fake ML events are always negative numbers
    if (event->param >= 0)
        return 1;

    //~ static int k; k++;
    //~ bmp_printf(FONT_LARGE, 50, 50, "[%d] tricky call: %d ", k, event->param); msleep(1000);

    switch (event->param)
    {
        #ifdef CONFIG_RESTORE_AFTER_FORMAT
        case MLEV_HIJACK_FORMAT_DIALOG_BOX:
            HijackFormatDialogBox();
            break;
        #endif
        case MLEV_TURN_ON_DISPLAY:
            if (!DISPLAY_IS_ON)
            {
                turn_on_display();
            }
            break;
        case MLEV_TURN_OFF_DISPLAY:
            if (DISPLAY_IS_ON)
            {
                turn_off_display();
            }
            break;
        /*case MLEV_ChangeHDMIOutputSizeToVGA:
            ChangeHDMIOutputSizeToVGA();
            break;*/
        case MLEV_LCD_SENSOR_START:
            #ifdef CONFIG_LCD_SENSOR
            DispSensorStart();
            #endif
            break;
        case MLEV_REDRAW:
            _redraw_do();   /* todo: move in gui-common.c */
            break;
    }
    
    return 1;
}

// engio functions may fail and lock the camera
void EngDrvOut(uint32_t reg, uint32_t value)
{
    if (ml_shutdown_requested) return;
#if defined(CONFIG_200D)
    // 200D doesn't seem to do this check.  Compare ConnectWriteEDmac() on 70D,
    // where it calls into ff2bc3cc(), passing some channel info ptr.  That func
    // only returns the val if the LCLK bit is set.
    //
    // On 200D, no check.  And EngDrvOut() is inlined.

    // I've left the default for unknown cams to do the read from 0xc040_0008.
    // The c000_0000 region is still mapped, so it should still be safe.
    // And if they do need the read to have 2 bit set, no write occurs if
    // the device is missing (probably?).

    // Most likely, all D678X cams don't want this read.
#else // Digic 45 (3?)
    if (!(MEM(0xC0400008) & 0x2)) return; // this routine requires LCLK enabled
#endif
    _EngDrvOut(reg, value);
}

void engio_write(uint32_t* reg_list)
{
    if (!(MEM(0xC0400008) & 0x2)) return; // this routine requires LCLK enabled
    _engio_write(reg_list);
}
