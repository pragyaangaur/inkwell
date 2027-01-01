/* eink.h: the display and input layer of Inkwell, our own Kindle userspace.
 * /dev/fb0 with the Lab126 EPDC refresh ioctl, TrueType text through
 * stb_truetype with a glyph cache, the Inkwell typefaces, and queued touch
 * and power button events. Include it once. */
#ifndef EINK_H
#define EINK_H
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <sys/socket.h>
#include <linux/netlink.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"
#include "board.h"

/* ---- framebuffer and refresh -------------------------------------------- */

struct mxcfb_rect { unsigned top, left, width, height; };
/* The PW3's Lab126 layout, _IOW('F', 0x2E, 72 bytes). Its kernel rejects 76. */
struct mxcfb_update_data {
    struct mxcfb_rect region;
    unsigned waveform, mode, marker, hist_bw, hist_gray;
    int temp;
    unsigned flags;
    unsigned alt[7];
};
/* The PW4 kernel takes only 80 bytes, in NXP's order: temp and flags come
 * straight after the marker. In the PW3 order, hist_gray = 2 lands on flags
 * as EPDC_FLAG_FORCE_MONOCHROME and every grey turns black or white. */
struct mxcfb_update_data_pw4 {
    struct mxcfb_rect region;
    unsigned waveform, mode, marker;
    int temp;
    unsigned flags;
    int dither_mode, quant_bit;
    unsigned alt[7];
    unsigned rest[2];
};
#define MXCFB_SEND_UPDATE 0x4048462Eu
#define MXCFB_SEND_UPDATE_PW4 0x4050462Eu
#define MXCFB_WAIT_FOR_UPDATE_COMPLETE 0xC008462Fu
/* Measured on the PW3: A2 190 ms (black and white only), DU 380 ms,
 * GC16 and GL16 660 ms. The size of the region makes no difference.
 * These are the PW3's numbers. The PW4 numbers its waveforms differently
 * (A2 6, GL16 3, REAGL 4), and refresh() translates. Measured there: A2
 * 188 ms, DU 370 ms, GL16 and REAGL 650 ms, GC16 750 ms. */
#define WF_DU 1
#define WF_GC16 2
#define WF_A2 4
#define WF_GL16 5
#define TEMP_AMBIENT 0x1000

#define WF_PW4_REAGL 4

/* The PW4's panel ghosts under partial GC16 and GL16. Amazon turns pages
 * there with REAGL, which cleans up after the previous image without a
 * flash, so partial grey updates use it. Full updates stay GC16. */
static unsigned wf_board(int wf, int full) {
    if (!board_pw4()) return wf;
    if (wf == WF_A2) return 6;
    if (!full && (wf == WF_GC16 || wf == WF_GL16)) return WF_PW4_REAGL;
    return wf == WF_GL16 ? 3 : wf;
}

#define BLACK 0x00
#define WHITE 0xFF

static int fbfd = -1, W, H, PITCH;
static unsigned char *fb;
static unsigned marker;

/* The physical panel and the upright base canvas the UI draws on. On the
 * PW3/PW4 they are the same pixels. The PW2 panel is 758x1024 at 212 ppi, so
 * the UI keeps the 1072x1448 layout used on the 300 ppi boards in a virtual
 * canvas and refresh() scales it down to the panel. Physical coordinates are
 * used only by the EPDC ioctl and the touch panel. */
static unsigned char *panel_fb, *base_fb;
static int panel_pitch, base_pitch;
static int phys_w, phys_h, base_w, base_h;

static void wait_last_update(void);
static int fb_open(void) {
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo f;
    fbfd = open("/dev/fb0", O_RDWR);
    if (fbfd < 0 || ioctl(fbfd, FBIOGET_VSCREENINFO, &v) || ioctl(fbfd, FBIOGET_FSCREENINFO, &f)) return -1;
    /* The PW4 panel is mounted sideways, and upright is rotate 3. Amazon's X
     * server also sets grayscale 2, which inverts the panel (0xFF shows
     * black), and draws inverted to match. We want 0xFF white as on the
     * PW3, which is grayscale 1. The first app after boot sets both and the
     * later apps find them set. */
    if (board_pw4() && (v.rotate != 3 || v.grayscale != 1 || v.bits_per_pixel != 8)) {
        v.rotate = 3;
        v.grayscale = 1;
        v.bits_per_pixel = 8;
        if (ioctl(fbfd, FBIOPUT_VSCREENINFO, &v)) perror("FBIOPUT_VSCREENINFO");
        if (ioctl(fbfd, FBIOGET_VSCREENINFO, &v) || ioctl(fbfd, FBIOGET_FSCREENINFO, &f)) return -1;
    }
    if (v.bits_per_pixel != 8) { fprintf(stderr, "expected 8 bpp, got %u\n", v.bits_per_pixel); return -1; }
    /* The PW2 has no device tree either; its 758x1024 panel tells it apart. */
    board_set_panel_geometry(v.xres, v.yres);
    phys_w = v.xres; phys_h = v.yres; panel_pitch = f.line_length;
    unsigned char *m = mmap(0, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
    if (m == MAP_FAILED) return -1;
    panel_fb = m + v.yoffset * panel_pitch;
    if (board_pw2()) {
        base_w = 1072; base_h = 1448; base_pitch = base_w;
        base_fb = malloc((size_t)base_w * base_h);
        if (!base_fb) return -1;
        memset(base_fb, WHITE, (size_t)base_w * base_h);
        memset(m, WHITE, f.smem_len); /* the EPDC reads whole panel rows */
        W = base_w; H = base_h; PITCH = base_pitch; fb = base_fb;
    } else {
        base_w = phys_w; base_h = phys_h; base_pitch = panel_pitch; base_fb = panel_fb;
        W = phys_w; H = phys_h; PITCH = panel_pitch; fb = base_fb;
    }
    /* leave the panel idle for whichever app draws next */
    static int hooked;
    if (!hooked) { hooked = 1; atexit(wait_last_update); }
    return 0;
}

/* ---- turning the screen ---------------------------------------------------- */

/* For a Kindle held sideways (Books' Orientation). Once screen_turn() has
 * turned the screen, fb, W, H and PITCH are a canvas (turned_fb) with the
 * width and height swapped, so the app draws as usual. refresh() copies
 * what it refreshes onto the upright base canvas a quarter turn round, and
 * touches are turned into the canvas. TURNED_RIGHT is a Kindle turned
 * clockwise: the panel's left edge is the top of the canvas. The panel's own
 * rotation stays as fb_open set it. The Dashboard turns its page its own way. */
enum { UPRIGHT, TURNED_RIGHT, TURNED_LEFT };
static int screen_turned;
static unsigned char *turned_fb;

/* Host tests and code that sets W/H/fb by hand bypass fb_open, so take the
 * geometry as it stands before the first turn or refresh. */
static void ensure_base_geometry(void) {
    if (base_w) return;
    base_w = W; base_h = H; base_pitch = PITCH; base_fb = fb;
    if (!phys_w) { phys_w = W; phys_h = H; }
    if (!panel_pitch) panel_pitch = PITCH;
    if (!panel_fb) panel_fb = fb;
}
static int panel_w(void) { ensure_base_geometry(); return phys_w; }
static int panel_h(void) { ensure_base_geometry(); return phys_h; }

/* Where an upright physical panel point is in the current canvas. */
static void panel_to_canvas(int *x, int *y) {
    ensure_base_geometry();
    int px = *x, py = *y;
    int vx = phys_w == base_w ? px : (int)(((long)px * 2 + 1) * base_w / ((long)phys_w * 2));
    int vy = phys_h == base_h ? py : (int)(((long)py * 2 + 1) * base_h / ((long)phys_h * 2));
    if (vx < 0) vx = 0;
    if (vx >= base_w) vx = base_w - 1;
    if (vy < 0) vy = 0;
    if (vy >= base_h) vy = base_h - 1;
    if (screen_turned == TURNED_RIGHT) { *x = base_h - 1 - vy; *y = vx; }
    else if (screen_turned == TURNED_LEFT) { *x = vy; *y = base_w - 1 - vx; }
    else { *x = vx; *y = vy; }
}

/* Turns the screen. The canvas keeps what was drawn in it before, so the
 * app draws the whole screen again after turning. */
static void screen_turn(int turn) {
    ensure_base_geometry();
    if (turn != UPRIGHT && !turned_fb) {
        turned_fb = malloc((size_t)base_w * base_h);
        if (turned_fb) memset(turned_fb, WHITE, (size_t)base_w * base_h);
        else turn = UPRIGHT;
    }
    screen_turned = turn;
    fb = turn ? turned_fb : base_fb;
    W = turn ? base_h : base_w;
    H = turn ? base_w : base_h;
    PITCH = turn ? W : base_pitch;
}

/* Copies a rectangle of the upright base canvas out of the turned canvas.
 * The rectangle is in upright base coordinates. */
static void canvas_copy(int x, int y, int w, int h) {
    if (!screen_turned || !turned_fb || !base_fb) return;
    for (int vy = y; vy < y + h; vy++)
        for (int vx = x; vx < x + w; vx++) {
            int cx, cy;
            if (screen_turned == TURNED_RIGHT) { cx = base_h - 1 - vy; cy = vx; }
            else { cx = vy; cy = base_w - 1 - vx; }
            base_fb[vy * base_pitch + vx] = turned_fb[cy * PITCH + cx];
        }
}

/* Area-coverage weights for one physical pixel: the source interval is
 * [p*src/dst, (p+1)*src/dst), split over the source pixels it overlaps in
 * units of 1/dst source pixels. Their weights sum to src, so the 2D average
 * divides by src_x * src_y. */
#define AREA_MAX_TAPS 4
struct area_tap { unsigned short i, w; };
struct area_taps { struct area_tap t[AREA_MAX_TAPS]; int n; };
static void area_axis_taps(int p, int src, int dst, struct area_taps *out) {
    int a = p * src, b = (p + 1) * src, n = 0;
    int lo = a / dst, hi = (b - 1) / dst;
    for (int s = lo; s <= hi && n < AREA_MAX_TAPS; s++) {
        int l = a > s * dst ? a : s * dst;
        int r = b < (s + 1) * dst ? b : (s + 1) * dst;
        if (r > l) {
            out->t[n].i = (unsigned short)s;
            out->t[n].w = (unsigned short)(r - l);
            n++;
        }
    }
    out->n = n;
}

/* Scales an upright base-canvas rectangle onto the physical panel. Only the
 * PW2 needs this; each panel pixel averages every source pixel it covers by
 * exact area, preserving thin strokes and the physical size of the 300 ppi
 * layout on the 212 ppi panel. The A2 waveform only writes black and white,
 * so mono updates threshold the average instead of leaving greys. */
static void scale_base_to_panel(int x, int y, int w, int h, int mono) {
    if (!base_fb || !panel_fb || (base_w == phys_w && base_h == phys_h)) return;
    static struct area_taps xtaps[2048];
    unsigned long denom = (unsigned long)base_w * base_h;
    for (int px = x; px < x + w; px++) area_axis_taps(px, base_w, phys_w, &xtaps[px]);
    for (int py = y; py < y + h; py++) {
        struct area_taps ty;
        area_axis_taps(py, base_h, phys_h, &ty);
        unsigned char *dst = panel_fb + py * panel_pitch;
        for (int px = x; px < x + w; px++) {
            const struct area_taps *tx = &xtaps[px];
            unsigned long sum = 0;
            for (int j = 0; j < ty.n; j++) {
                const unsigned char *row = base_fb + ty.t[j].i * base_pitch;
                for (int i = 0; i < tx->n; i++)
                    sum += (unsigned long)row[tx->t[i].i] * tx->t[i].w * ty.t[j].w;
            }
            unsigned v = (unsigned)((sum + denom / 2) / denom);
            dst[px] = (unsigned char)(mono ? (v < 0x80 ? BLACK : WHITE) : v);
        }
    }
}

/* The app's name, for the log (own.log collects every app's stderr). */
static const char *app_name(void) {
    static char name[32];
    if (!name[0]) {
        FILE *f = fopen("/proc/self/comm", "r");
        if (!f || !fgets(name, sizeof name, f)) snprintf(name, sizeof name, "pid %d", (int)getpid());
        if (f) fclose(f);
        name[strcspn(name, "\n")] = 0;
    }
    return name;
}

/* Update markers name an update to the driver, which serves every app. Each
 * app used to count from 1, so home, the app it opened and the next one all
 * reused the same few numbers. Starting from the pid keeps them apart (FBInk
 * does the same). */
static unsigned next_marker(void) {
    if (!marker && board_pw4()) marker = ((unsigned)getpid() & 0xFFFFFu) << 10; /* the PW3 counts from 1, as it always has */
    if (++marker == 0) marker = 1;
    return marker;
}

/* Sends one update and returns its marker, or 0 if the driver refused it.
 * The driver can turn an update away for a moment (powering the panel back
 * up after idling, or its queue full), so a refusal is retried for up to
 * about a second and a half before giving up. A wrong struct (EINVAL) isn't
 * retried, since it never works. */
static unsigned send_update(int x, int y, int w, int h, int wf, int full) {
    for (int tries = 0;; tries++) {
        unsigned mk = next_marker();
        int r;
        if (board_pw4()) {
            struct mxcfb_update_data_pw4 u;
            memset(&u, 0, sizeof u);
            u.region = (struct mxcfb_rect){y, x, w, h};
            u.waveform = wf_board(wf, full);
            /* REAGL only works as a full update: sent as a partial one, the driver
             * leaves some pixels as they were, and the last page shows through.
             * A full REAGL update still doesn't flash. */
            u.mode = full || u.waveform == WF_PW4_REAGL;
            u.marker = mk;
            u.temp = TEMP_AMBIENT;
            r = ioctl(fbfd, MXCFB_SEND_UPDATE_PW4, &u);
        } else {
            struct mxcfb_update_data u;
            memset(&u, 0, sizeof u);
            u.region = (struct mxcfb_rect){y, x, w, h};
            u.waveform = wf;
            u.mode = full;
            u.marker = mk;
            u.hist_bw = WF_DU;
            u.hist_gray = WF_GC16;
            u.temp = TEMP_AMBIENT;
            r = ioctl(fbfd, MXCFB_SEND_UPDATE, &u);
        }
        if (r >= 0) {
            if (tries) fprintf(stderr, "%s: screen update went through after %d retries\n", app_name(), tries);
            return mk;
        }
        int e = errno;
        /* the PW3 never needed retries, so it gives up at once as before */
        if (!board_pw4() || e == EINVAL || e == ENOTTY || e == EFAULT || e == EBADF || tries >= 10) {
            fprintf(stderr, "%s: screen update %dx%d+%d+%d wf %d refused: %s\n", app_name(), w, h, x, y, wf, strerror(e));
            return 0;
        }
        usleep(30000 * (tries + 1));
    }
}

static long mono_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000;
}

/* The last update sent, and when: see wait_last_update. */
static unsigned last_mk;
static long last_mk_ms;

/* Waits until the last update this app sent has reached the panel.
 * The driver copies an update's pixels from the framebuffer when it gets to
 * it, not when it is sent. An update still waiting when the page changes
 * underneath (a pressed button, then a new app drawing its first page)
 * picks up the new pixels, and the big update that follows collides with
 * it and is dropped, though the driver reports it done. A filmed PW4 showed
 * exactly that: home's pressed Books icon turned into Books' blank page,
 * and Books' library never appeared. So: before a big update right after
 * another one, before running another app, and when an app exits. */
static void wait_last_update(void) {
    if (!last_mk || fbfd < 0 || !board_pw4()) return; /* the PW3 never needed it */
    unsigned m[2] = {last_mk, 0};
    ioctl(fbfd, MXCFB_WAIT_FOR_UPDATE_COMPLETE, m);
    last_mk = 0;
}

/* How many screens of partial updates come between full flashes: 6 on the
 * PW4 and 8 on the PW3, or full_refresh_pages = N in linux/display.conf on
 * the Kindle's drive (1 flashes every page). An app can set its own
 * interval in flash_pages (Books' Page flash setting); 0 keeps this one. */
#define DISPLAY_CONF "/mnt/us/linux/display.conf"
static int flash_pages;
static int flash_every(void) {
    static int every;
    if (flash_pages) return flash_pages;
    if (every) return every;
    every = board_pw4() ? 6 : 8;
    FILE *f = fopen(DISPLAY_CONF, "r");
    char line[128];
    int n;
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, " full_refresh_pages = %d", &n) == 1 && n >= 1) every = n > 100 ? 100 : n;
    if (f) fclose(f);
    return every;
}

/* key = yes (or 1) in display.conf; dflt when the key or the file is missing */
static int display_conf_yes(const char *key, int dflt) {
    FILE *f = fopen(DISPLAY_CONF, "r");
    char line[128], k[48], val[16];
    int r = dflt;
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, " %47[a-z_] = %15s", k, val) == 2 && !strcmp(k, key)) r = !strcmp(val, "yes") || !strcmp(val, "1");
    if (f) fclose(f);
    return r;
}

/* refresh_log = yes in display.conf appends one line per screen update to
 * /tmp/refresh.log, so a ghost can be matched to the update that left it:
 * time in ms, app, why, region, waveform asked for -> sent, full or partial.
 * It holds no text from the screen. Past 256 KB it moves to refresh.log.old
 * and starts again, so the two files never pass 512 KB of RAM in /tmp. */
#define REFRESH_LOG "/tmp/refresh.log"
#define REFRESH_LOG_MAX (256 * 1024)
static void refresh_log(const char *why, int x, int y, int w, int h, int wf, int full) {
    static int on = -1;
    if (on < 0) on = display_conf_yes("refresh_log", 0);
    if (!on) return;
    FILE *f = fopen(REFRESH_LOG, "a");
    if (f && fseek(f, 0, SEEK_END) == 0 && ftell(f) >= REFRESH_LOG_MAX) {
        fclose(f);
        rename(REFRESH_LOG, REFRESH_LOG ".old");
        f = fopen(REFRESH_LOG, "a");
    }
    if (!f) return;
    fprintf(f, "%ld %s %s %dx%d+%d+%d wf %d->%u %s\n", mono_ms(), app_name(), why, w, h, x, y, wf,
            wf_board(wf, full), full ? "full" : "partial");
    fclose(f);
}

/* full=1 flashes the panel and clears ghosting, full=0 changes only what
 * changed. Drawing can carry on straight away, and wait is almost never
 * needed (but see wait_last_update).
 * An app's first full-screen page is the one that replaces the previous
 * app's screen, and losing it left that screen showing while the app took
 * taps for its own. So that one page is waited for, and if the driver never
 * finishes it, the page is sent again as a full flash. In the PW4 release,
 * the first page also flashes so the last app's ghost doesn't stay behind.
 * That release counts every partial update towards the next flash by its
 * share of the screen. Only a big grey update turns into the flash, so
 * typing, drawing and streamed text (A2, DU, small regions) never flash in
 * the middle, and the next page after them cleans up. */
static int first_page_pending = 1;
/* An inverted press can outlive the page whose pixels were discarded.
 * Only a full-canvas grey redraw is promoted; typing and small updates
 * retain their existing waveforms. */
static int discarded_press_pending;
static void screen_press_discarded(void) {
    if (advanced_display()) discarded_press_pending = 1;
}
static float pages_since_flash;
static int legacy_pages_since_flash;
static void refresh(int x, int y, int w, int h, int wf, int full, int wait) {
    ensure_base_geometry();
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) return;
    int scaled = base_w != phys_w || base_h != phys_h;
    /* Map the drawing canvas to the upright base canvas, then to the panel. */
    int bx = x, by = y, bw = w, bh = h;
    if (screen_turned == TURNED_RIGHT) { bx = y; by = base_h - (x + w); bw = h; bh = w; }
    else if (screen_turned == TURNED_LEFT) { bx = base_w - (y + h); by = x; bw = h; bh = w; }
    int px = (int)((long)bx * phys_w / base_w);
    int py = (int)((long)by * phys_h / base_h);
    int px2 = (int)(((long)(bx + bw) * phys_w + base_w - 1) / base_w);
    int py2 = (int)(((long)(by + bh) * phys_h + base_h - 1) / base_h);
    if (px < 0) px = 0;
    if (py < 0) py = 0;
    if (px2 > phys_w) px2 = phys_w;
    if (py2 > phys_h) py2 = phys_h;
    /* The PW2's EPDC takes 8-pixel aligned horizontal updates. */
    if (scaled) {
        px &= ~7;
        px2 = (px2 + 7) & ~7;
        if (px2 > phys_w) px2 = phys_w;
    }
    int pw = px2 - px, ph = py2 - py;
    if (pw <= 0 || ph <= 0) return;
    int big = (long)pw * ph >= (long)phys_w * phys_h / 2, first = first_page_pending && big;
    if (first) first_page_pending = 0;
    const char *why = full ? "full" : "partial"; /* for refresh_log */
    if (advanced_display()) {
        int grey = wf == WF_GC16 || wf == WF_GL16;
        int press_page = discarded_press_pending && grey && bx == 0 && by == 0 &&
            bw == phys_w && bh == phys_h;
        if (!full && !first) pages_since_flash += (float)pw * ph / ((float)phys_w * phys_h);
        if (full || first || press_page || (big && grey && pages_since_flash >= flash_every())) {
            if (!full || (press_page && wf != WF_GC16)) {
                why = first ? "first-page" : press_page ? "press-page" : "periodic";
                px = py = 0; pw = phys_w; ph = phys_h; wf = WF_GC16; full = 1;
            }
            pages_since_flash = 0;
        }
    } else if (board_pw2() && first) {
        /* The PW2's scaled A2 previews leave ghosting, so clear the previous
         * app's screen (for example a keyboard) with a full flash. */
        why = "first-page";
        px = py = 0; pw = phys_w; ph = phys_h; wf = WF_GC16; full = 1;
    }
    /* The waits below fix updates the PW4's driver dropped. The PW3 has never
     * shown that, and each wait costs it up to 660 ms, so it keeps drawing
     * without them. */
    int verify = first && board_pw4();
    /* a big update straight after another (a press, a toast) waits for it,
     * so the two can't collide; 1 s covers the slowest waveform */
    if (big && board_pw4() && last_mk && mono_ms() - last_mk_ms < 1000) wait_last_update();
    if (screen_turned) { /* after the wait, for the same reason */
        if (scaled) {
            int cx0 = (int)((long)px * base_w / phys_w), cy0 = (int)((long)py * base_h / phys_h);
            int cx1 = (int)(((long)(px + pw) * base_w + phys_w - 1) / phys_w);
            int cy1 = (int)(((long)(py + ph) * base_h + phys_h - 1) / phys_h);
            if (cx0 < 0) cx0 = 0;
            if (cy0 < 0) cy0 = 0;
            if (cx1 > base_w) cx1 = base_w;
            if (cy1 > base_h) cy1 = base_h;
            if (cx1 > cx0 && cy1 > cy0) canvas_copy(cx0, cy0, cx1 - cx0, cy1 - cy0);
        } else canvas_copy(bx, by, bw, bh);
    }
    if (scaled) scale_base_to_panel(px, py, pw, ph, wf == WF_A2);
    refresh_log(why, px, py, pw, ph, wf, full);
    unsigned mk = send_update(px, py, pw, ph, wf, full);
    if (mk) {
        last_mk = mk;
        last_mk_ms = mono_ms();
        if (full && wf == WF_GC16 && px == 0 && py == 0 && pw == phys_w && ph == phys_h)
            discarded_press_pending = 0;
    }
    if (!mk) {
        /* refused even after retrying: one last try as a plain full update */
        if (verify) send_update(0, 0, phys_w, phys_h, WF_GC16, 1);
        return;
    }
    if (wait || verify) {
        unsigned m[2] = {mk, 0};
        last_mk = 0; /* waited for below, so nothing is left in flight */
        if (ioctl(fbfd, MXCFB_WAIT_FOR_UPDATE_COMPLETE, m) < 0 && errno == ETIMEDOUT) {
            fprintf(stderr, "%s: screen update %u never finished%s\n", app_name(), mk, verify ? ", redrawing with a flash" : "");
            if (verify) send_update(0, 0, phys_w, phys_h, WF_GC16, 1);
        }
    }
}
/* For an app that ran another one and is about to draw over its screen. */
static void screen_taken_back(void) { first_page_pending = 1; }
static void refresh_all(void) { refresh(0, 0, W, H, WF_GC16, 1, 1); }

/* A screen change. Partial GC16 only redraws pixels that changed, which is
 * quicker and calmer than a flash. The PW4 release counts updates in
 * refresh(); the common release keeps the original flip() interval. */
static void flip(void) {
    int full = 0;
    if (!advanced_display() && ++legacy_pages_since_flash >= (board_pw4() ? 6 : 8)) {
        legacy_pages_since_flash = 0;
        full = 1;
    }
    refresh(0, 0, W, H, WF_GC16, full, 0);
}
static void flip_flash(void) {
    legacy_pages_since_flash = 0;
    refresh(0, 0, W, H, WF_GC16, 1, 0);
}

static void fill(int x, int y, int w, int h, unsigned char g) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    for (int j = 0; j < h; j++) memset(fb + (y + j) * PITCH + x, g, w);
}
static void frame(int x, int y, int w, int h, int t, unsigned char g) {
    fill(x, y, w, t, g); fill(x, y + h - t, w, t, g);
    fill(x, y, t, h, g); fill(x + w - t, y, t, h, g);
}
static void invert(int x, int y, int w, int h) {
    for (int j = y < 0 ? 0 : y; j < y + h && j < H; j++)
        for (int i = x < 0 ? 0 : x; i < x + w && i < W; i++) fb[j * PITCH + i] ^= 0xFF;
}

/* Saves and restores a rectangle of the page, for pressed states and popups. */
typedef struct { int x, y, w, h; unsigned char *px; } snapshot;
static snapshot snap(int x, int y, int w, int h) {
    snapshot s = {x, y, w, h, w > 0 && h > 0 ? malloc((size_t)w * h) : 0};
    for (int j = 0; s.px && j < h; j++) memcpy(s.px + j * w, fb + (y + j) * PITCH + x, w);
    return s;
}
static void unsnap(snapshot *s) {
    if (!s->px) return;
    for (int j = 0; j < s->h; j++) memcpy(fb + (s->y + j) * PITCH + s->x, s->px + j * s->w, s->w);
    free(s->px);
    s->px = 0;
}

/* ---- text ----------------------------------------------------------------- */

typedef struct { stbtt_fontinfo info; const char *file; int loaded; size_t mapped_size; } font;

/* The Inkwell type set. Inter for the interface, Cormorant Garamond for
 * display, Caveat for handwriting, JetBrains Mono for editing and the
 * terminal, and DejaVu Sans for the chess pieces. */
static font f_ui = {.file = "Inter-Regular.ttf"};
static font f_ui_bold = {.file = "Inter-SemiBold.ttf"};
static font f_heavy = {.file = "Inter-ExtraBold.ttf"};
static font f_serif = {.file = "Cormorant-Medium.ttf"};
static font f_serif_bold = {.file = "Cormorant-Bold.ttf"};
static font f_serif_italic = {.file = "Cormorant-Italic.ttf"};
static font f_hand = {.file = "Caveat-Medium.ttf"};
static font f_mono = {.file = "JetBrainsMono-Regular.ttf"};
static font f_chess = {.file = "DejaVuSans-Chess.ttf"}; /* only the twelve chess symbols */
#ifndef FONT_DIR /* a host build can point this at fonts/ to draw screens off the device */
#define FONT_DIR "/usr/share/fonts/inkwell/"
#endif

/* Fonts are memory-mapped on first use, so an app only pays for the faces it
 * draws with and the page cache shares them between apps. */
static font *use(font *f) {
    if (f->loaded) return f;
    char path[320]; /* a full path, as for Books' downloaded fonts, or one in FONT_DIR */
    if (f->file[0] == '/') snprintf(path, sizeof path, "%s", f->file);
    else snprintf(path, sizeof path, FONT_DIR "%s", f->file);
    int fd = open(path, O_RDONLY);
    struct stat st;
    if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size >= 12) {
        void *m = mmap(0, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (m != MAP_FAILED) {
            if (stbtt_InitFont(&f->info, m, 0)) {
                f->loaded = 1;
                f->mapped_size = st.st_size;
            } else munmap(m, st.st_size);
        }
    }
    if (fd >= 0) close(fd);
    if (!f->loaded && f != &f_ui) {
        fprintf(stderr, "no font %s, using Inter\n", path);
        *f = *use(&f_ui);
        f->mapped_size = 0; /* the shared Inter mapping belongs to f_ui */
    }
    return f;
}
static int fonts_load(void) { return use(&f_ui)->loaded ? 0 : -1; }

/* Decodes one UTF-8 code point and advances *s. */
static int utf8_next(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    int c = *p++, n = 0;
    if (c >= 0xF0) { c &= 7; n = 3; } else if (c >= 0xE0) { c &= 15; n = 2; } else if (c >= 0xC0) { c &= 31; n = 1; }
    while (n-- && (*p & 0xC0) == 0x80) c = (c << 6) | (*p++ & 63);
    *s = (const char *)p;
    return c;
}

/* Rasterised glyphs are cached by font, size and code point, since the
 * keyboard and lists redraw the same few glyphs over and over. */
typedef struct { const font *f; int px, c, w, h, ox, oy, adv; unsigned char *bm; } glyph;
#define GLYPH_CACHE 2048
static glyph glyph_cache[GLYPH_CACHE];

/* Retire a replaceable font and its cached glyphs before reusing its address. */
static void font_release(font *f) {
    for (int i = 0; i < GLYPH_CACHE; i++) {
        if (glyph_cache[i].bm && glyph_cache[i].f == f) {
            stbtt_FreeBitmap(glyph_cache[i].bm, 0);
            glyph_cache[i].bm = 0;
        }
    }
    if (f->mapped_size) munmap(f->info.data, f->mapped_size);
    *f = (font){0};
}

static const glyph *glyph_get(font *f, int px, int c) {
    use(f);
    unsigned hsh = ((unsigned)(size_t)f * 31u + (unsigned)px * 131u + (unsigned)c * 2654435761u) % GLYPH_CACHE;
    glyph *g = &glyph_cache[hsh];
    if (g->bm && g->f == f && g->px == px && g->c == c) return g;
    if (g->bm) stbtt_FreeBitmap(g->bm, 0);
    g->f = f; g->px = px; g->c = c;
    /* None of the fonts has emoji. Leave them out instead of drawing a box,
     * with the joiners and variation selectors that build them. */
    int emoji = (c >= 0x1F000 && c <= 0x1FAFF) || (c >= 0x2600 && c <= 0x27BF) || (c >= 0xFE00 && c <= 0xFE0F) || c == 0x200D;
    if (emoji && !stbtt_FindGlyphIndex(&f->info, c)) {
        g->adv = g->w = g->h = 0;
        g->bm = calloc(1, 1);
        return g;
    }
    float sc = stbtt_ScaleForPixelHeight(&f->info, px);
    int adv, lsb;
    stbtt_GetCodepointHMetrics(&f->info, c, &adv, &lsb);
    g->adv = (int)(adv * sc + 0.5f);
    g->bm = stbtt_GetCodepointBitmap(&f->info, sc, sc, c, &g->w, &g->h, &g->ox, &g->oy);
    if (!g->bm) g->bm = calloc(1, 1), g->w = g->h = 0;
    return g;
}

static int text_width(font *f, int px, const char *t) {
    int x = 0;
    while (*t) x += glyph_get(f, px, utf8_next(&t))->adv;
    return x;
}

static int font_ascent(font *f, int px) {
    int asc, desc, gap;
    use(f);
    stbtt_GetFontVMetrics(&f->info, &asc, &desc, &gap);
    return (int)(asc * stbtt_ScaleForPixelHeight(&f->info, px) + 0.5f);
}

/* Draws text with its top-left corner at (x, y), blending grey ink onto the
 * page. Returns the x where the text ends. */
static int text(font *f, int px, int x, int y, const char *t, unsigned char ink) {
    int base = y + font_ascent(f, px), pen = x;
    while (*t) {
        const glyph *g = glyph_get(f, px, utf8_next(&t));
        for (int j = 0; j < g->h; j++) {
            int yy = base + g->oy + j;
            if (yy < 0 || yy >= H) continue;
            const unsigned char *src = g->bm + j * g->w;
            unsigned char *row = fb + yy * PITCH;
            for (int i = 0; i < g->w; i++) {
                int xx = pen + g->ox + i, a = src[i];
                if (!a || xx < 0 || xx >= W) continue;
                row[xx] = a == 255 ? ink : (unsigned char)(row[xx] + (ink - row[xx]) * a / 255);
            }
        }
        pen += g->adv;
    }
    return pen;
}
static void text_center(font *f, int px, int cx, int y, const char *t, unsigned char ink) {
    text(f, px, cx - text_width(f, px, t) / 2, y, t, ink);
}
static void text_right(font *f, int px, int rx, int y, const char *t, unsigned char ink) {
    text(f, px, rx - text_width(f, px, t), y, t, ink);
}

/* Cuts text with an ellipsis so it fits in max_w pixels. */
static void text_fit(font *f, int px, const char *t, int max_w, char *out, int n) {
    snprintf(out, n, "%s", t);
    if (text_width(f, px, out) <= max_w) return;
    int len = strlen(out);
    while (len > 0) {
        while (len > 0 && (out[len - 1] & 0xC0) == 0x80) len--;
        if (len > 0) len--;
        snprintf(out + len, n - len, "...");
        if (text_width(f, px, out) <= max_w) return;
    }
}

/* Word-wraps text into lines no wider than max_w. Calls emit for each line
 * (which may be NULL to only count) and returns the number of lines. */
static int text_wrap(font *f, int px, const char *t, int max_w, void (*emit)(const char *line, int n, void *ctx), void *ctx) {
    int lines = 0;
    while (*t) {
        const char *start = t, *brk = 0, *p = t;
        int w = 0;
        while (*p && *p != '\n') {
            const char *q = p;
            int cw = glyph_get(f, px, utf8_next(&q))->adv;
            if (w + cw > max_w && p > start) break;
            if (*p == ' ') brk = p;
            w += cw;
            p = q;
        }
        const char *end = p;
        if (*p && *p != '\n' && brk) end = brk;
        if (emit) emit(start, (int)(end - start), ctx);
        lines++;
        t = end;
        if (*t == ' ' || *t == '\n') t++;
    }
    return lines;
}

/* ---- input ---------------------------------------------------------------- */

/* The power button. The PW3 has one device for it (max77696-onkey). The PW4
 * has two that both claim KEY_POWER, the PMIC's (bd71827-power) and the
 * SoC's (snvs-powerkey), so both are read. */
static int touchfd = -1, keyfd = -1, keyfd2 = -1;
static int tx0, tx1, ty0, ty1;

/* Where the finger last was, kept across apps. The kernel only reports a
 * coordinate that changed, so a tap landing exactly where the previous one
 * lifted sends no position at all. While another app runs, its taps move
 * that position without this app seeing them, so every app writes the last
 * lift to /run/own/touch and a newly started app reads it back. */
#define TOUCH_STATE "/run/own/touch"
static int t_down, t_x, t_y, t_sx, t_sy, t_moved;

static void touch_save(void) {
    FILE *f = fopen(TOUCH_STATE, "w");
    if (f) { fprintf(f, "%d %d\n", t_x, t_y); fclose(f); }
}
static void touch_load(void) {
    FILE *f = fopen(TOUCH_STATE, "r");
    if (f) { if (fscanf(f, "%d %d", &t_x, &t_y) != 2) t_x = t_y = 0; fclose(f); }
}


/* On PW3 the Hall driver sends debounced kobject events, not input events.
 * Listen only while the app is running. An absent sensor or unavailable
 * socket leaves the normal power button and idle timer alone. */
static int coverfd = -1;
enum { COVER_NONE, COVER_CLOSED, COVER_OPENED };

static void cover_listen(void) {
    if (coverfd >= 0 || board_pw4() || access("/dev/hall", F_OK)) return;
    int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    if (fd < 0) return;
    struct sockaddr_nl addr = {.nl_family = AF_NETLINK, .nl_groups = 1};
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0) close(fd);
    else coverfd = fd;
}

/* The first field is NUL-terminated. Keep only the last transition, so a
 * close and reopen queued while a child app ran won't put us back to sleep. */
static int cover_event(void) {
    static const char shut[] = "online@/devices/virtual/misc/hall";
    static const char open[] = "offline@/devices/virtual/misc/hall";
    int last = COVER_NONE;
    while (coverfd >= 0) {
        struct sockaddr_nl from;
        socklen_t len = sizeof from;
        char msg[64];
        ssize_t n = recvfrom(coverfd, msg, sizeof msg, 0, (struct sockaddr *)&from, &len);
        if (n < 0) {
            if (errno == EINTR || errno == ENOBUFS) continue;
            if (errno != EAGAIN) { close(coverfd); coverfd = -1; }
            break;
        }
        if (len != sizeof from || from.nl_family != AF_NETLINK || from.nl_pid != 0) continue;
        if (n >= (ssize_t)sizeof shut && !memcmp(msg, shut, sizeof shut)) last = COVER_CLOSED;
        if (n >= (ssize_t)sizeof open && !memcmp(msg, open, sizeof open)) last = COVER_OPENED;
    }
    return last;
}
#include "keyboard.h"

static void input_open(void) {
    cover_listen();
    for (int n = 0; n < 8; n++) {
        char path[32], name[64] = "";
        snprintf(path, sizeof path, "/dev/input/event%d", n);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        ioctl(fd, EVIOCGNAME(sizeof name), name);
        struct input_absinfo ax, ay;
        if (touchfd < 0 && ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ax) == 0 &&
            ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay) == 0 && ax.maximum > 0) {
            touchfd = fd; tx0 = ax.minimum; tx1 = ax.maximum; ty0 = ay.minimum; ty1 = ay.maximum;
            touch_load();
        } else if ((keyfd < 0 || keyfd2 < 0) && (strstr(name, "onkey") || (board_pw4() && strstr(name, "power")))) {
            if (keyfd < 0) keyfd = fd; else keyfd2 = fd;
        } else {
            close(fd);
        }
    }
    keyboards_open();
}

/* EV_DOWN when a finger lands, EV_MOVE while it drags, EV_TAP when it lifts
 * (with the position where it landed, plus where it lifted in ux, uy).
 * EV_KEYPRESS and EV_KEYBOARD are for apps that set want_keys (keyboard.h). */
enum { EV_NONE, EV_TAP, EV_POWER, EV_DOWN, EV_MOVE, EV_KEYPRESS, EV_KEYBOARD };
typedef struct { int type, x, y, ux, uy; } event;

/* Events are queued, because several can arrive while the panel is busy
 * refreshing, and a fast typist would otherwise lose keys. */
#define EVQ 256
static event evq[EVQ];
static int evq_head, evq_tail;
static int want_moves;
static int coalesce_moves; /* opt in only for gestures that need the latest sample */

/* Idle sleep. ui.h points idle_hook at a function that shows the sleep
 * screen and suspends, so every app sleeps after IDLE_SECS without a touch,
 * or on a PW4's battery IDLE_SECS_BATTERY.
 * Apps that are busy without touches (a terminal printing, Quill writing)
 * call idle_touch() to stay awake. */
#define IDLE_SECS (15 * 60)
#define IDLE_SECS_BATTERY (5 * 60)
static time_t last_input;
static void (*idle_hook)(void);
static void idle_touch(void) { last_input = time(0); }
static void idle_check(void) {
    if (!last_input) idle_touch();
    static int charging;
    long idle = (long)(time(0) - last_input);
    if (!idle_hook || idle < (power_save() ? IDLE_SECS_BATTERY : IDLE_SECS)) return;
    if (idle < IDLE_SECS && on_charger()) { charging = 1; return; }
    if (idle < IDLE_SECS && charging) {
        /* Just unplugged, perhaps in someone's hand: the time starts over. */
        charging = 0;
        idle_touch();
        return;
    }
    charging = 0;
    idle_hook();
    idle_touch();
}

static void evq_add(event e) {
    int next = (evq_tail + 1) % EVQ;
    if (next != evq_head) { evq[evq_tail] = e; evq_tail = next; }
}
static int events_waiting(void) { return evq_head != evq_tail; }

static void keypress(int code, int mods) {
    last_input = time(0);
    if (want_keys) evq_add((event){EV_KEYPRESS, code, mods, 0, 0});
}
static void keyboards_changed(void) {
    if (want_keys) evq_add((event){EV_KEYBOARD, 0, 0, 0, 0});
}

static void evq_push(event e) {
    last_input = time(0);
    /* t_x and t_y follow the finger on the panel; apps get canvas points */
    panel_to_canvas(&e.x, &e.y);
    panel_to_canvas(&e.ux, &e.uy);
    if (coalesce_moves && e.type == EV_MOVE && evq_head != evq_tail) {
        int previous = (evq_tail + EVQ - 1) % EVQ;
        if (evq[previous].type == EV_MOVE) { evq[previous] = e; return; }
    }
    evq_add(e);
}

/* Fast typing rolls from one finger to the next: the second lands before the
 * first lifts. While typing is on, that ends the first one's tap and starts
 * the second's, where otherwise only the first counts. The kernel keeps each
 * finger's position in a slot of its own, and sends only what changed. */
#define SLOTS 16
static int rolling, t_slot, t_active, slot_x[SLOTS], slot_y[SLOTS];
static int touch_x(int v) { return (v - tx0) * (panel_w() - 1) / (tx1 - tx0 ? tx1 - tx0 : 1); }
static int touch_y(int v) { return (v - ty0) * (panel_h() - 1) / (ty1 - ty0 ? ty1 - ty0 : 1); }
static void input_events(int quiet);
static void typing(int on) {
    if (on && !rolling) {
        input_events(0);
        struct { __u32 code; __s32 v[SLOTS]; } x = {ABS_MT_POSITION_X, {0}}, y = {ABS_MT_POSITION_Y, {0}};
        struct input_absinfo slot;
        if (ioctl(touchfd, EVIOCGABS(ABS_MT_SLOT), &slot) == 0)
            t_slot = slot.value >= 0 && slot.value < SLOTS ? slot.value : -1;
        if (t_slot < 0) t_slot = 0;
        t_active = t_slot;
        if (ioctl(touchfd, EVIOCGMTSLOTS(sizeof x), &x) >= 0 && ioctl(touchfd, EVIOCGMTSLOTS(sizeof y), &y) >= 0) {
            for (int i = 0; i < SLOTS; i++) { slot_x[i] = touch_x(x.v[i]); slot_y[i] = touch_y(y.v[i]); }
        } else {
            /* Old kernels do not support EVIOCGMTSLOTS. Keep the last
             * tracked position, including the saved cross-app coordinates. */
            slot_x[t_active] = t_x;
            slot_y[t_active] = t_y;
        }
    } else if (!on && rolling) {
        /* A synthetic tap can close the editor before the other finger
         * lifts. Don't deliver that unfinished gesture to the next page. */
        input_events(1);
        t_down = 0;
        t_moved = 0;
        evq_head = evq_tail = 0;
    }
    rolling = on;
}

/* Drops waiting taps (after a child app, or when the page changes under
 * the finger), but still follows the finger so the position stays right. */
static void input_drain(void) {
    input_events(1);
    t_down = 0;
    evq_head = evq_tail = 0;
}

static void input_read(void) {
    if (cover_event() == COVER_CLOSED) {
        /* Power exits some apps. Sleep in place instead. The lock
         * screen and Dashboard handle sleep themselves. */
        if (idle_hook) { idle_hook(); idle_touch(); }
        else evq_push((event){EV_POWER, 0, 0, 0, 0});
        return;
    }
    input_events(0);
}

/* 1 when either power key device reports a press. If both report the same
 * press, the second within half a second is dropped. */
static int power_pressed(void) {
    static struct timespec last;
    struct input_event ev[16];
    int fds[2] = {keyfd, keyfd2}, pressed = 0;
    long n;
    for (int k = 0; k < 2; k++)
        while (fds[k] >= 0 && (n = read(fds[k], ev, sizeof ev)) > 0)
            for (int i = 0; i < n / (long)sizeof *ev; i++)
                if (ev[i].type == EV_KEY && ev[i].code == KEY_POWER && ev[i].value == 1) pressed = 1;
    if (!pressed) return 0;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    long ms = (t.tv_sec - last.tv_sec) * 1000 + (t.tv_nsec - last.tv_nsec) / 1000000;
    if (keyfd2 >= 0 && last.tv_sec && ms < 500) return 0; /* only needed with two devices */
    last = t;
    return 1;
}

static void input_events(int quiet) {
    struct input_event ev[64];
    long n;
    if (power_pressed() && !quiet) evq_push((event){EV_POWER, 0, 0, 0, 0});
    keyboards_read(quiet);
    while (touchfd >= 0 && (n = read(touchfd, ev, sizeof ev)) > 0)
        for (int i = 0; i < n / (long)sizeof *ev; i++) {
            struct input_event *e = &ev[i];
            if (e->type == EV_ABS) {
                int mine = !rolling || t_slot == t_active;
                if (e->code == ABS_MT_SLOT) {
                    t_slot = e->value >= 0 && e->value < SLOTS ? e->value : -1;
                    continue;
                }
                if (rolling && t_slot < 0) continue;
                if (e->code == ABS_MT_POSITION_X) {
                    int x = touch_x(e->value);
                    if (t_slot >= 0) slot_x[t_slot] = x;
                    if (mine) t_x = x, t_moved = 1;
                } else if (e->code == ABS_MT_POSITION_Y) {
                    int y = touch_y(e->value);
                    if (t_slot >= 0) slot_y[t_slot] = y;
                    if (mine) t_y = y, t_moved = 1;
                }
                else if (e->code == ABS_MT_TRACKING_ID) {
                    /* The kernel drops coordinates that didn't change, so a finger
                     * landing where the last one lifted sends none. Count the
                     * landing itself as movement. */
                    if (e->value >= 0 && t_down && !mine) {
                        if (!quiet) evq_push((event){EV_TAP, t_sx >= 0 ? t_sx : t_x, t_sx >= 0 ? t_sy : t_y, t_x, t_y});
                        t_down = 0;
                    }
                    if (e->value >= 0 && !t_down) {
                        t_down = 1; t_sx = -1; t_moved = 1;
                        if (rolling) { t_active = t_slot; t_x = slot_x[t_slot]; t_y = slot_y[t_slot]; }
                    } else if (e->value < 0 && t_down && mine) {
                        t_down = 0;
                        touch_save();
                        if (!quiet) evq_push((event){EV_TAP, t_sx >= 0 ? t_sx : t_x, t_sx >= 0 ? t_sy : t_y, t_x, t_y});
                    }
                }
            } else if (e->type == EV_SYN && e->code == SYN_REPORT && t_down && t_moved) {
                t_moved = 0;
                if (t_sx < 0) { t_sx = t_x; t_sy = t_y; if (!quiet) evq_push((event){EV_DOWN, t_x, t_y, t_x, t_y}); }
                else if (want_moves && !quiet) evq_push((event){EV_MOVE, t_x, t_y, t_x, t_y});
            }
        }
}

/* What to poll for input: the touch panel, the power keys and any keyboard. */
#define INPUT_FDS (5 + MAX_KEYBOARDS)
static int input_fds(struct pollfd *p) {
    int fds[5] = {touchfd, keyfd, keyfd2, hw_watch, coverfd}, n = 0;
    for (int i = 0; i < 5; i++) p[n++] = (struct pollfd){fds[i], POLLIN, 0};
    for (int i = 0; i < MAX_KEYBOARDS; i++) p[n++] = (struct pollfd){hw_kb[i].fd, POLLIN, 0};
    return n;
}

/* Waits up to timeout_ms (-1 for ever) for the next event. The time left is
 * measured on the clock, so touches that queue nothing (a resting finger, a
 * drag with want_moves off) can't stretch the timeout. */
static event input_wait(int timeout_ms) {
    long deadline = timeout_ms >= 0 ? mono_ms() + timeout_ms : 0;
    /* Waiting for ever is done a minute at a time, so idle sleep can step in. */
    /* A timeout of 0 still looks once, without blocking, as it always did. */
    for (int first = 1; evq_head == evq_tail; first = 0) {
        long left = timeout_ms >= 0 ? deadline - mono_ms() : 60000;
        if (left <= 0 && !(first && timeout_ms == 0)) break;
        if (left < 0) left = 0;
        int step = left > 60000 ? 60000 : (int)left;
        struct pollfd p[INPUT_FDS];
        if (poll(p, input_fds(p), step) > 0) { input_read(); continue; }
        idle_check();
    }
    if (evq_head == evq_tail) return (event){EV_NONE, 0, 0, 0, 0};
    event e = evq[evq_head];
    evq_head = (evq_head + 1) % EVQ;
    return e;
}

#endif
