/**
 * MagicLantern GuiMainTask override
 * This was previously camera-specific
 **/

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

#include <gui.h>

#include <dryos.h>
#include <property.h>
#include <bmp.h>
#include <config.h>
#include <consts.h>
#include <lens.h>
#include <config-defines.h>
#include <boot-hack.h>
#include <menu.h>

/**
 * Supported cameras [E] Means it's enabled
 * [E] 1100D: counter_0x0c <-> msg_queue_0x30
 * [E] 600D : counter_0x0c <-> msg_queue_0x30
 * [E] 60D  : counter_0x0c <-> msg_queue_0x30
 * [E] 650D : counter_0x0c <-> msg_queue_0x30
 * [E] EOSM : counter_0x0c <-> msg_queue_0x30
 * [E] 700D : counter_0x0c <-> msg_queue_0x30
 * [E] 100D : counter_0x0c <-> msg_queue_0x30
 * [E] 5D3  : counter_0x0c <-> msg_queue_0x30
 * [E] 6D   : counter_0x0c <-> msg_queue_0x30
 */

/**
 * Easy to support cameras
 * [E] 550D : counter_0x04 <-> msg_queue_0x38
 * [D] 7D   : counter_0x04 <-> msg_queue_0x38
 */

/**
 * Unsupported cameras for now
 * 5D2  : counter_0x04 <-> msg_queue_0x34
 * 50D  : counter_0x04 <-> msg_queue_0x34
 * 500D : counter_0x04 <-> msg_queue_0x34
 */

struct semaphore * gui_sem;

// return 0 if you want to block this event
static int handle_buttons(struct event * event)
{
    ASSERT(event->type == 0)

    if (event->type != 0) return 1; // only handle events with type=0 (buttons)
    if (handle_common_events_startup(event) == 0) return 0;
    extern int ml_started;
    if (!ml_started) return 1;

// SJE Want to log button presses?  Uncomment the following line
//    DryosDebugMsg(0,15,"event: %08x", event->param);
    if (handle_common_events_by_feature(event) == 0) return 0;

    return 1;
}

/** TODO: rename stuff in this structure, don't use camera names maybe?
 * Other possibility, move in-structure offset to platform dir and define
 * per camera. */
struct gui_main_struct {
  void *          obj;                     // off_0x00;
  uint32_t        counter_550d;
  uint32_t        off_0x08;
  uint32_t        counter;                 // off_0x0c;
  uint32_t        off_0x10;
  uint32_t        off_0x14;
  struct msg_queue *    msg_queue_m50;     // off_0x18;
  struct msg_queue *    msg_queue_eosr;    // off_0x1C;
  uint32_t        off_0x20;
  uint32_t        off_0x24;
  uint32_t        off_0x28;
  uint32_t        off_0x2c;
  struct msg_queue *    msg_queue;         // off_0x30;
  struct msg_queue *    off_0x34;          // off_0x34;
  struct msg_queue *    msg_queue_550d;    // off_0x38;
  uint32_t        off_0x3c;
};

extern struct gui_main_struct gui_main_struct;

/* SHOOT05-R26R: 5D4 read-only GUI event flight recorder.
 * No event suppression or Canon input changes.
 */
#ifdef CONFIG_5D4
int gd5d4_r26r_arm = 0;
volatile unsigned int gd5d4_r26r_count = 0;
volatile unsigned int gd5d4_r26r_type[8];
volatile unsigned int gd5d4_r26r_param[8];
volatile unsigned int gd5d4_r26r_arg[8];

/* R26S: 0=not frozen, 1=closed before
 * dispatch, 2=closed during dispatch.
 */
volatile unsigned int gd5d4_r26s_freeze_reason = 0;

/* R26T: secondary GUI trace, no input interception. */
volatile unsigned int gd5d4_r26t_signal_count = 0;
volatile unsigned int gd5d4_r26t_signal_type[8];
volatile unsigned int gd5d4_r26t_signal_param[8];
volatile unsigned int gd5d4_r26t_signal_arg[8];
volatile unsigned int gd5d4_r26t_noise_count = 0;
volatile unsigned int gd5d4_r26t_noise_arg = 0;

static void gd5d4_r26s_check_close(void)
{
    if (gd5d4_r26r_arm &&
        gd5d4_r26r_count != 0 &&
        !gui_menu_shown())
    {
        gd5d4_r26s_freeze_reason = 2;
        gd5d4_r26r_arm = 0;
    }
}

#endif



#ifdef CONFIG_5D4
/*
 * R27C: sequence observer at GUI queue receive.
 * Record first four matching events after explicit arm.
 * No event rewriting, filtering or consumption.
 */
static volatile unsigned int r27c_enabled = 0;

volatile unsigned int r27c_seen = 0;
volatile unsigned int r27c_c47 = 0;
volatile unsigned int r27c_c61 = 0;
volatile unsigned int r27c_c4e = 0;
volatile unsigned int r27c_c4f = 0;
volatile unsigned int r27c_c32 = 0;

volatile unsigned int r27c_type[4];
volatile unsigned int r27c_param[4];
volatile unsigned int r27c_arg[4];
volatile unsigned int r27c_half[4];
volatile unsigned int r27c_time[4];

void gd5d4_r27c_reset(void)
{
    r27c_enabled = 1;
    r27c_seen = 0;
    r27c_c47 = 0;
    r27c_c61 = 0;
    r27c_c4e = 0;
    r27c_c4f = 0;
    r27c_c32 = 0;
}

static void gd5d4_r27c_track(struct event *event)
{
    if (!r27c_enabled || !event)
        return;

    unsigned int type = (unsigned int)event->type;
    unsigned int param = (unsigned int)event->param;
    unsigned int arg = (unsigned int)event->arg;
    int match = 0;

    if (type == 0 && param == 0x4e)
    {
        r27c_c4e++;
        match = 1;
    }
    else if (type == 0 && param == 0x4f)
    {
        r27c_c4f++;
        match = 1;
    }
    else if (type == 0 && param == 0x47)
    {
        r27c_c47++;
        match = 1;
    }
    else if (type == 0 &&
             param == 0x61 && arg == 0x18)
    {
        r27c_c61++;
        match = 1;
    }
    else if (type == 2 && param == 0x32)
    {
        r27c_c32++;
        match = 1;
    }

    if (!match)
        return;

    unsigned int idx = r27c_seen;

    if (idx < 4)
    {
        r27c_type[idx] = type;
        r27c_param[idx] = param;
        r27c_arg[idx] = arg;
        r27c_half[idx] =
            HALFSHUTTER_PRESSED ? 1U : 0U;
        r27c_time[idx] =
            (unsigned int)get_ms_clock();
    }

    /* Publish record count after fields. */
    r27c_seen = idx + 1;
}
#endif

void ml_gui_main_task()
{
    struct event * event = NULL;
    int index = 0;
    void* funcs[GMT_NFUNCS];
    memcpy(funcs, (void*)GMT_FUNCTABLE, 4*GMT_NFUNCS);

    gui_init_end(); // no params?

    while(1)
    {
        #if defined(CONFIG_550D) || defined(CONFIG_7D)
        msg_queue_receive(gui_main_struct.msg_queue_550d, &event, 0);
        gui_main_struct.counter_550d--;
        #elif defined(CONFIG_R) || defined(CONFIG_RP) || defined(CONFIG_850D) || defined (CONFIG_R5) || defined(CONFIG_SX70) || defined(CONFIG_M6II)
        msg_queue_receive(gui_main_struct.msg_queue_eosr, &event, 0);
        gui_main_struct.counter_550d--;
        #elif defined(CONFIG_M50) || defined(CONFIG_SX740)
        msg_queue_receive(gui_main_struct.msg_queue_m50, &event, 0);
        gui_main_struct.counter_550d--;
        #else
        msg_queue_receive(gui_main_struct.msg_queue, &event, 0);
        gui_main_struct.counter--;
        #endif

        if (event == NULL) {
            continue;
        }


#ifdef CONFIG_5D4
        /* R26R: record only while armed and ML owns menu.
         * Freeze capture on the first event outside ML menu.
         */
        {
            static int r26r_was_armed = 0;

            if (gd5d4_r26r_arm)
            {
                if (!r26r_was_armed)
                {
                    gd5d4_r26r_count = 0;
                    gd5d4_r26s_freeze_reason = 0;
                    gd5d4_r26t_signal_count = 0;
                    gd5d4_r26t_noise_count = 0;
                    gd5d4_r26t_noise_arg = 0;
                    r26r_was_armed = 1;
                }

                if (gui_menu_shown())
                {
                    unsigned int n = gd5d4_r26r_count;
                    unsigned int slot = n & 7U;

                    gd5d4_r26r_type[slot] =
                        (unsigned int)event->type;
                    gd5d4_r26r_param[slot] =
                        (unsigned int)event->param;
                    gd5d4_r26r_arg[slot] =
                        (unsigned int)event->arg;

                    gd5d4_r26r_count = n + 1U;

                    /* Preserve every event in the original
                     * R26R ring. This second ring only reduces
                     * repetitive type4/param0 traffic.
                     */
                    if (event->type == 4 &&
                        event->param == 0)
                    {
                        gd5d4_r26t_noise_count++;
                        gd5d4_r26t_noise_arg =
                            (unsigned int)event->arg;
                    }
                    else
                    {
                        unsigned int sn =
                            gd5d4_r26t_signal_count;
                        unsigned int ss = sn & 7U;

                        gd5d4_r26t_signal_type[ss] =
                            (unsigned int)event->type;
                        gd5d4_r26t_signal_param[ss] =
                            (unsigned int)event->param;
                        gd5d4_r26t_signal_arg[ss] =
                            (unsigned int)event->arg;

                        gd5d4_r26t_signal_count =
                            sn + 1U;
                    }
                }
                else if (gd5d4_r26r_count != 0)
                {
                    gd5d4_r26s_freeze_reason = 1;
                    gd5d4_r26r_arm = 0;
                    r26r_was_armed = 0;
                }
            }
            else
            {
                r26r_was_armed = 0;
            }
        }
#endif

#ifdef CONFIG_5D4
        gd5d4_r27c_track(event);
#endif
        index = event->type;

        if (!magic_is_off())
        {

            if (event->type == 0)
            {
                if (handle_buttons(event) == 0) { // ML button/event handler
#ifdef CONFIG_5D4
                    gd5d4_r26s_check_close();
#endif
                    continue;
                }
            }
            else
            {
                if (handle_other_events(event) == 0) {
#ifdef CONFIG_5D4
                    gd5d4_r26s_check_close();
#endif
                    continue;
                }
            }
        }

        if (IS_FAKE(event)) {
           event->arg = 0;      /* do not pass the "fake" flag to Canon code */
        }

        if (event->type == 0 && event->param < 0) {
            continue;           /* do not pass internal ML events to Canon code */
        }

        if ((index >= GMT_NFUNCS) || (index < 0)) {
            continue;
        }

        void(*f)(struct event *) = funcs[index];
        if (f != NULL)
            f(event);

#ifdef CONFIG_5D4
        gd5d4_r26s_check_close();
#endif
    }
}

TASK_OVERRIDE( gui_main_task, ml_gui_main_task);
