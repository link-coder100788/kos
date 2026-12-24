/*
 * QEMU display for a web page (-display web), for builds made with
 * Emscripten: the guest's screen goes to a <canvas>, and the page's mouse
 * and keyboard come back as input events. Written for KOS's browser demo
 * (tools/web in the KOS repository).
 *
 * QEMU runs on a worker thread (Emscripten's PROXY_TO_PTHREAD), and the
 * page's JavaScript on the browser's main thread. Wasm memory is shared
 * between them, so they talk through `WebShared`, a struct both read and
 * write directly, without calls across threads:
 *
 * - Screen: each update is converted (by pixman) into `rgba`, a copy of
 *   the screen in the byte order a canvas ImageData wants, and
 *   `generation` goes up. The page polls it on every animation frame and
 *   copies the picture when it changed.
 * - Input: the page writes events into a ring and moves `in_head`; the
 *   display's refresh (every 30 ms, on QEMU's main loop) takes them and
 *   moves `in_tail`. One writer for each index.
 *
 * At startup the display tells the page where `WebShared` is by calling
 * Module.kosWebAttach(address) on the main thread.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/atomic.h"
#include "qemu/module.h"
#include "ui/console.h"
#include "ui/input.h"
#include "ui/surface.h"
#include <emscripten.h>
#include <emscripten/threading.h>

/* Input events the page sends. */
enum {
    WEB_EV_MOVE = 1,    /* a = x, b = y, in screen pixels */
    WEB_EV_BUTTON = 2,  /* a = button (InputButton), b = down */
    WEB_EV_KEY = 3,     /* a = Linux evdev key code, b = down */
};

#define WEB_RING 256    /* events; a power of two */

/*
 * Shared with the page's JavaScript, which reads it as 32-bit words: keep
 * it to uint32_t fields and in step with tools/web/kos-web.js.
 */
typedef struct WebShared {
    uint32_t magic;         /* 0x4b4f5357, "KOSW" */
    uint32_t generation;    /* bumped after `rgba` changes (or the size) */
    uint32_t width;
    uint32_t height;
    uint32_t rgba;          /* address of width * height * 4 bytes */
    uint32_t in_head;       /* written by the page */
    uint32_t in_tail;       /* written here */
    uint32_t ring_size;
    int32_t events[WEB_RING][3];
} WebShared;

static WebShared shared = { .magic = 0x4b4f5357, .ring_size = WEB_RING };
static DisplayChangeListener dcl;
static DisplaySurface *surface;
static pixman_image_t *rgba_image;
static uint8_t *rgba;
static bool dirty;

/* Copies part of the guest's screen into `rgba`, converting the format. */
static void web_copy(int x, int y, int w, int h)
{
    if (!surface || !rgba_image) {
        return;
    }
    pixman_image_composite(PIXMAN_OP_SRC, surface->image, NULL, rgba_image,
                           x, y, 0, 0, x, y, w, h);
    dirty = true;
}

static void web_gfx_update(DisplayChangeListener *l, int x, int y, int w, int h)
{
    web_copy(x, y, w, h);
}

static void web_gfx_switch(DisplayChangeListener *l, DisplaySurface *new_surface)
{
    surface = new_surface;
    if (rgba_image) {
        pixman_image_unref(rgba_image);
        rgba_image = NULL;
    }
    g_free(rgba);
    rgba = NULL;
    if (!surface) {
        return;
    }
    int w = surface_width(surface), h = surface_height(surface);
    rgba = g_malloc0((size_t)w * h * 4);
    /* a8b8g8r8 is R, G, B, A in memory on a little-endian host: canvas order. */
    rgba_image = pixman_image_create_bits(PIXMAN_a8b8g8r8, w, h, (uint32_t *)rgba, w * 4);
    qatomic_set(&shared.width, w);
    qatomic_set(&shared.height, h);
    qatomic_set(&shared.rgba, (uint32_t)(uintptr_t)rgba);
    web_copy(0, 0, w, h);
}

/* Applies the input events the page has queued. */
static void web_take_input(void)
{
    QemuConsole *con = dcl.con;
    uint32_t head = qatomic_load_acquire(&shared.in_head);
    uint32_t tail = shared.in_tail;
    bool any = false;

    while (tail != head) {
        int32_t *ev = shared.events[tail % WEB_RING];
        switch (ev[0]) {
        case WEB_EV_MOVE:
            if (surface) {
                qemu_input_queue_abs(con, INPUT_AXIS_X, ev[1], 0, surface_width(surface));
                qemu_input_queue_abs(con, INPUT_AXIS_Y, ev[2], 0, surface_height(surface));
                any = true;
            }
            break;
        case WEB_EV_BUTTON:
            if (ev[1] >= 0 && ev[1] < INPUT_BUTTON__MAX) {
                qemu_input_queue_btn(con, ev[1], ev[2] != 0);
                any = true;
            }
            break;
        case WEB_EV_KEY:
            /* Sends (and syncs) the key event itself. */
            if (ev[1] > 0) {
                qemu_input_event_send_key_linux(con, ev[1], ev[2] != 0);
            }
            break;
        }
        tail++;
    }
    qatomic_store_release(&shared.in_tail, tail);
    if (any) {
        qemu_input_event_sync();
    }
}

static void web_refresh(DisplayChangeListener *l)
{
    web_take_input();
    qemu_console_hw_update(l->con);
    if (dirty) {
        dirty = false;
        qatomic_store_release(&shared.generation, shared.generation + 1);
    }
}

static const DisplayChangeListenerOps web_ops = {
    .dpy_name = "web",
    .dpy_refresh = web_refresh,
    .dpy_gfx_update = web_gfx_update,
    .dpy_gfx_switch = web_gfx_switch,
};

static void web_display_init(DisplayState *ds, DisplayOptions *opts)
{
    qemu_console_register_listener(qemu_console_lookup_default(), &dcl, &web_ops);
    MAIN_THREAD_ASYNC_EM_ASM({
        if (Module.kosWebAttach) {
            Module.kosWebAttach($0);
        }
    }, (uint32_t)(uintptr_t)&shared);
}

static QemuDisplay qemu_display_web = {
    .type = DISPLAY_TYPE_WEB,
    .init = web_display_init,
};

static void register_web(void)
{
    qemu_display_register(&qemu_display_web);
}

type_init(register_web);
