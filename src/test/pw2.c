/* Host regression test for the Paperwhite 2 758x1024 panel: the 1072x1448
 * virtual canvas is scaled into the panel, touches map back to virtual
 * coordinates, updates are 8-pixel aligned, and rotation composes with
 * scaling. RAM buffers and a mocked ioctl. Usage: pw2 */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>

static int fixture_ioctl(int, unsigned long, ...);
#define ioctl fixture_ioctl
#include "../ui/eink.h"
#undef ioctl

static struct mxcfb_rect region;
static unsigned last_wf, last_mode;

static int fixture_ioctl(int fd, unsigned long request, ...) {
    (void)fd;
    va_list args;
    va_start(args, request);
    void *arg = va_arg(args, void *);
    va_end(args);
    if (request == MXCFB_SEND_UPDATE) {
        struct mxcfb_update_data *u = arg;
        region = u->region;
        last_wf = u->waveform;
        last_mode = u->mode;
    } else if (request == MXCFB_SEND_UPDATE_PW4) {
        struct mxcfb_update_data_pw4 *u = arg;
        region = u->region;
        last_wf = u->waveform;
        last_mode = u->mode;
    }
    return 0;
}

static unsigned checks;
static void check(int ok, const char *what) {
    ++checks;
    if (!ok) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
}

enum { VW = 1072, VH = 1448, PW = 758, PH = 1024, PP = 768 };
static unsigned char *canvas, *panel;

static int sent(unsigned left, unsigned top, unsigned width, unsigned height) {
    return region.left == left && region.top == top && region.width == width && region.height == height;
}

static event touched(int x, int y) {
    evq_head = evq_tail = 0;
    evq_push((event){EV_TAP, x, y, x, y});
    return evq[evq_head];
}

int main(void) {
    board_is_pw4 = 0;
    board_set_panel_geometry(PW, PH);
    check(board_pw2() && !strcmp(board_name(), "Kindle Paperwhite 2"), "geometry identifies the PW2");

    base_w = VW; base_h = VH; base_pitch = VW;
    phys_w = PW; phys_h = PH; panel_pitch = PP;
    canvas = calloc((size_t)VW * VH, 1);
    panel = calloc((size_t)PP * PH, 1);
    if (!canvas || !panel) return 2;
    memset(canvas, WHITE, (size_t)VW * VH);
    memset(panel, 0x11, (size_t)PP * PH);
    base_fb = canvas; panel_fb = panel;
    W = VW; H = VH; PITCH = VW; fb = canvas;

    refresh(0, 0, VW, VH, WF_GC16, 1, 0);
    check(sent(0, 0, PW, PH), "the virtual page maps to the full physical panel");
    check(panel[0] == WHITE && panel[PW - 1] == WHITE &&
          panel[(PH - 1) * PP] == WHITE && panel[(PH - 1) * PP + PW - 1] == WHITE,
          "white fills the visible panel corners");

    /* A black block near the middle lands at the scaled position. */
    for (int y = 680; y < 768; y++)
        for (int x = 500; x < 572; x++)
            canvas[y * PITCH + x] = BLACK;
    refresh(500, 680, 72, 88, WF_GC16, 0, 0);
    check(sent(352, 480, 56, 64), "a partial virtual block maps and aligns on the panel");
    check(panel[512 * PP + 379] == BLACK, "the block reaches its scaled panel pixel");
    check(panel[480 * PP + 352] == WHITE, "the rest of the update stays white");

    /* Single-pixel updates still cover the aligned panel column. */
    memset(canvas, WHITE, (size_t)VW * VH);
    refresh(500, 680, 1, 1, WF_A2, 0, 0);
    check(sent(352, 480, 8, 2), "a single virtual pixel maps to an 8-pixel-aligned update");

    /* A2 writes only black and white, so its scaled panel region must too. */
    memset(canvas, 0x80, (size_t)VW * VH);
    for (int y = 680; y < 768; y++)
        for (int x = 500; x < 572; x++)
            canvas[y * PITCH + x] = ((x + y) & 1) ? BLACK : WHITE;
    refresh(500, 680, 72, 88, WF_A2, 0, 0);
    check(sent(352, 480, 56, 64), "an A2 block maps and aligns on the panel");
    int mono = 1;
    for (int py = 480; py < 544; py++)
        for (int px = 352; px < 408; px++) {
            unsigned char v = panel[py * PP + px];
            if (v != BLACK && v != WHITE) mono = 0;
        }
    check(mono, "A2 scaled updates contain only black and white");

    /* Area filtering keeps the coverage of a one-pixel line at the scale
     * boundary instead of dropping it or over-darkening it. */
    memset(canvas, WHITE, (size_t)VW * VH);
    for (int y = 0; y < VH; y++) canvas[y * PITCH + 536] = BLACK;
    memset(panel, 0x11, (size_t)PP * PH);
    refresh(536, 0, 1, 1, WF_GC16, 0, 0);
    check(sent(376, 0, 8, 1), "a one-pixel line maps to its aligned panel strip");
    check(panel[0 * PP + 379] > 60 && panel[0 * PP + 379] < 90,
          "area scaling preserves the one-third grey coverage of a thin line");
    check(panel[0 * PP + 380] == WHITE, "the neighbouring panel pixel stays white");

    /* The last visible column aligns to 752 and clamps its right edge to 758. */
    memset(canvas, WHITE, (size_t)VW * VH);
    for (int y = 0; y < 2; y++) memset(canvas + y * PITCH + VW - 2, BLACK, 2);
    refresh(VW - 1, 0, 1, 1, WF_GC16, 0, 0);
    check(sent(752, 0, 6, 1), "right-edge updates align left and clamp to the 758-pixel panel");
    check(region.left % 8 == 0 && region.left + region.width == PW, "the right strip ends at the visible panel edge");
    check(panel[0 * PP + PW - 1] == BLACK, "the last visible panel column receives the right-edge content");

    event e = touched(379, 512);
    check(e.x == 536 && e.y == 724, "a physical touch maps to the virtual canvas pixel");
    e = touched(0, 0);
    check(e.x == 0 && e.y == 0, "the physical top-left maps to virtual top-left");
    e = touched(PW - 1, PH - 1);
    check(e.x == VW - 1 && e.y == VH - 1, "the physical bottom-right maps to virtual bottom-right");

    /* Rotation uses the virtual landscape canvas, then scales to the panel. */
    screen_turn(TURNED_RIGHT);
    check(W == VH && H == VW && PITCH == VH && fb != canvas, "turned canvas is the virtual landscape page");
    e = touched(0, PH - 1);
    check(e.x == 0 && e.y == 0, "the physical bottom-left is the turned page top-left");
    refresh(0, 0, W, H, WF_GC16, 0, 0);
    check(sent(0, 0, PW, PH), "a turned full page maps to the full panel");
    screen_turn(UPRIGHT);
    check(fb == canvas && W == VW && H == VH && PITCH == VW, "upright draws on the virtual page again");
    e = touched(379, 512);
    check(e.x == 536 && e.y == 724, "upright touches map again");

    /* Returning from an app clears its ghosting with one full flash. */
    screen_taken_back();
    refresh(0, 0, VW, VH, WF_GL16, 0, 0);
    check(sent(0, 0, PW, PH) && last_wf == WF_GC16 && last_mode == 1,
          "the first PW2 page after an app flashes the full panel");

    free(turned_fb);
    free(panel);
    free(canvas);
    printf("PASS PW2 panel scaling: %u checks; no physical device validation\n", checks);
    return 0;
}
