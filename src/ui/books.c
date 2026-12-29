/* books: Inkwell's e-book reader. Pages come from MuPDF through
 * render.js, a helper that keeps the document open under `mutool run`.
 * EPUB, MOBI, FB2 and text reflow to the screen with eight font sizes. PDF
 * pages are shown whole with their margins trimmed, or in Columns mode,
 * which cuts a two-column paper into strips the width of the screen.
 * Comics (CBZ, CBT) have a Panels mode instead: each page is shown whole,
 * then panel by panel, each zoomed to fill the screen.
 * Tap the right of the page to go on, the left to go back, the top for the
 * menu (page slider, contents, bookmarks, view, and Aa for the text and
 * display settings) and the page number to flash the screen. The power
 * button puts the Kindle to sleep and wakes on the same page.
 * Aa sets the font size, font, line spacing and margins of books that
 * reflow, the weight of the text (all but comics), how often the screen
 * flashes, and the book's orientation: upright, or sideways for a Kindle
 * turned to the right or left, which lays the book out on the wide screen.
 * Font families in fonts on the Kindle's drive (TTF or OTF, a folder per
 * family as the stock reader keeps them, or loose files named like
 * Literata-BoldItalic.ttf) join the fonts to pick.
 * Hold a word for half a second to look it up in the StarDict dictionaries
 * in documents/dictionaries (see stardict.h), or download WordNet from
 * the card when there are none; the magnifier in the menu looks up a
 * typed word. Drag after the hold to stretch it over a passage and
 * highlight it or add a note (see highlightui.h); Highlights in the menu
 * lists them and exports them for a computer.
 * Usage: books           the library of /mnt/us/documents
 *        books <file> [title]  open one file, and Back leaves (arXiv uses this) */
#include "ui.h"
#include <dirent.h>
#include <pty.h>
#include <termios.h>
#include <signal.h>
#include <stdarg.h>
#include <strings.h>
#include <sys/wait.h>

#ifndef DOCS
#define DOCS "/mnt/us/documents"
#endif
#ifndef STATE_DIR
#define STATE_DIR "/mnt/us/linux/reader"
#endif
#define PAGE_PGM "/tmp/inkwell-page.pgm"
#define THUMB_PGM "/tmp/inkwell-thumb.pgm"
#define FOOT 58
#define VIEW_H (H - FOOT)

#include "readerstyle.h"
#include "wordsel.h"
#include "stardict.h"
#include "lookup.h"
#include "highlights.h"
#include "icons.h"


/* ---- the render helper ----------------------------------------------------------- */

static int rin = -1, rout = -1;
static pid_t rpid;
static char rbuf[65536];
static int rlen;

/* MuPDF's answers go through a pseudo-terminal rather than a pipe: on a
 * pipe the C library holds output back in a buffer, and later answers only
 * arrived when mutool quit. A terminal is flushed at every line. */
static void helper_start(void) {
    int to[2], m, sl;
    if (pipe(to) || openpty(&m, &sl, 0, 0, 0)) return;
    struct termios t;
    tcgetattr(sl, &t);
    cfmakeraw(&t);
    tcsetattr(sl, TCSANOW, &t);
    rpid = fork();
    if (rpid == 0) {
        dup2(to[0], 0);
        dup2(sl, 1);
        close(to[1]);
        close(m);
        close(sl);
        int null = open("/dev/null", O_WRONLY);
        dup2(null, 2);
        execlp("mutool", "mutool", "run", "/usr/local/share/inkwell/render.js", (char *)0);
        _exit(127);
    }
    close(to[0]);
    close(sl);
    rin = to[1];
    rout = m;
    rlen = 0;
}
static void helper_stop(void) {
    if (rin >= 0) close(rin);
    if (rout >= 0) close(rout);
    /* SIGKILL, since this also ends a helper that has hung */
    if (rpid > 0) { kill(rpid, SIGKILL); waitpid(rpid, 0, 0); }
    rin = rout = -1;
    rpid = 0;
}

/* How long one answer may take. It only has to catch a hung helper, so it
 * is generous. Opening and laying out a book have no limit, as before: a
 * long EPUB on this processor can take minutes, and that is not a hang. */
#define HELPER_TIMEOUT_MS 180000
static int helper_timeout = HELPER_TIMEOUT_MS;

static int helper_line(char *out, int n) {
    for (;;) {
        char *nl = memchr(rbuf, '\n', rlen);
        if (nl) {
            int len = nl - rbuf;
            snprintf(out, n, "%.*s", len, rbuf);
            memmove(rbuf, nl + 1, rlen - len - 1);
            rlen -= len + 1;
            return 1;
        }
        if (rlen >= (int)sizeof rbuf - 1) rlen = 0;
        struct pollfd p = {rout, POLLIN, 0};
        int got;
        do got = rout < 0 ? -1 : poll(&p, 1, helper_timeout); while (got < 0 && errno == EINTR);
        if (got <= 0) return 0;
        int r = read(rout, rbuf + rlen, sizeof rbuf - 1 - rlen);
        if (r <= 0) return 0;
        rlen += r;
    }
}

/* One command and its answer: 1 for ok, 0 for an error answer, -1 when the
 * helper is gone or stopped answering. */
static int ask_once(char *reply, int n, const char *cmd) {
    reply[0] = 0;
    if (rin < 0 || write(rin, cmd, strlen(cmd)) < 0) return -1;
    if (!helper_line(reply, n)) return -1;
    return !strncmp(reply, "ok", 2);
}

/* The open document and its layout, replayed into a new helper. */
static char last_open[1200], last_layout[200];

/* Sends one command and reads the answer. Returns 1 when it starts with ok.
 * MuPDF can crash or hang on a damaged file. The helper is then started
 * again, with the open book reopened, and the command tried once more, so
 * one bad page or book doesn't leave every other one unreadable. */
static int ask(char *reply, int n, const char *fmt, ...) {
    char cmd[1200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cmd, sizeof cmd - 1, fmt, ap);
    va_end(ap);
    strcat(cmd, "\n");
    int is_open = !strncmp(cmd, "open\t", 5), is_layout = !strncmp(cmd, "layout\t", 7), is_meta = !strncmp(cmd, "meta\t", 5) || !strncmp(cmd, "cover\t", 6);
    helper_timeout = is_open || is_layout ? -1 : HELPER_TIMEOUT_MS;
    int r = ask_once(reply, n, cmd);
    if (r < 0) {
        char tmp[256];
        fprintf(stderr, "books: render helper failed, restarting it\n");
        helper_stop();
        helper_start();
        rlen = 0;
        /* A book that broke the helper while opening, or while the library
         * read its details or cover, would only do it again, so that is not
         * retried.
         * The fresh helper serves the next. */
        int t = helper_timeout;
        helper_timeout = -1; /* reopening is an open and a layout */
        if (is_open || is_meta) r = -1;
        else if (last_open[0] && ask_once(tmp, sizeof tmp, last_open) != 1) r = -1;
        else if (!is_layout && last_layout[0] && ask_once(tmp, sizeof tmp, last_layout) != 1) r = -1;
        else { helper_timeout = t; r = ask_once(reply, n, cmd); }
    }
    if (r == 1 && is_open) { snprintf(last_open, sizeof last_open, "%s", cmd); last_layout[0] = 0; }
    if (r == 1 && is_layout) snprintf(last_layout, sizeof last_layout, "%s", cmd);
    return r == 1;
}

/* The i-th tab-separated field of a line. */
static void field(const char *line, int i, char *out, int n) {
    const char *p = line;
    while (i-- > 0 && p) { p = strchr(p, '\t'); if (p) p++; }
    if (!p) { out[0] = 0; return; }
    const char *e = strchr(p, '\t');
    int len = e ? (int)(e - p) : (int)strlen(p);
    snprintf(out, n, "%.*s", len, p);
}
static int field_int(const char *line, int i) { char b[32]; field(line, i, b, sizeof b); return atoi(b); }
static float field_float(const char *line, int i) { char b[32]; field(line, i, b, sizeof b); return (float)atof(b); }

/* ---- grey images ------------------------------------------------------------------ */

typedef struct { int w, h; unsigned char *px; } image;

static int read_pgm(const char *path, image *im) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int w = 0, h = 0, mx = 0;
    char magic[3] = "";
    if (fscanf(f, "%2s", magic) != 1 || strcmp(magic, "P5")) { fclose(f); return -1; }
    int vals[3], k = 0;
    while (k < 3) {
        int c = fgetc(f);
        if (c == EOF) { fclose(f); return -1; }
        if (c == '#') { while ((c = fgetc(f)) != '\n' && c != EOF) {} continue; }
        if (c >= '0' && c <= '9') {
            char number[24];
            ungetc(c, f);
            if (fscanf(f, "%23[0-9]", number) != 1) { fclose(f); return -1; }
            unsigned long v = strtoul(number, 0, 10);
            if (v > 67108864UL) { fclose(f); return -1; }
            vals[k++] = (int)v;
        }
    }
    fgetc(f);
    w = vals[0]; h = vals[1]; mx = vals[2];
    if (w <= 0 || h <= 0 || mx != 255 || w > 67108864 / h) { fclose(f); return -1; }
    size_t bytes = (size_t)w * h;
    struct stat st;
    if (fstat(fileno(f), &st) || st.st_size < (off_t)bytes) { fclose(f); return -1; }
    unsigned char *px = malloc(bytes);
    if (!px) { fclose(f); return -1; }
    size_t got = fread(px, 1, bytes, f);
    fclose(f);
    if (got != bytes) { free(px); return -1; }
    free(im->px);
    im->px = px; im->w = w; im->h = h;
    return 0;
}

/* Comics are pictures: their greys are dithered between the panel's 16
 * levels, so shading comes out smooth instead of in bands. */
static int blit_dither;

/* Copies part of an image into the page at (dx, dy), clipped to the view. */
static void blit(const image *im, int sx, int sy, int w, int h, int dx, int dy) {
    for (int j = 0; j < h; j++) {
        int y = dy + j, iy = sy + j;
        if (y < 0 || y >= VIEW_H || iy < 0 || iy >= im->h) continue;
        for (int i = 0; i < w; i++) {
            int x = dx + i, ix = sx + i;
            if (x < 0 || x >= W || ix < 0 || ix >= im->w) continue;
            int v = ink[im->px[iy * im->w + ix]];
            fb[y * PITCH + x] = blit_dither ? shade(x, y, v) : v;
        }
    }
}

/* Draws region (sx, sy, w, h) of an image scaled to fit the view, centred:
 * averaged when it shrinks, interpolated when it grows. For comic panels. */
static void blit_fit(const image *im, int sx, int sy, int w, int h) {
    if (w <= 0 || h <= 0) return;
    float f = fminf((float)W / w, (float)VIEW_H / h), inv = 1.0f / f;
    int dw = (int)(w * f), dh = (int)(h * f), dx = (W - dw) / 2, dy = (VIEW_H - dh) / 2;
    int k = inv > 1.5f ? (int)(inv + 0.5f) : 1; /* the box averaged per pixel when shrinking */
    for (int j = 0; j < dh; j++) {
        int y = dy + j;
        if (y < 0 || y >= VIEW_H) continue;
        float fy = sy + (j + 0.5f) * inv - 0.5f;
        unsigned char *row = fb + y * PITCH;
        for (int i = 0; i < dw; i++) {
            int x = dx + i, v;
            if (x < 0 || x >= W) continue;
            float fx = sx + (i + 0.5f) * inv - 0.5f;
            if (k > 1) {
                int x0 = (int)(fx - k / 2.0f + 0.5f), y0 = (int)(fy - k / 2.0f + 0.5f), sum = 0, n = 0;
                for (int b = y0; b < y0 + k; b++) {
                    if (b < 0 || b >= im->h) continue;
                    const unsigned char *src = im->px + b * im->w;
                    for (int a = x0; a < x0 + k; a++) if (a >= 0 && a < im->w) { sum += src[a]; n++; }
                }
                v = n ? sum / n : 255;
            } else {
                int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
                float ax = fx - x0, ay = fy - y0;
                int x1 = x0 + 1, y1 = y0 + 1;
                if (x0 < 0) x0 = 0;
                if (y0 < 0) y0 = 0;
                if (x1 >= im->w) x1 = im->w - 1;
                if (y1 >= im->h) y1 = im->h - 1;
                if (x0 >= im->w) x0 = im->w - 1;
                if (y0 >= im->h) y0 = im->h - 1;
                const unsigned char *r0 = im->px + y0 * im->w, *r1 = im->px + y1 * im->w;
                float top = r0[x0] + (r0[x1] - r0[x0]) * ax, bot = r1[x0] + (r1[x1] - r1[x0]) * ax;
                v = (int)(top + (bot - top) * ay + 0.5f);
            }
            row[x] = blit_dither ? shade(x, y, v) : (unsigned char)v;
        }
    }
}

/* ---- the book --------------------------------------------------------------------- */

typedef struct {
    char path[512], title[200], author[120];
    int pages, reflow, page, em, mode, part, nparts, comic; /* mode: 0 whole page, 1 columns, 2 panels */
    int turn; /* UPRIGHT, TURNED_RIGHT or TURNED_LEFT, from eink.h */
    int marks[100], nmarks;
    long opened;
} book;
static book bk;

static unsigned long fnv(const char *s) {
    unsigned long h = 2166136261u;
    while (*s) h = (h ^ (unsigned char)*s++) * 16777619u;
    return h;
}
/* The file beside the reader state for doc with the extension ext, such as ".txt". */
static void state_path(const char *doc, const char *ext, char *out, int n) { snprintf(out, n, STATE_DIR "/%08lx%s", fnv(doc), ext); }

/* Returns 0 when the state is saved. */
static int save_book(const book *b) {
    char p[600];
    mkdir(STATE_DIR, 0755);
    state_path(b->path, ".txt", p, sizeof p);
    FILE *f = save_begin(p);
    if (!f) return -1;
    fprintf(f, "path %s\ntitle %s\nauthor %s\npage %d\npages %d\nem %d\nmode %d\nturn %d\nopened %ld\n", b->path, b->title,
            b->author, b->page, b->pages, b->em, b->mode, b->turn, b->opened);
    for (int i = 0; i < b->nmarks; i++) fprintf(f, "mark %d\n", b->marks[i]);
    return save_end(f, p, 0);
}
static void save_state(void) { save_book(&bk); }

/* Fills in what a state file holds: path, title, author, page, size, view,
 * orientation, bookmarks. */
static void load_state_file(const char *p, book *b) {
    char line[700];
    FILE *f = fopen(p, "r");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        char *v = strchr(line, ' ');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(line, "path")) snprintf(b->path, sizeof b->path, "%s", v);
        else if (!strcmp(line, "title")) snprintf(b->title, sizeof b->title, "%s", v);
        else if (!strcmp(line, "author")) snprintf(b->author, sizeof b->author, "%s", v);
        else if (!strcmp(line, "page")) b->page = atoi(v);
        else if (!strcmp(line, "pages")) b->pages = atoi(v);
        else if (!strcmp(line, "em")) b->em = atoi(v);
        else if (!strcmp(line, "mode")) b->mode = atoi(v);
        else if (!strcmp(line, "turn")) { int t = atoi(v); if (t >= 0 && t < COUNT(TURNS)) b->turn = t; }
        else if (!strcmp(line, "opened")) b->opened = atol(v);
        else if (!strcmp(line, "mark") && b->nmarks < 100) b->marks[b->nmarks++] = atoi(v);
    }
    fclose(f);
}
/* What was saved for doc. The path stays doc's own. */
static void load_state(const char *doc, book *b) {
    char p[600];
    state_path(doc, ".txt", p, sizeof p);
    load_state_file(p, b);
    snprintf(b->path, sizeof b->path, "%s", doc);
}

static void file_title(const char *path, char *out, int n) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    snprintf(out, n, "%s", base);
    char *dot = strrchr(out, '.');
    if (dot && dot != out) *dot = 0;
    for (char *c = out; *c; c++) if (*c == '_') *c = ' ';
}

static unsigned be32(const unsigned char *p) { return (unsigned)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

/* Copies n bytes of MOBI text as UTF-8. Older files are CP1252; their bytes
 * above 0x7F are taken as Latin-1, which is right for nearly all of them. */
static void mobi_text(const unsigned char *s, unsigned n, int utf8, char *out, int size) {
    int o = 0;
    for (unsigned i = 0; i < n && s[i] && o < size - 3; i++) {
        unsigned char c = s[i];
        if (utf8 || c < 0x80) out[o++] = (char)(c == '\t' || c == '\n' || c == '\r' ? ' ' : c);
        else { out[o++] = (char)(0xC0 | c >> 6); out[o++] = (char)(0x80 | (c & 0x3F)); }
    }
    out[o] = 0;
}

/* The title and author of a MOBI file, from the EXTH header in its first
 * record. MuPDF converts a whole MOBI to read it (about 1.7 s on a PW4) and
 * drops its metadata, so this reads the few bytes itself. Leaves title and
 * author empty when the file has none. */
static void mobi_meta(const char *path, char *title, int tn, char *author, int an) {
    title[0] = author[0] = 0;
    FILE *f = fopen(path, "rb");
    unsigned char h[86], r[65536];
    if (!f) return;
    unsigned off0 = 0, off1 = 0;
    size_t len = 0;
    if (fread(h, 1, sizeof h, f) == sizeof h && !memcmp(h + 60, "BOOKMOBI", 8) && (h[76] << 8 | h[77]) > 1) {
        off0 = be32(h + 78);
        unsigned char nx[4];
        if (!fseek(f, 86, SEEK_SET) && fread(nx, 1, 4, f) == 4) off1 = be32(nx);
        if (off1 > off0 && !fseek(f, off0, SEEK_SET)) len = fread(r, 1, off1 - off0 < sizeof r ? off1 - off0 : sizeof r, f);
    }
    fclose(f);
    if (len < 0x84 || memcmp(r + 16, "MOBI", 4)) return;
    int utf8 = be32(r + 28) == 65001;
    unsigned mlen = be32(r + 20), name = be32(r + 0x54), nlen = be32(r + 0x58);
    if (name < len && nlen <= len - name) mobi_text(r + name, nlen, utf8, title, tn);
    if (mlen > len - 28 || !(be32(r + 0x80) & 0x40)) return;
    size_t x = 16 + (size_t)mlen;
    if (memcmp(r + x, "EXTH", 4)) return;
    unsigned exth_len = be32(r + x + 4);
    if (exth_len < 12) return;
    size_t end = exth_len > len - x ? len : x + exth_len;
    unsigned count = be32(r + x + 8);
    size_t p = x + 12;
    for (unsigned i = 0; i < count && p + 8 <= end; i++) {
        unsigned type = be32(r + p), rl = be32(r + p + 4);
        if (rl < 8 || rl > end - p) break;
        /* 100 author, 503 the updated title; a second author is left out */
        if (type == 100 && !author[0]) mobi_text(r + p + 8, rl - 8, utf8, author, an);
        if (type == 503) mobi_text(r + p + 8, rl - 8, utf8, title, tn);
        p += rl;
    }
}

/* The title and author inside a book, for the library. They are kept in a
 * .meta file beside the book's state, with the file's size and time, so each
 * book is read once and again only when the file changes. Returns 1 when
 * the book had to be read. */
static int book_meta(const char *path, char *title, int tn, char *author, int an) {
    char p[600], line[400];
    struct stat st;
    title[0] = author[0] = 0;
    if (stat(path, &st)) return 0;
    state_path(path, ".meta", p, sizeof p);
    FILE *f = fopen(p, "r");
    long size = -1, mtime = -1;
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        if (!strncmp(line, "size ", 5)) size = atol(line + 5);
        else if (!strncmp(line, "mtime ", 6)) mtime = atol(line + 6);
        else if (!strncmp(line, "title ", 6)) snprintf(title, tn, "%s", line + 6);
        else if (!strncmp(line, "author ", 7)) snprintf(author, an, "%s", line + 7);
    }
    if (f) fclose(f);
    if (size == (long)st.st_size && mtime == (long)st.st_mtime) return 0;
    title[0] = author[0] = 0;
    const char *dot = strrchr(path, '.');
    char r[1200];
    if (dot && !strcasecmp(dot, ".mobi")) mobi_meta(path, title, tn, author, an);
    else if (!(dot && !strcasecmp(dot, ".txt")) && ask(r, sizeof r, "meta\t%s", path)) {
        field(r, 1, title, tn);
        field(r, 2, author, an);
    }
    /* saved also when nothing was found, so a book without details or one
     * the helper can't read isn't tried again on every visit */
    mkdir(STATE_DIR, 0755);
    if ((f = save_begin(p))) {
        fprintf(f, "size %ld\nmtime %ld\ntitle %s\nauthor %s\n", (long)st.st_size, (long)st.st_mtime, title, author);
        save_end(f, p, 0);
    }
    return 1;
}

static int marked(int page) {
    for (int i = 0; i < bk.nmarks; i++) if (bk.marks[i] == page) return i;
    return -1;
}

/* ---- laying out a page ---------------------------------------------------------- */

/* What the current page shows: one image and, for PDFs, the region of it
 * that each part of the page uses. */
static image pg;
static int pg_page = -1, pg_mode = -1, pg_em = -1;
/* pg's pixels per point, and where its pixel (0, 0) is on the screen */
static float pg_scale = 1;
static int pg_x, pg_y;
typedef struct { int x, y, w, h; } region;
static region parts[24];

static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

/* Finds the printed area of a PDF page from a small render, in points. */
static int content_box(int page, float pw, float ph, float *bx0, float *by0, float *bx1, float *by1, float *split) {
    char r[256];
    const float s = 0.4f;
    *bx0 = 0; *by0 = 0; *bx1 = pw; *by1 = ph; *split = -1;
    if (!ask(r, sizeof r, "render\t%d\t%.3f\t%s", page, s, THUMB_PGM)) return -1;
    image t = {0, 0, 0};
    if (read_pgm(THUMB_PGM, &t)) return -1;
    int x0 = t.w, y0 = t.h, x1 = -1, y1 = -1;
    int *colsum = calloc(t.w, sizeof(int));
    for (int y = 0; y < t.h; y++)
        for (int x = 0; x < t.w; x++)
            if (t.px[y * t.w + x] < 200) {
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
                colsum[x]++;
            }
    if (x1 > x0 && y1 > y0) {
        *bx0 = clampf((x0 - 4) / s, 0, pw); *bx1 = clampf((x1 + 5) / s, 0, pw);
        *by0 = clampf((y0 - 4) / s, 0, ph); *by1 = clampf((y1 + 5) / s, 0, ph);
        /* a gutter: the emptiest column in the middle third of the text */
        int a = x0 + (x1 - x0) * 35 / 100, b = x0 + (x1 - x0) * 65 / 100, best = -1, bestv = 1 << 30;
        for (int x = a; x <= b; x++) {
            int v = colsum[x] + (x > 0 ? colsum[x - 1] : 0) + (x + 1 < t.w ? colsum[x + 1] : 0);
            if (v < bestv) { bestv = v; best = x; }
        }
        if (best >= 0 && bestv <= (y1 - y0) / 40) *split = best / s;
    }
    free(colsum);
    free(t.px);
    return 0;
}

/* ---- comic panels ----------------------------------------------------------------- */

/* Finds the panels on a comic page by cutting it along its gutters, the
 * blank strips between panels: first into rows, then each row into
 * columns, and again inside those, so the order is the reading order (top
 * to bottom, left to right). Gutters can be white or black; the page's
 * border says which. Works on a small render, in its pixels. */
#define PN_MAX 23
typedef struct { int x0, y0, x1, y1; } pbox;
static const unsigned char *pn_px;
static int pn_w, pn_dark, pn_gap;
static pbox pn_out[64];
static int pn_n;

static int pn_ink(int x, int y) { int v = pn_px[y * pn_w + x]; return pn_dark ? v > 60 : v < 225; }
static int pn_count(int vertical, int i, int a0, int a1) {
    int n = 0;
    for (int k = a0; k < a1; k++) n += vertical ? pn_ink(i, k) : pn_ink(k, i);
    return n;
}

/* Shrinks a box to the ink inside it. 0 when nothing worth showing is left. */
static int pn_trim(pbox *b) {
    int tw = (b->x1 - b->x0) / 100, th = (b->y1 - b->y0) / 100;
    while (b->y0 < b->y1 && pn_count(0, b->y0, b->x0, b->x1) <= tw) b->y0++;
    while (b->y1 > b->y0 && pn_count(0, b->y1 - 1, b->x0, b->x1) <= tw) b->y1--;
    while (b->x0 < b->x1 && pn_count(1, b->x0, b->y0, b->y1) <= th) b->x0++;
    while (b->x1 > b->x0 && pn_count(1, b->x1 - 1, b->y0, b->y1) <= th) b->x1--;
    return b->x1 - b->x0 > 6 && b->y1 - b->y0 > 6;
}

static void pn_cut(pbox b, int vertical, int depth) {
    if (!pn_trim(&b)) return;
    for (int pass = 0; pass < 2; pass++, vertical = !vertical) {
        int a0 = vertical ? b.x0 : b.y0, a1 = vertical ? b.x1 : b.y1;
        int c0 = vertical ? b.y0 : b.x0, c1 = vertical ? b.y1 : b.x1;
        int tol = (c1 - c0) / 100; /* a balloon tail or a stray line may cross a gutter */
        int cuts[33], nc = 0, start = a0, run = 0;
        for (int i = a0; i < a1; i++) {
            if (pn_count(vertical, i, c0, c1) <= tol) { run++; continue; }
            if (run >= pn_gap && nc < 32) { cuts[nc++] = start; cuts[nc++] = i - run; start = i; }
            run = 0;
        }
        if (nc == 0 || depth >= 5) continue;
        if (nc < 32) { cuts[nc++] = start; cuts[nc++] = a1; }
        for (int k = 0; k + 1 < nc; k += 2) {
            pbox s = b;
            if (vertical) { s.x0 = cuts[k]; s.x1 = cuts[k + 1]; } else { s.y0 = cuts[k]; s.y1 = cuts[k + 1]; }
            pn_cut(s, !vertical, depth + 1);
        }
        return;
    }
    if (pn_n < (int)(sizeof pn_out / sizeof *pn_out)) pn_out[pn_n++] = b;
}

/* Fills out[] with the panels of a w x h grey image in reading order and
 * returns how many. Fewer than 2 means the page is best seen whole. */
static int find_panels(const image *t, pbox *out) {
    long edge = 0, ne = 0;
    for (int x = 0; x < t->w; x++) { edge += t->px[x] + t->px[(t->h - 1) * t->w + x]; ne += 2; }
    for (int y = 0; y < t->h; y++) { edge += t->px[y * t->w] + t->px[y * t->w + t->w - 1]; ne += 2; }
    pn_px = t->px; pn_w = t->w; pn_dark = edge / ne < 110;
    pn_gap = (t->w > t->h ? t->w : t->h) / 150;
    if (pn_gap < 2) pn_gap = 2;
    pn_n = 0;
    pbox page = {0, 0, t->w, t->h};
    pn_cut(page, 0, 0);
    if (pn_n < 2) return 0;
    /* Specks (a sound effect between panels, a page number) join the panel
     * before them instead of getting a screen of their own. */
    long area = 0;
    for (int i = 0; i < pn_n; i++) area += (long)(pn_out[i].x1 - pn_out[i].x0) * (pn_out[i].y1 - pn_out[i].y0);
    int n = 0;
    for (int i = 0; i < pn_n; i++) {
        pbox b = pn_out[i];
        long a = (long)(b.x1 - b.x0) * (b.y1 - b.y0);
        int tiny = a * 33 < area;
        if (tiny && (n > 0 || i + 1 < pn_n)) {
            pbox *m = n > 0 ? &out[n - 1] : &pn_out[i + 1];
            if (b.x0 < m->x0) m->x0 = b.x0;
            if (b.y0 < m->y0) m->y0 = b.y0;
            if (b.x1 > m->x1) m->x1 = b.x1;
            if (b.y1 > m->y1) m->y1 = b.y1;
            continue;
        }
        if (n < PN_MAX) out[n++] = b;
    }
    return n >= 2 ? n : 0;
}

/* Renders the current page if needed and works out its parts. */
static int prepare(void) {
    char r[256];
    if (pg_page == bk.page && pg_mode == bk.mode && pg_em == bk.em) return 0;
    if (bk.reflow) {
        if (!ask(r, sizeof r, "render\t%d\t1\t%s", bk.page, PAGE_PGM) || read_pgm(PAGE_PGM, &pg)) return -1;
        pg_scale = 1;
        bk.nparts = 1;
        parts[0] = (region){0, 0, pg.w, pg.h};
    } else {
        if (!ask(r, sizeof r, "bounds\t%d", bk.page)) return -1;
        float pw = field_float(r, 1), ph = field_float(r, 2), x0, y0, x1, y1, split;
        content_box(bk.page, pw, ph, &x0, &y0, &x1, &y1, &split);
        float bw = x1 - x0, bh = y1 - y0;
        if (bk.comic && bk.mode == 2) {
            /* Panels: the whole page first, then each panel. The page is
             * rendered once, sharp enough for the most zoomed panel (within
             * reason), and every part is scaled from that. */
            float ts = 600.0f / fmaxf(pw, ph);
            pbox pb[PN_MAX];
            int np = 0;
            image t = {0, 0, 0};
            if (ask(r, sizeof r, "render\t%d\t%.4f\t%s", bk.page, ts, THUMB_PGM) && !read_pgm(THUMB_PGM, &t)) np = find_panels(&t, pb);
            free(t.px);
            float s0 = fminf(W / bw, VIEW_H / bh), smax = s0, pad = 3;
            float fp[PN_MAX][4];
            for (int i = 0; i < np; i++) {
                fp[i][0] = clampf((pb[i].x0 - pad) / ts, 0, pw); fp[i][1] = clampf((pb[i].y0 - pad) / ts, 0, ph);
                fp[i][2] = clampf((pb[i].x1 + pad) / ts, 0, pw); fp[i][3] = clampf((pb[i].y1 + pad) / ts, 0, ph);
                smax = fmaxf(smax, fminf(W / (fp[i][2] - fp[i][0]), VIEW_H / (fp[i][3] - fp[i][1])));
            }
            float S = fminf(smax, fminf(3 * s0, sqrtf(20e6f / (pw * ph))));
            if (S < s0) S = s0;
            if (!ask(r, sizeof r, "render\t%d\t%.4f\t%s", bk.page, S, PAGE_PGM) || read_pgm(PAGE_PGM, &pg)) return -1;
            pg_scale = S;
            parts[0] = (region){(int)(x0 * S), (int)(y0 * S), (int)(bw * S), (int)(bh * S)};
            for (int i = 0; i < np; i++)
                parts[i + 1] = (region){(int)(fp[i][0] * S), (int)(fp[i][1] * S), (int)((fp[i][2] - fp[i][0]) * S), (int)((fp[i][3] - fp[i][1]) * S)};
            bk.nparts = 1 + np;
        } else if (bk.mode == 0 || bk.mode == 2) {
            float s = fminf(W / bw, VIEW_H / bh) * 0.99f;
            if (!ask(r, sizeof r, "render\t%d\t%.4f\t%s", bk.page, s, PAGE_PGM) || read_pgm(PAGE_PGM, &pg)) return -1;
            pg_scale = s;
            bk.nparts = 1;
            parts[0] = (region){(int)(x0 * s), (int)(y0 * s), (int)(bw * s), (int)(bh * s)};
        } else {
            /* Columns: each column the width of the screen, cut into screens
             * that overlap a little so no line is lost between them. */
            float cx[3] = {x0, split > 0 ? split : x1, x1};
            int ncol = split > 0 ? 2 : 1;
            float widest = 0;
            for (int c = 0; c < ncol; c++) widest = fmaxf(widest, cx[c + 1] - cx[c]);
            float s = (W - 16) / widest;
            if (!ask(r, sizeof r, "render\t%d\t%.4f\t%s", bk.page, s, PAGE_PGM) || read_pgm(PAGE_PGM, &pg)) return -1;
            pg_scale = s;
            int view = VIEW_H, overlap = 60, n = 0, colh = (int)(bh * s);
            for (int c = 0; c < ncol && n < 24; c++) {
                int px0 = (int)(cx[c] * s), pw2 = (int)((cx[c + 1] - cx[c]) * s);
                for (int y = 0; n < 24; y += view - overlap) {
                    int h = colh - y < view ? colh - y : view;
                    parts[n++] = (region){px0, (int)(y0 * s) + y, pw2, h};
                    if (y + view >= colh) break;
                }
            }
            bk.nparts = n;
        }
    }
    pg_page = bk.page; pg_mode = bk.mode; pg_em = bk.em;
    if (bk.part < 0 || bk.part >= bk.nparts) bk.part = bk.part < 0 ? bk.nparts - 1 : 0;
    return 0;
}

/* ---- drawing the page ----------------------------------------------------------- */

static void ribbon(int x, int y, int filled) {
    float pts[] = {x, y, x + 44, y, x + 44, y + 70, x + 22, y + 52, x, y + 70};
    if (filled) poly_fill(pts, 5, BLACK);
    else for (int i = 0; i < 5; i++) line(pts[2 * i], pts[2 * i + 1], pts[(2 * i + 2) % 10], pts[(2 * i + 3) % 10], 3, BLACK);
}

static void draw_footer(void) {
    char right[64], t[220];
    fill(0, VIEW_H, W, FOOT, WHITE);
    int px = MARGIN + (int)((W - 2 * MARGIN) * (bk.page + 1.0f) / (bk.pages ? bk.pages : 1));
    fill(MARGIN, VIEW_H + 6, W - 2 * MARGIN, 2, 0xC0);
    fill(MARGIN, VIEW_H + 5, px - MARGIN, 4, 0x40);
    if (bk.nparts > 1) snprintf(right, sizeof right, "%d of %d  \xC2\xB7  %d/%d", bk.page + 1, bk.pages, bk.part + 1, bk.nparts);
    else snprintf(right, sizeof right, "%d of %d", bk.page + 1, bk.pages);
    text_right(&f_ui, 26, W - MARGIN, VIEW_H + 18, right, 0x50);
    text_fit(&f_ui, 26, bk.title, W - 2 * MARGIN - text_width(&f_ui, 26, right) - 40, t, sizeof t);
    text(&f_ui, 26, MARGIN, VIEW_H + 18, t, 0x50);
}

static void paint_highlights(void); /* highlightui.h */
static void draw_page(void) {
    fill(0, 0, W, VIEW_H, WHITE);
    if (prepare()) {
        text_center(&f_ui_bold, 40, W / 2, VIEW_H / 2 - 30, "This page could not be drawn.", BLACK);
    } else {
        region p = parts[bk.part];
        blit_dither = bk.comic;
        ink_set(bk.comic ? 1 : WEIGHTS[style.weight].gamma);
        if (bk.comic && bk.mode == 2) {
            blit_fit(&pg, p.x, p.y, p.w, p.h);
        } else {
            int dx = (W - p.w) / 2, dy = bk.reflow ? 0 : (VIEW_H - p.h) / 2;
            if (!bk.reflow && bk.mode == 1) dy = 0;
            blit(&pg, p.x, p.y, p.w, p.h, dx, dy);
            pg_x = dx - p.x;
            pg_y = dy - p.y;
        }
        blit_dither = 0;
        paint_highlights();
    }
    if (marked(bk.page) >= 0) ribbon(W - 90, 0, 1);
    draw_footer();
}

/* ---- lists: library, contents, bookmarks ------------------------------------------ */

#define ROW_H 120
#define LIST_Y 170

/* note is a grey second line. It comes last, as lists fill items in order. */
typedef struct { char label[220], sub[120]; int value, depth; char note[120]; } item;

/* What pick() shows besides the list: the gear, Sort and Search buttons
 * in the header, and the library's books as covers in a grid. */
enum { PICK_GEAR = 1, PICK_SORT = 2, PICK_COVERS = 4, PICK_SEARCH = 8 };
/* In the library, below: an item's value is its book in lib, or for a
 * folder -1 - its place in shelf. */
static void cover_tile(int book, rect r);
static int cover_missing(int book);
static void cover_make(int book);

/* Covers are made once at the size of the biggest grid's, and drawn
 * smaller for the others. */
#define COVER_W 330
#define COVER_H 495

/* The covers grid that Grid chose: tw x th for each tile, with a cover of
 * up to cw x ch in it (2:3) and two lines of text under it. */
typedef struct { int cols, rows, tw, th, cw, ch; } grid;
static grid grid_now(void) {
    grid g = {GRIDS[style.grid].cols, GRIDS[style.grid].rows, 0, 0, 0, 0};
    g.tw = (W - 2 * MARGIN + 40) / g.cols;
    g.th = (H - 130 - LIST_Y - 8) / g.rows;
    g.cw = g.tw - 40;
    g.ch = g.cw * 3 / 2;
    if (g.ch > g.th - 84) { g.ch = g.th - 84; g.cw = g.ch * 2 / 3; }
    return g;
}

/* Where slot k of a page is, and so the area a press inverts. */
static rect pick_slot(int flags, int k) {
    if (flags & PICK_COVERS) {
        grid g = grid_now();
        int x = MARGIN - 12 + k % g.cols * g.tw + (g.tw - 40 - g.cw) / 2; /* centred when the height limits it */
        return (rect){x, LIST_Y + 8 + k / g.cols * g.th, g.cw + 24, g.th - 8};
    }
    return (rect){0, LIST_Y + k * ROW_H, W, ROW_H - 2};
}
static int pick_hit(int flags, int per, int x, int y) {
    for (int k = 0; k < per; k++) if (hit(pick_slot(flags, k), x, y)) return k;
    return -1;
}

/* Shows a paged list and returns the index tapped, -1 for Back, -2 for
 * the gear, -3 for Sort or -4 for Search (with those flags). With held, a finger that
 * rests on an item also returns it, and sets *held. With PICK_COVERS the
 * items are books in lib, drawn as covers; covers not made yet are made
 * after the page shows, one at a time until a finger touches the screen. */
static int pick(const char *title, item *it, int n, const char *empty, int start, int flags, int *held) {
    if (held) *held = 0;
    int per = flags & PICK_COVERS ? GRIDS[style.grid].cols * GRIDS[style.grid].rows : (H - LIST_Y - 150) / ROW_H, top = start >= 0 ? start / per * per : 0;
    const rect prev_b = {MARGIN, H - 120, 220, 90}, next_b = {W - MARGIN - 220, H - 120, 220, 90};
    const rect gear_b = {W - MARGIN - 110, 28, 120, 110}, sort_b = {W - MARGIN - 350, 43, 200, 80};
    const rect search_b = {W - MARGIN - 480, 28, 120, 110};
    int first = 1;
    for (;;) {
        header(title);
        if (flags & PICK_GEAR) icon_gear(gear_b.x + gear_b.w / 2.0f, gear_b.y + gear_b.h / 2.0f, 96);
        if (flags & PICK_SORT) pill(sort_b, "Sort", 0);
        if (flags & PICK_SEARCH) icon_search(search_b.x + search_b.w / 2.0f, search_b.y + search_b.h / 2.0f, 96);
        if (!n) text(&f_ui, 36, MARGIN, LIST_Y + 40, empty, 0x50);
        for (int i = top; i < n && i < top + per; i++) {
            if (flags & PICK_COVERS) { cover_tile(it[i].value, pick_slot(flags, i - top)); continue; }
            int y = LIST_Y + (i - top) * ROW_H, x = MARGIN + it[i].depth * 34;
            char fit[240];
            int subw = it[i].sub[0] ? text_width(&f_ui, 28, it[i].sub) + 30 : 0;
            text_fit(it[i].depth ? &f_ui : &f_ui_bold, 36, it[i].label, W - MARGIN - x - subw, fit, sizeof fit);
            text(it[i].depth ? &f_ui : &f_ui_bold, 36, x, y + (it[i].note[0] ? 8 : 22), fit, BLACK);
            if (it[i].note[0]) {
                text_fit(&f_ui, 28, it[i].note, W - MARGIN - x - subw, fit, sizeof fit);
                text(&f_ui, 28, x, y + 62, fit, 0x50);
            }
            if (it[i].sub[0]) text_right(&f_ui, 28, W - MARGIN, y + 30, it[i].sub, 0x60);
            fill(MARGIN, y + ROW_H - 2, W - 2 * MARGIN, 1, 0xB0);
        }
        if (top > 0) pill(prev_b, "Previous", 0);
        if (top + per < n) pill(next_b, "Next", 0);
        if (n > per) {
            char pgs[32];
            snprintf(pgs, sizeof pgs, "%d / %d", top / per + 1, (n + per - 1) / per);
            text_center(&f_ui, 30, W / 2, H - 92, pgs, 0x50);
        }
        /* the list replaces a whole other screen; covers are pictures, and a
         * partial update over the last page's would leave them ghosting */
        if (first || flags & PICK_COVERS) flip_flash();
        else flip();
        first = 0;
        for (int i = top; flags & PICK_COVERS && i < n && i < top + per; i++) {
            if (!cover_missing(it[i].value)) continue;
            input_read();
            if (evq_head != evq_tail) break; /* the reader comes first */
            cover_make(it[i].value);
            rect r = pick_slot(flags, i - top);
            fill(r.x, r.y, r.w, r.h, WHITE);
            cover_tile(it[i].value, r);
            refresh(r.x, r.y, r.w, r.h, WF_GC16, 0, 0);
        }
        for (;;) {
            event e = input_wait(-1);
            if (e.type == EV_POWER) { sleep_now(); continue; }
            if (e.type == EV_DOWN) {
                int k = pick_hit(flags, per, e.x, e.y);
                if (hit(back_btn, e.x, e.y)) press_on(back_btn);
                else if (flags & PICK_GEAR && hit(gear_b, e.x, e.y)) press_on(gear_b);
                else if (flags & PICK_SORT && hit(sort_b, e.x, e.y)) press_on(sort_b);
                else if (flags & PICK_SEARCH && hit(search_b, e.x, e.y)) press_on(search_b);
                else if (top > 0 && hit(prev_b, e.x, e.y)) press_on(prev_b);
                else if (top + per < n && hit(next_b, e.x, e.y)) press_on(next_b);
                else if (k >= 0 && top + k < n) {
                    press_on(pick_slot(flags, k));
                    event next = held ? input_wait(HOLD_MS) : (event){EV_NONE, 0, 0, 0, 0};
                    if (held && next.type == EV_NONE) {
                        /* the lift that follows is not a tap on what opens next */
                        do next = input_wait(-1); while (next.type != EV_TAP && next.type != EV_POWER);
                        if (next.type == EV_POWER) { press_off(); sleep_now(); continue; }
                        press_forget();
                        *held = 1;
                        return top + k;
                    }
                    if (next.type == EV_POWER) { press_off(); sleep_now(); continue; }
                    if (next.type != EV_NONE) e = next;
                }
            }
            if (e.type != EV_TAP) continue;
            press_forget();
            if (hit(back_btn, e.x, e.y)) return -1;
            if (flags & PICK_GEAR && hit(gear_b, e.x, e.y)) return -2;
            if (flags & PICK_SORT && hit(sort_b, e.x, e.y)) return -3;
            if (flags & PICK_SEARCH && hit(search_b, e.x, e.y)) return -4;
            if (top > 0 && hit(prev_b, e.x, e.y)) { top -= per; break; }
            if (top + per < n && hit(next_b, e.x, e.y)) { top += per; break; }
            int k = pick_hit(flags, per, e.x, e.y);
            if (k >= 0 && top + k < n) return top + k;
            press_off();
        }
    }
}

static int show_contents(void) {
    static item it[400];
    char line[600];
    int n = 0;
    if (rin < 0) return -1;
    if (write(rin, "outline\n", 8) < 0) return -1;
    while (helper_line(line, sizeof line)) {
        if (!strncmp(line, "ok", 2) || !strncmp(line, "err", 3)) break;
        if (line[0] != 'o' || n >= 400) continue;
        it[n].depth = field_int(line, 1);
        if (it[n].depth > 3) it[n].depth = 3;
        it[n].value = field_int(line, 2);
        field(line, 3, it[n].label, sizeof it[n].label);
        if (it[n].value >= 0) snprintf(it[n].sub, sizeof it[n].sub, "%d", it[n].value + 1);
        else it[n].sub[0] = 0;
        n++;
    }
    int k = pick("Contents", it, n, "This book has no table of contents.", -1, 0, 0);
    return k >= 0 && it[k].value >= 0 ? it[k].value : -1;
}

static int show_marks(void) {
    static item it[100];
    char r[400];
    for (int a = 1; a < bk.nmarks; a++) /* in page order */
        for (int b = a; b > 0 && bk.marks[b - 1] > bk.marks[b]; b--) { int t = bk.marks[b]; bk.marks[b] = bk.marks[b - 1]; bk.marks[b - 1] = t; }
    for (int i = 0; i < bk.nmarks; i++) {
        it[i].depth = 0;
        it[i].value = bk.marks[i];
        if (ask(r, sizeof r, "text\t%d", bk.marks[i])) field(r, 1, it[i].label, sizeof it[i].label);
        if (!it[i].label[0]) snprintf(it[i].label, sizeof it[i].label, "Page %d", bk.marks[i] + 1);
        snprintf(it[i].sub, sizeof it[i].sub, "page %d", bk.marks[i] + 1);
    }
    int k = pick("Bookmarks", it, bk.nmarks, "No bookmarks yet. Open the menu and tap the ribbon to add one.", -1, 0, 0);
    return k >= 0 ? it[k].value : -1;
}

/* ---- the menu --------------------------------------------------------------------- */

#define MENU_Y (H - 330)
static rect m_mark, m_text, m_find, m_slider, m_notes, m_b[4];
static int m_nb;

static void draw_menu(void) {
    char t[200], pgline[64];
    fill(0, 0, W, HEADER_H, WHITE);
    float cx = back_btn.x + 52, cy = back_btn.y + back_btn.h / 2.0f;
    ring(cx, cy, 34, 3, BLACK);
    line(cx + 8, cy - 15, cx - 8, cy, 5, BLACK);
    line(cx - 8, cy, cx + 8, cy + 15, 5, BLACK);
    text_fit(&f_serif_bold, 56, bk.title, W - 590, t, sizeof t);
    text(&f_serif_bold, 56, back_btn.x + 110, 46, t, BLACK);
    m_find = (rect){W - 400, 20, 110, 110}; /* a magnifier, to look a word up */
    ring(m_find.x + 50, m_find.y + 50, 22, 5, BLACK);
    line(m_find.x + 66, m_find.y + 66, m_find.x + 84, m_find.y + 84, 7, BLACK);
    m_text = (rect){W - 280, 20, 130, 110};
    text_center(&f_serif_bold, 56, m_text.x + m_text.w / 2, 46, "Aa", BLACK);
    m_mark = (rect){W - 140, 20, 110, 110};
    ribbon(W - 108, 40, marked(bk.page) >= 0);
    fill(0, HEADER_H - 2, W, 2, BLACK);

    fill(0, MENU_Y, W, H - MENU_Y, WHITE);
    fill(0, MENU_Y, W, 2, BLACK);
    snprintf(pgline, sizeof pgline, "Page %d of %d", bk.page + 1, bk.pages);
    text(&f_ui_bold, 32, MARGIN, MENU_Y + 28, pgline, BLACK);
    m_notes = bk.comic ? (rect){0, 0, 0, 0} : (rect){W - MARGIN - 260, MENU_Y + 14, 260, 64};
    if (!bk.comic) pill(m_notes, "Highlights", 0);
    m_slider = (rect){MARGIN, MENU_Y + 80, W - 2 * MARGIN, 80};
    int y = m_slider.y + 40, kx = MARGIN + (int)((W - 2 * MARGIN) * (bk.pages > 1 ? bk.page / (float)(bk.pages - 1) : 0));
    rrect_fill(MARGIN, y - 5, W - 2 * MARGIN, 10, 5, 0xC0);
    rrect_fill(MARGIN, y - 5, kx - MARGIN, 10, 5, BLACK);
    disc(kx, y, 22, BLACK);
    disc(kx, y, 11, WHITE);
    const char *lab[4];
    m_nb = 0;
    if (bk.reflow) { lab[m_nb++] = "A\xE2\x88\x92"; lab[m_nb++] = "A+"; }
    else if (bk.comic) lab[m_nb++] = bk.mode == 2 ? "Whole page" : "Panels";
    else lab[m_nb++] = bk.mode ? "Whole page" : "Columns";
    lab[m_nb++] = "Contents";
    lab[m_nb++] = "Bookmarks";
    int gap = 20, bw = (W - 2 * MARGIN - (m_nb - 1) * gap) / m_nb;
    for (int i = 0; i < m_nb; i++) {
        m_b[i] = (rect){MARGIN + i * (bw + gap), H - 130, bw, 96};
        pill(m_b[i], lab[i], 0);
    }
}

/* ---- looking words up ------------------------------------------------------------ */

static page_words words;

/* Reads the words on a page from MuPDF, each with its box on the screen as
 * the current page is drawn. The helper answers one w line per word and
 * then ok. */
static void load_words(int page) {
    char cmd[32], line[600], text[64];
    words.n = 0;
    int n = snprintf(cmd, sizeof cmd, "words\t%d\n", page);
    helper_timeout = HELPER_TIMEOUT_MS;
    if (rin < 0 || write(rin, cmd, n) < 0) return;
    while (helper_line(line, sizeof line) && line[0] == 'w') {
        int x0 = (int)(field_float(line, 2) * pg_scale) + pg_x, y0 = (int)(field_float(line, 3) * pg_scale) + pg_y;
        int x1 = (int)(field_float(line, 4) * pg_scale) + pg_x, y1 = (int)(field_float(line, 5) * pg_scale) + pg_y;
        int cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
        if (cx < 0 || cx >= W || cy < 0 || cy >= VIEW_H) continue; /* in another column strip */
        field(line, 6, text, sizeof text);
        words_add(&words, text, field_int(line, 1), (rect){x0, y0, x1 - x0 + 1, y1 - y0 + 1});
    }
}

/* Shows the entries for word over the page until the card is closed. Look
 * up on the card types another word, starting from this one. */
static void look_up(const char *word, int at_top, int whole) {
    char typed[WORD_MAX];
    snprintf(typed, sizeof typed, "%s", word);
    while (lookup_card(typed, at_top, VIEW_H, whole) == CARD_TYPE) {
        if (!text_entry("Look up", "Type a word to look up.", typed, sizeof typed, 0)) break;
        draw_page();
        at_top = 0;
        whole = 1;
    }
    draw_page();
    flip();
}

#include "highlightui.h"

/* A finger has rested on the page at (x, y): the word there turns black
 * until the finger lifts, and its card opens over the other half. A drag
 * first stretches it over a passage to highlight. */
static void hold_word(int x, int y) {
    char text[HL_TEXT];
    load_words(bk.page);
    int i = word_at(&words, x, y);
    if (i < 0) { while (input_wait(-1).type != EV_TAP) {} return; }
    selection s;
    int stretched = drag_selection(i, &s);
    selection_text(&words, s, text, sizeof text);
    if (stretched) passage_menu(s, text);
    else look_up(text, words.w[i].r.y > VIEW_H / 2, 0);
}

/* ---- reading ---------------------------------------------------------------------- */

static const char *title_hint; /* from arXiv, whose PDFs carry no title */
static int open_book(const char *path) {
    char r[1200];
    memset(&bk, 0, sizeof bk);
    snprintf(bk.path, sizeof bk.path, "%s", path);
    bk.em = EMS[style.size];
    bk.turn = style.turn;
    load_state(path, &bk);
    const char *dot = strrchr(path, '.');
    bk.comic = dot && (!strcasecmp(dot, ".cbz") || !strcasecmp(dot, ".cbt"));
    if (bk.comic && !bk.opened) bk.mode = COMIC_VIEWS[style.comic].mode;
    int saved_pages = bk.pages;
    if (!advanced_display()) bk.turn = UPRIGHT;
    screen_turn(bk.turn); /* before the layout, which takes W and VIEW_H */
    if (!ask(r, sizeof r, "open\t%s\t%d\t%d\t%d\t%s", path, W, VIEW_H, bk.em, style_file())) {
        screen_turn(UPRIGHT);
        return -1;
    }
    bk.pages = field_int(r, 1);
    bk.reflow = field_int(r, 2);
    char title[200], author[120];
    field(r, 3, title, sizeof title);
    field(r, 4, author, sizeof author);
    if (dot && !strcasecmp(dot, ".mobi") && !title[0] && !author[0]) mobi_meta(path, title, sizeof title, author, sizeof author);
    if (title[0]) snprintf(bk.title, sizeof bk.title, "%s", title);
    if (title_hint && title_hint[0]) snprintf(bk.title, sizeof bk.title, "%s", title_hint);
    if (!bk.title[0]) file_title(path, bk.title, sizeof bk.title);
    snprintf(bk.author, sizeof bk.author, "%s", author);
    /* the same font size gives the same pages; otherwise keep the place by fraction */
    if (saved_pages && saved_pages != bk.pages && bk.reflow) {
        bk.page = (int)((float)bk.page / saved_pages * bk.pages);
        for (int i = 0; i < bk.nmarks; i++) bk.marks[i] = (int)((float)bk.marks[i] / saved_pages * bk.pages);
    }
    if (bk.page >= bk.pages) bk.page = bk.pages - 1;
    if (bk.page < 0) bk.page = 0;
    bk.opened = (long)time(0);
    pg_page = -1;
    save_state();
    notes_load();
    return 0;
}

/* Lays the book out again at font size em, and in the current style when
 * restyle is set, which takes opening it again (see render.js). */
static void relayout(int em, int restyle) {
    char r[1200];
    int old = bk.pages ? bk.pages : 1;
    float frac = (float)bk.page / old;
    bk.em = em;
    if (restyle ? ask(r, sizeof r, "open\t%s\t%d\t%d\t%d\t%s", bk.path, W, VIEW_H, bk.em, style_file())
                : ask(r, sizeof r, "layout\t%d\t%d\t%d", W, VIEW_H, bk.em)) {
        bk.pages = field_int(r, 1);
        /* bookmarks keep their place in the book, not their page number */
        for (int i = 0; i < bk.nmarks; i++) bk.marks[i] = (int)((float)bk.marks[i] / old * bk.pages);
        bk.page = (int)(frac * bk.pages + 0.5f);
        if (bk.page >= bk.pages) bk.page = bk.pages - 1;
        if (bk.page < 0) bk.page = 0;
    }
    bk.part = 0;
    pg_page = -1;
}

static int em_index(void) {
    int k = 0;
    for (int i = 0; i < NEMS; i++) if (EMS[i] <= bk.em) k = i;
    return k;
}

/* ---- settings: Aa in a book, and the library's Settings page ---------------------- */

typedef struct { const char *label; int *value, count; } setting;
#define MAX_ROWS 9

static void setting_text(const setting *s, char *out, int n) {
    int v = *s->value;
    if (s->value == &style.font) snprintf(out, n, "%s", fonts[v].name);
    else if (s->value == &style.spacing) snprintf(out, n, "%s", SPACINGS[v]);
    else if (s->value == &style.margins) snprintf(out, n, "%s", MARGINS[v].name);
    else if (s->value == &style.justify) snprintf(out, n, "%s", JUSTIFY[v]);
    else if (s->value == &style.weight) snprintf(out, n, "%s", WEIGHTS[v].name);
    else if (s->value == &bk.turn || s->value == &style.turn) snprintf(out, n, "%s", TURNS[v]);
    else if (s->value == &style.comic) snprintf(out, n, "%s", COMIC_VIEWS[v].name);
    else if (s->value == &style.dict_size) snprintf(out, n, "%d", DICT_SIZES[v]);
    else if (s->value == &style.sort) snprintf(out, n, "%s", SORTS[v]);
    else if (s->value == &style.view) snprintf(out, n, "%s", VIEWS[v]);
    else if (s->value == &style.grid) snprintf(out, n, "%s", GRIDS[v].name);
    else if (s->value == &style.folders) snprintf(out, n, "%s", FOLDERS[v]);
    else if (s->value == &style.dict_font) snprintf(out, n, "%s", fonts[DICT_FONT0 + v].name);
    else if (s->value == &style.flash) {
        int saved = flash_pages, every;
        flash_pages = FLASHES[v];
        every = flash_every();
        flash_pages = saved;
        if (!v) snprintf(out, n, "Default, every %d", every);
        else if (every == 1) snprintf(out, n, "Every page");
        else snprintf(out, n, "Every %d pages", every);
    } else snprintf(out, n, "%d", EMS[v]); /* a font size */
}

/* A list of a setting's choices, the current one marked. A tap sets it;
 * Back leaves it as it was. */
static void choose_setting(const setting *s) {
    item *it = calloc(s->count, sizeof *it);
    if (!it) return;
    int was = *s->value;
    for (int v = 0; v < s->count; v++) {
        *s->value = v;
        setting_text(s, it[v].label, sizeof it[v].label);
        if (v == was) snprintf(it[v].sub, sizeof it[v].sub, "Current");
        it[v].value = v;
    }
    *s->value = was;
    int k = pick(s->label, it, s->count, "", was, 0, 0);
    if (k >= 0) *s->value = k;
    free(it);
}

/* One row per setting with its choice on a button, then a note and up to
 * four buttons, two to a line, under the rows. A tap on a row opens its
 * choices. Returns the button tapped, from 1, or 0 on Back. */
static int edit_settings(const char *title, setting *rows, int nr, const char *note, const char *const *actions, int nact) {
    rect row[MAX_ROWS], value[MAX_ROWS], act[4];
    int below = (note ? 110 : 40) + (nact + 1) / 2 * 130 + 40;
    int rh = LIST_Y + nr * ROW_H + below > H ? (H - LIST_Y - below) / nr : ROW_H; /* the rows and the buttons fit */
    for (int i = 0; i < nact; i++) {
        int w = (W - 2 * MARGIN - 30) / 2, last = i == nact - 1 && i % 2 == 0; /* an odd last one is full width */
        act[i] = (rect){MARGIN + i % 2 * (w + 30), LIST_Y + nr * rh + (note ? 110 : 40) + i / 2 * 130, last ? W - 2 * MARGIN : w, 100};
    }
    for (int i = 0; i < nr; i++) {
        int y = LIST_Y + i * rh;
        row[i] = (rect){MARGIN, y, W - 2 * MARGIN, rh};
        int ph = rh - 24 < 90 ? rh - 24 : 90; /* a gap to the rules when rows are short */
        value[i] = (rect){W - MARGIN - 420, y + (rh - ph) / 2, 420, ph};
    }
    for (;;) {
        header(title);
        for (int i = 0; i < nr; i++) {
            char v[80];
            text(&f_ui_bold, 36, MARGIN, LIST_Y + i * rh + rh / 2 - 24, rows[i].label, BLACK);
            setting_text(&rows[i], v, sizeof v);
            pill(value[i], v, 0);
            fill(MARGIN, LIST_Y + i * rh + rh - 2, W - 2 * MARGIN, 1, 0xB0);
        }
        if (note) text(&f_ui, 28, MARGIN, LIST_Y + nr * rh + 30, note, 0x50);
        for (int i = 0; i < nact; i++) pill(act[i], actions[i], 0);
        /* it replaces a whole other screen: the last page or a list */
        flip_flash();
        int chosen = -1;
        while (chosen < 0) {
            event e = input_wait(-1);
            if (e.type == EV_POWER) { sleep_now(); continue; }
            if (e.type == EV_DOWN) {
                if (hit(back_btn, e.x, e.y)) press_on(back_btn);
                for (int i = 0; i < nact; i++) if (hit(act[i], e.x, e.y)) press_on(act[i]);
                for (int i = 0; i < nr; i++) if (hit(row[i], e.x, e.y)) press_on(value[i]);
                continue;
            }
            if (e.type != EV_TAP) continue;
            press_forget();
            if (hit(back_btn, e.x, e.y)) return 0;
            for (int i = 0; i < nact; i++) if (hit(act[i], e.x, e.y)) return i + 1;
            for (int i = 0; i < nr; i++) if (hit(row[i], e.x, e.y)) chosen = i;
            if (chosen < 0) press_off();
        }
        choose_setting(&rows[chosen]);
    }
}

/* The book's text and display settings. The book is laid out again once,
 * on Back, if its text or orientation changed. */
static void text_settings(void) {
    int em = em_index(), was_em = em, was_font = style.font, was_spacing = style.spacing, was_margins = style.margins;
    int was_justify = style.justify, was_turn = bk.turn;
    setting rows[MAX_ROWS];
    int nr = 0;
    if (bk.reflow) {
        rows[nr++] = (setting){"Font size", &em, NEMS};
        rows[nr++] = (setting){"Font", &style.font, nfonts};
        rows[nr++] = (setting){"Line spacing", &style.spacing, COUNT(SPACINGS)};
        rows[nr++] = (setting){"Margins", &style.margins, COUNT(MARGINS)};
        /* MuPDF sets a MOBI paragraph's align="left" after the CSS, so no
         * style can justify it */
        const char *dot = strrchr(bk.path, '.');
        if (!dot || strcasecmp(dot, ".mobi")) rows[nr++] = (setting){"Justify", &style.justify, COUNT(JUSTIFY)};
    }
    if (!bk.comic) rows[nr++] = (setting){"Weight", &style.weight, COUNT(WEIGHTS)};
    if (advanced_display()) {
        rows[nr++] = (setting){"Page flash", &style.flash, COUNT(FLASHES)};
        rows[nr++] = (setting){"Orientation", &bk.turn, COUNT(TURNS)};
    }
    edit_settings("Text", rows, nr, bk.reflow ? 0 : "Font, spacing and margins are for EPUB, MOBI, FB2 and text.", 0, 0);
    flash_pages = FLASHES[style.flash];
    settings_save();
    int restyle = style.font != was_font || style.spacing != was_spacing || style.margins != was_margins ||
                  style.justify != was_justify;
    int turned = bk.turn != was_turn;
    if (turned) {
        screen_turn(bk.turn);
        screen_taken_back(); /* every pixel moves, so the next page flashes */
        bk.part = 0;
        pg_page = -1; /* a PDF page is fitted to the screen again */
    }
    if (bk.reflow && (restyle || em != was_em || turned)) {
        toast("Laying out the book...");
        relayout(EMS[em], restyle);
    }
    save_state();
}

/* Asks msg with Cancel and the button yes. Returns 1 for yes. */
static int confirm(const char *title, const char *msg, const char *yes) {
    const rect no_b = {MARGIN, LIST_Y + 160, 300, 100}, yes_b = {W - MARGIN - 300, LIST_Y + 160, 300, 100};
    header(title);
    char fit[200];
    text_fit(&f_ui_bold, 36, msg, W - 2 * MARGIN, fit, sizeof fit);
    text(&f_ui_bold, 36, MARGIN, LIST_Y + 40, fit, BLACK);
    pill(no_b, "Cancel", 0);
    pill(yes_b, yes, 1);
    flip();
    for (;;) {
        event e = input_wait(-1);
        if (e.type == EV_POWER) { sleep_now(); continue; }
        if (e.type != EV_TAP) continue;
        if (hit(yes_b, e.x, e.y)) return 1;
        if (hit(no_b, e.x, e.y) || hit(back_btn, e.x, e.y)) return 0;
    }
}

/* Sets the font size em in every book's saved state, through the same
 * files Books reads on open. Each book keeps its place and bookmarks by
 * fraction the next time it opens. Returns how many books changed. */
static int apply_size_to_all(int em) {
    DIR *d = opendir(STATE_DIR);
    struct dirent *de;
    int n = 0;
    while (d && (de = readdir(d))) {
        size_t len = strlen(de->d_name);
        if (len < 5 || strcmp(de->d_name + len - 4, ".txt") || !strcmp(de->d_name, "settings.txt") ||
            !strcmp(de->d_name, "dictionaries.txt"))
            continue;
        char p[600];
        snprintf(p, sizeof p, STATE_DIR "/%s", de->d_name);
        book b;
        memset(&b, 0, sizeof b);
        load_state_file(p, &b);
        if (!b.path[0] || b.em == em) continue;
        b.em = em;
        if (!save_book(&b)) n++;
    }
    if (d) closedir(d);
    return n;
}

/* ---- fonts to download ------------------------------------------------------------ */

/* Reading fonts from Google Fonts, each with a regular, bold, italic and
 * bold italic file. Asked with an old browser's name, Google's CSS gives
 * static TrueType files: MuPDF draws only the default weight of the
 * variable fonts that the fonts' own repositories ship. */
static const char *const FONT_GET[] = {"Literata", "Bitter", "Lora", "Merriweather", "EB Garamond", "Crimson Pro",
                                       "Source Serif 4", "Noto Serif", "Atkinson Hyperlegible", "Alegreya",
                                       /* from FONT_GOOGLE on: ebook-fonts' Core collection */
                                       "Libron", "Sourcerer", "Cartisse", "NV Charis", "NV Garamond", "NV Jost",
                                       "NV Bitter", "NV Legible Next", "NV Palatium"};
#define FONT_GOOGLE 10
/* nicoverbruggen/ebook-fonts' Core collection (OFL), tuned for e-ink: the
 * release's zip of plain TrueType files, pinned with its SHA-256 so a new
 * release changes nothing until these lines do. A family's files are named
 * after it with _ for spaces, such as NV_Bitter-BoldItalic.ttf. */
#define EBOOK_FONTS_ZIP "https://github.com/nicoverbruggen/ebook-fonts/releases/download/v2026.08.05/other-core-fonts.zip"
#define EBOOK_FONTS_SHA256 "66fd9295e2f22d32772be5c7b1451aac7fdcdcf1d495c761a93448d6de6a854c"
#define FONT_CSS "/tmp/inkwell-fonts.css"

static int curl_get(const char *url, const char *out) {
    pid_t p = fork();
    if (p == 0) {
        execlp("curl", "curl", "-sfL", "--proto", "=https", "--proto-redir", "=https", "--max-time", "60", "-A", "Mozilla/4.0", "-o", out, "--", url, (char *)0);
        _exit(127);
    }
    int st;
    return p < 0 || waitpid(p, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st) ? -1 : 0;
}

/* Removes the files in dir, then dir. */
static void dir_remove(const char *dir) {
    DIR *d = opendir(dir);
    struct dirent *de;
    while (d && (de = readdir(d))) {
        char p[600];
        snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
        if (de->d_name[0] != '.') unlink(p);
    }
    if (d) closedir(d);
    rmdir(dir);
}

/* Downloads a family into a hidden folder, which font_families_scan
 * skips, and moves it into place once every file has arrived. */
static int font_get(const char *family) {
    static const char *const style_file[] = {"Regular", "Bold", "Italic", "BoldItalic"};
    char q[80], name[80], url[300], part[300], dir[300], css[8192];
    int nq = 0, nn = 0, got = 0;
    for (const char *c = family; *c; c++) {
        q[nq++] = *c == ' ' ? '+' : *c;
        if (*c != ' ') name[nn++] = *c;
    }
    q[nq] = name[nn] = 0;
    snprintf(url, sizeof url, "https://fonts.googleapis.com/css2?family=%s:ital,wght@0,400;0,700;1,400;1,700", q);
    if (curl_get(url, FONT_CSS)) return -1;
    FILE *f = fopen(FONT_CSS, "r");
    size_t n = f ? fread(css, 1, sizeof css - 1, f) : 0;
    if (f) fclose(f);
    css[n] = 0;
    snprintf(part, sizeof part, READER_FONTS "/.%s", family);
    snprintf(dir, sizeof dir, READER_FONTS "/%s", family);
    mkdir(READER_FONTS, 0755);
    dir_remove(part);
    if (mkdir(part, 0755)) return -1;
    for (char *b = strstr(css, "@font-face"); b; b = strstr(b + 1, "@font-face")) {
        char *end = strchr(b, '}'), *it = strstr(b, "font-style: italic"), *w = strstr(b, "font-weight: "), *u = strstr(b, "url(");
        if (!end || !u || u > end) continue;
        int slot = (w && w < end && atoi(w + 13) >= 700 ? BOLD : REGULAR) | (it && it < end ? ITALIC : 0);
        char furl[300], file[400];
        snprintf(furl, sizeof furl, "%.*s", (int)strcspn(u + 4, ")"), u + 4);
        snprintf(file, sizeof file, "%s/%s-%s.ttf", part, name, style_file[slot]);
        if (strncmp(furl, "https://fonts.gstatic.com/", strlen("https://fonts.gstatic.com/")) || curl_get(furl, file)) { got = 0; break; }
        got |= 1 << slot;
    }
    input_drain();
    if (got != 15 || access(dir, F_OK) == 0 || rename(part, dir)) { dir_remove(part); return -1; }
    sync();
    return 0;
}

/* Downloads an ebook-fonts family: checks the zip's SHA-256, takes the
 * family's four files into a hidden folder, and moves it into place. */
static int ebook_font_get(const char *family) {
    static const char script[] =
        "mkdir -p " READER_FONTS " && cd " READER_FONTS " || exit 1; "
        "[ ! -e \"$3\" ] && [ ! -L \"$3\" ] || exit 1; "
        "stage=$(mktemp -d .ebook-fonts.XXXXXX) || exit 1; "
        "trap 'rm -rf \"$stage\"' EXIT; trap 'exit 1' HUP INT TERM; "
        "curl -sfL --proto =https --proto-redir =https --max-time 600 -o \"$stage/part.zip\" -- \"$1\" && "
        "echo \"$2  $stage/part.zip\" | sha256sum -c - && "
        "python3 -c 'import sys, zipfile, pathlib, os; p=pathlib.Path(sys.argv[2]); z=zipfile.ZipFile(p / \"part.zip\"); "
        "n=[sys.argv[1]+\"-\"+s+\".ttf\" for s in (\"Regular\",\"Bold\",\"Italic\",\"BoldItalic\")]; "
        "assert all(z.namelist().count(m)==1 for m in n); "
        "[(p / m).write_bytes(z.read(m)) for m in n]; z.close(); (p / \"part.zip\").unlink(); "
        "assert not os.path.lexists(sys.argv[3]); p.rename(sys.argv[3])' \"$4\" \"$stage\" \"$3\" && sync";
    char prefix[80];
    snprintf(prefix, sizeof prefix, "%s", family);
    for (char *c = prefix; *c; c++) if (*c == ' ') *c = '_';
    return dict_sh(script, EBOOK_FONTS_ZIP, EBOOK_FONTS_SHA256, family, prefix, 0);
}

/* Scans the fonts again and keeps the chosen ones, the book's and the
 * dictionary card's, by name. */
static void fonts_rescan(void) {
    char was[64], dict_was[64];
    snprintf(was, sizeof was, "%s", fonts[style.font].name);
    snprintf(dict_was, sizeof dict_was, "%s", fonts[DICT_FONT0 + style.dict_font].name);
    font_families_scan(READER_FONTS);
    style.font = style.dict_font = 0;
    for (int i = 0; i < nfonts; i++) if (!strcmp(fonts[i].name, was)) style.font = i;
    for (int i = DICT_FONT0; i < nfonts; i++) if (!strcmp(fonts[i].name, dict_was)) style.dict_font = i - DICT_FONT0;
}

/* The fonts to download, each marked as on the Kindle or not. Tapping one
 * downloads it, or asks to remove it. */
static void get_fonts(void) {
    static item it[COUNT(FONT_GET)];
    int k = -1;
    for (;;) {
        for (int i = 0; i < COUNT(FONT_GET); i++) {
            char dir[300];
            struct stat st;
            snprintf(dir, sizeof dir, READER_FONTS "/%s", FONT_GET[i]);
            snprintf(it[i].label, sizeof it[i].label, "%s", FONT_GET[i]);
            snprintf(it[i].sub, sizeof it[i].sub, "%s", stat(dir, &st) ? "Download" : "On this Kindle");
            it[i].depth = 0;
        }
        k = pick("Fonts", it, COUNT(FONT_GET), "", k, 0, 0);
        if (k < 0) return;
        char msg[160], dir[300];
        snprintf(dir, sizeof dir, READER_FONTS "/%s", FONT_GET[k]);
        if (strcmp(it[k].sub, "Download")) {
            snprintf(msg, sizeof msg, "Remove %s from this Kindle?", FONT_GET[k]);
            if (confirm("Fonts", msg, "Remove")) dir_remove(dir);
        } else {
            snprintf(msg, sizeof msg, "Downloading %s...", FONT_GET[k]);
            toast(msg);
            if (k < FONT_GOOGLE ? font_get(FONT_GET[k]) : ebook_font_get(FONT_GET[k])) {
                snprintf(msg, sizeof msg, "%s did not download. Is Wi-Fi on?", FONT_GET[k]);
                toast(msg);
                sleep(2);
            }
        }
        fonts_rescan();
    }
}

/* Free dictionaries to download, each marked as on the Kindle or not.
 * Tapping one downloads it, or asks to remove it. */
static void get_dicts(void) {
    static item it[COUNT(DICT_GET)];
    int k = -1;
    for (;;) {
        for (int i = 0; i < COUNT(DICT_GET); i++) {
            snprintf(it[i].label, sizeof it[i].label, "%s", DICT_GET[i].name);
            snprintf(it[i].sub, sizeof it[i].sub, "%s", dict_installed(i) ? "On this Kindle" : DICT_GET[i].size);
            it[i].depth = 0;
        }
        k = pick("Get dictionaries", it, COUNT(DICT_GET), "", k, 0, 0);
        if (k < 0) return;
        char msg[200];
        if (dict_installed(k)) {
            snprintf(msg, sizeof msg, "Remove %s from this Kindle?", DICT_GET[k].name);
            if (confirm("Get dictionaries", msg, "Remove")) dict_remove(k);
        } else {
            /* the order so far is saved, so the new one comes after it */
            mkdir(STATE_DIR, 0755);
            FILE *f = save_begin(DICT_ORDER);
            if (f && dicts_load()) { dicts_order_save(f); save_end(f, DICT_ORDER, 0); }
            else if (f) { fclose(f); unlink(DICT_ORDER ".new"); }
            if (dict_download(k, DICT_GET[k].size)) {
                snprintf(msg, sizeof msg, "%s did not download. Is Wi-Fi on?", DICT_GET[k].name);
                toast(msg);
                sleep(2);
            }
        }
        dicts_forget(); /* the next dicts_load finds the change, in DICT_ORDER's order */
    }
}

/* The dictionaries, in the order a lookup shows them, each with On or Off
 * and Up and Down to move it. Every change is saved to DICT_ORDER. Get
 * more opens the dictionaries to download, and Card text the card's text
 * size and font. */
static void dict_settings(void) {
    int n = dicts_load(), per = (H - LIST_Y - 260) / ROW_H, top = 0, first = 1, dirty0 = -1, dirty1 = -1;
    const rect prev_b = {MARGIN, H - 120, 220, 90}, next_b = {W - MARGIN - 220, H - 120, 220, 90};
    const rect get_b = {MARGIN, H - 240, (W - 2 * MARGIN - 30) / 2, 100};
    const rect card_b = {MARGIN + get_b.w + 30, H - 240, get_b.w, 100};
    for (;;) {
        header("Dictionaries");
        if (!n) text(&f_ui, 32, MARGIN, LIST_Y + 40, "No dictionaries yet. Tap Get dictionaries.", 0x50);
        rect on[DICT_MAX], up[DICT_MAX], down[DICT_MAX];
        for (int i = top; i < n && i < top + per; i++) {
            int y = LIST_Y + (i - top) * ROW_H;
            char fit[140];
            on[i] = (rect){W - MARGIN - 490, y + 12, 170, 90};
            up[i] = (rect){W - MARGIN - 310, y + 12, 150, 90};
            down[i] = (rect){W - MARGIN - 150, y + 12, 150, 90};
            text_fit(&f_ui_bold, 36, dicts[i].name, W - 2 * MARGIN - 520, fit, sizeof fit);
            text(&f_ui_bold, 36, MARGIN, y + 36, fit, dicts[i].off ? 0x80 : BLACK);
            pill(on[i], dicts[i].off ? "Off" : "On", !dicts[i].off);
            if (i > 0) pill(up[i], "Up", 0);
            if (i < n - 1) pill(down[i], "Down", 0);
            fill(MARGIN, y + ROW_H - 2, W - 2 * MARGIN, 1, 0xB0);
        }
        if (top > 0) pill(prev_b, "Previous", 0);
        if (top + per < n) pill(next_b, "Next", 0);
        pill(get_b, "Get dictionaries", 0);
        pill(card_b, "Card text", 0);
        /* A new screen or page flashes, or the last one ghosts. A tap redraws
         * only its rows: one for On or Off, two for a move. */
        if (first || dirty0 < 0) flip_flash();
        else {
            int lo = dirty0 < dirty1 ? dirty0 : dirty1, hi = dirty0 < dirty1 ? dirty1 : dirty0;
            if (lo < top) lo = top;
            if (hi >= top + per) hi = top + per - 1;
            refresh(0, LIST_Y + (lo - top) * ROW_H, W, (hi - lo + 1) * ROW_H, WF_GC16, 0, 0);
        }
        first = 0;
        dirty0 = dirty1 = -1;
        for (int changed = 0; !changed;) {
            event e = input_wait(-1);
            if (e.type == EV_POWER) { sleep_now(); continue; }
            if (e.type != EV_TAP) continue;
            if (hit(back_btn, e.x, e.y)) return;
            if (top > 0 && hit(prev_b, e.x, e.y)) { top -= per; break; }
            if (top + per < n && hit(next_b, e.x, e.y)) { top += per; break; }
            if (hit(card_b, e.x, e.y)) {
                setting rows[] = {{"Text size", &style.dict_size, COUNT(DICT_SIZES)},
                                  {"Font", &style.dict_font, nfonts - DICT_FONT0}};
                edit_settings("Card text", rows, 2, "How a word's entry looks when you look it up.", 0, 0);
                settings_save();
                break;
            }
            if (hit(get_b, e.x, e.y)) {
                get_dicts();
                n = dicts_load();
                if (top >= n) top = 0;
                break;
            }
            for (int i = top; i < n && i < top + per && !changed; i++) {
                int to = hit(up[i], e.x, e.y) && i > 0 ? i - 1 : hit(down[i], e.x, e.y) && i < n - 1 ? i + 1 : -1;
                if (hit(on[i], e.x, e.y)) dicts[i].off = !dicts[i].off, changed = 1, dirty0 = dirty1 = i;
                else if (to >= 0) {
                    dictionary t = dicts[i];
                    dicts[i] = dicts[to];
                    dicts[to] = t;
                    changed = 1;
                    dirty0 = i;
                    dirty1 = to;
                }
            }
            if (changed) {
                mkdir(STATE_DIR, 0755);
                FILE *f = save_begin(DICT_ORDER);
                if (f) { dicts_order_save(f); save_end(f, DICT_ORDER, 0); }
            }
        }
    }
}

/* Settings for every book, from the library. Text and display settings
 * are the ones Aa changes. Font size, orientation and comic view are where
 * a new book starts. Get fonts downloads fonts for the Font row, and
 * Apply sets the font size of the books already read. */
static void library_settings(void) {
    setting rows[MAX_ROWS];
    int nr = 0;
    rows[nr++] = (setting){"Font size", &style.size, NEMS};
    rows[nr++] = (setting){"Font", &style.font, nfonts};
    rows[nr++] = (setting){"Line spacing", &style.spacing, COUNT(SPACINGS)};
    rows[nr++] = (setting){"Margins", &style.margins, COUNT(MARGINS)};
    rows[nr++] = (setting){"Justify", &style.justify, COUNT(JUSTIFY)};
    rows[nr++] = (setting){"Weight", &style.weight, COUNT(WEIGHTS)};
    if (advanced_display()) {
        rows[nr++] = (setting){"Page flash", &style.flash, COUNT(FLASHES)};
        rows[nr++] = (setting){"Orientation", &style.turn, COUNT(TURNS)};
    }
    rows[nr++] = (setting){"Comics open in", &style.comic, COUNT(COMIC_VIEWS)};
    const char *note = advanced_display() ? "Size, orientation and comics: for new books. Justify: not MOBI."
                                          : "Size and comics are for new books. Justify is not for MOBI.";
    const char *const actions[] = {"Get fonts", "Dictionaries", "Apply size to all"};
    for (int a; (a = edit_settings("Settings", rows, nr, note, actions, 3));) {
        if (a == 1) { get_fonts(); rows[1].count = nfonts; continue; }
        if (a == 2) { dict_settings(); continue; }
        char msg[120];
        snprintf(msg, sizeof msg, "Set the font size of every book to %d?", EMS[style.size]);
        if (!confirm("Settings", msg, "Apply")) continue;
        snprintf(msg, sizeof msg, "%d books now use %d.", apply_size_to_all(EMS[style.size]), EMS[style.size]);
        toast(msg);
        sleep(2);
    }
    flash_pages = FLASHES[style.flash];
    settings_save();
}

static void go(int page, int part) {
    bk.page = page;
    bk.part = part;
    save_state();
    draw_page();
    flip();
}

/* The reading loop for the open book. Returns when the reader taps Back. */
static void read_book(void) {
    int menu = 0;
    draw_page();
    flip_flash();
    for (;;) {
        event e = input_wait(-1);
        /* A finger that rests on the page looks up the word under it. */
        if (!menu && !bk.comic && e.type == EV_DOWN && e.y < VIEW_H) {
            event next = input_wait(HOLD_MS);
            if (next.type == EV_NONE) { hold_word(e.x, e.y); continue; }
            e = next;
        }
        if (e.type == EV_NONE) continue;
        if (e.type == EV_POWER) { sleep_now(); continue; }
        if (menu && e.type == EV_DOWN) {
            if (hit(back_btn, e.x, e.y)) press_on(back_btn);
            if (hit(m_text, e.x, e.y)) press_on(m_text);
            if (hit(m_find, e.x, e.y)) press_on(m_find);
            if (hit(m_notes, e.x, e.y)) press_on(m_notes);
            for (int i = 0; i < m_nb; i++) if (hit(m_b[i], e.x, e.y)) press_on(m_b[i]);
            continue;
        }
        if (e.type != EV_TAP) continue;
        if (!menu) {
            if (advanced_display() && e.y >= VIEW_H) { /* the page number: clear the ghosting */
                flip_flash();
            } else if (e.y < 150) { /* the menu */
                menu = 1;
                draw_menu();
                refresh(0, 0, W, H, WF_GC16, 0, 0);
            } else if (e.x < W * 3 / 10) { /* back a page */
                if (bk.part > 0) go(bk.page, bk.part - 1);
                else if (bk.page > 0) go(bk.page - 1, -1);
            } else { /* on */
                if (bk.part < bk.nparts - 1) go(bk.page, bk.part + 1);
                else if (bk.page < bk.pages - 1) go(bk.page + 1, 0);
                else { toast("That's the end."); }
            }
            continue;
        }
        /* the menu is open */
        if (hit(back_btn, e.x, e.y)) { press_forget(); save_state(); return; }
        if (hit(m_text, e.x, e.y)) {
            press_forget();
            text_settings();
            menu = 0;
            draw_page();
            flip_flash(); /* the page replaces the whole Text screen, or its rows ghost */
            continue;
        }
        if (hit(m_find, e.x, e.y)) {
            char word[WORD_MAX] = "";
            press_forget();
            menu = 0;
            int typed = text_entry("Look up", "Type a word to look up.", word, sizeof word, 0);
            draw_page();
            if (typed && word[0]) look_up(word, 0, 1);
            else flip();
            continue;
        }
        if (hit(m_notes, e.x, e.y)) {
            press_forget();
            int target = show_highlights();
            if (target >= 0) { bk.page = target; bk.part = 0; save_state(); }
            menu = 0;
            draw_page();
            flip_flash(); /* the page replaces a whole list */
            continue;
        }
        if (hit(m_mark, e.x, e.y)) {
            int k = marked(bk.page);
            if (k >= 0) bk.marks[k] = bk.marks[--bk.nmarks];
            else if (bk.nmarks < 100) bk.marks[bk.nmarks++] = bk.page;
            save_state();
            draw_menu();
            refresh(m_mark.x, m_mark.y, m_mark.w, m_mark.h, WF_GC16, 0, 0);
            continue;
        }
        if (hit(m_slider, e.x, e.y)) {
            float f = clampf((e.ux - MARGIN) / (float)(W - 2 * MARGIN), 0, 1);
            bk.page = (int)(f * (bk.pages - 1) + 0.5f);
            bk.part = 0;
            save_state();
            draw_page();
            draw_menu();
            refresh(0, 0, W, H, WF_GC16, 0, 0);
            continue;
        }
        int b = -1;
        for (int i = 0; i < m_nb; i++) if (hit(m_b[i], e.x, e.y)) b = i;
        press_forget();
        if (b < 0) { /* anywhere else closes the menu */
            /* a flash, as a partial update leaves the menu's black header ghosted on the page */
            if (e.y > HEADER_H && e.y < MENU_Y) { menu = 0; draw_page(); flip_flash(); }
            continue;
        }
        if (bk.reflow && b <= 1) {
            int k = em_index() + (b == 0 ? -1 : 1);
            if (k < 0 || k >= NEMS) { draw_menu(); refresh(0, MENU_Y, W, H - MENU_Y, WF_GC16, 0, 0); continue; }
            toast("Laying out the book...");
            relayout(EMS[k], 0);
            save_state();
            draw_page();
            draw_menu();
            flip_flash(); /* every line moves, and the toast would ghost */
            continue;
        }
        if (!bk.reflow && b == 0) {
            bk.mode = bk.comic ? (bk.mode == 2 ? 0 : 2) : !bk.mode;
            bk.part = 0;
            save_state();
            draw_page();
            draw_menu();
            refresh(0, 0, W, H, WF_GC16, 0, 0);
            continue;
        }
        int is_contents = (bk.reflow && b == 2) || (!bk.reflow && b == 1);
        int target = is_contents ? show_contents() : show_marks();
        if (target >= 0 && target < bk.pages) { bk.page = target; bk.part = 0; save_state(); }
        menu = 0;
        draw_page();
        flip_flash(); /* the page replaces a whole list */
    }
}

/* ---- the library ------------------------------------------------------------------ */

static int supported(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    static const char *ext[] = {".pdf", ".epub", ".txt", ".mobi", ".fb2", ".cbz", ".cbt", ".xps"};
    for (int i = 0; i < 8; i++) if (!strcasecmp(dot, ext[i])) return 1;
    return 0;
}

typedef struct { char path[512]; book b; long added; } entry; /* added: the file's time */
static entry lib[400];
static int nlib, reading_shown;

static void scan(const char *dir, int depth) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) && nlib < 400) {
        if (de->d_name[0] == '.' || strpbrk(de->d_name, "\t\r\n")) continue;
        char p[512];
        if (snprintf(p, sizeof p, "%s/%s", dir, de->d_name) >= (int)sizeof p) continue;
        struct stat st;
        if (lstat(p, &st)) continue;
        if (S_ISDIR(st.st_mode)) {
            size_t l = strlen(de->d_name);
            if (depth < 2 && !(l > 4 && !strcmp(de->d_name + l - 4, ".sdr"))) scan(p, depth + 1);
        } else if (S_ISREG(st.st_mode) && supported(de->d_name)) {
            entry *e = &lib[nlib++];
            memset(e, 0, sizeof *e);
            snprintf(e->path, sizeof e->path, "%s", p);
            e->added = (long)st.st_mtime;
            load_state(p, &e->b);
            /* the book's own title over its file name, once it was read */
            char title[200], author[120];
            if (book_meta(p, title, sizeof title, author, sizeof author)) {
                char cover[600];
                state_path(p, ".cover", cover, sizeof cover);
                unlink(cover); /* replacement with an older mtime can also invalidate a cover */
                if (!reading_shown) { toast("Reading book details..."); reading_shown = 1; }
            }
            if (title[0]) snprintf(e->b.title, sizeof e->b.title, "%s", title);
            if (author[0]) snprintf(e->b.author, sizeof e->b.author, "%s", author);
            if (!strcasecmp(e->b.author, "Unknown")) e->b.author[0] = 0; /* calibre's word for none */
            if (!e->b.title[0]) file_title(p, e->b.title, sizeof e->b.title);
        }
    }
    closedir(d);
}

/* In the order Sort chose; ties, and books with no author, by title. */
static int lib_cmp(const void *a, const void *b) {
    const entry *x = a, *y = b;
    if (style.sort == 0 && x->b.opened != y->b.opened) return x->b.opened < y->b.opened ? 1 : -1;
    if (style.sort == 2 && !x->b.author[0] != !y->b.author[0]) return x->b.author[0] ? -1 : 1;
    if (style.sort == 2 && x->b.author[0]) {
        int c = strcasecmp(x->b.author, y->b.author);
        if (c) return c;
    }
    if (style.sort == 3 && x->added != y->added) return x->added < y->added ? 1 : -1;
    return strcasecmp(x->b.title, y->b.title);
}

/* The format and progress, such as "EPUB  42%". */
static void book_sub(const entry *e, char *out, int n) {
    const char *dot = strrchr(e->path, '.');
    char fmt[8] = "";
    for (int k = 0; dot && dot[k + 1] && k < 6; k++) fmt[k] = (char)toupper((unsigned char)dot[k + 1]), fmt[k + 1] = 0;
    if (e->b.pages) snprintf(out, n, "%s  %d%%", fmt, (e->b.page + 1) * 100 / e->b.pages);
    else snprintf(out, n, "%s  new", fmt);
}

/* ---- covers: a book's cover image (else its first page), drawn small once and kept in STATE_DIR as
 * <id>.cover (a grey PGM). An empty file says the book has none to show. */

static int cover_missing(int book) {
    if (book < 0) return 0; /* a folder */
    char p[600];
    struct stat bs, cs;
    state_path(lib[book].path, ".cover", p, sizeof p);
    return stat(p, &cs) || (!stat(lib[book].path, &bs) && cs.st_mtime < bs.st_mtime);
}

static void cover_make(int book) {
    char p[600], tmp[620], r[200];
    const char *dot = strrchr(lib[book].path, '.');
    mkdir(STATE_DIR, 0755);
    state_path(lib[book].path, ".cover", p, sizeof p);
    snprintf(tmp, sizeof tmp, "%s.part", p);
    struct stat st;
    int large_mobi = dot && !strcasecmp(dot, ".mobi") && !stat(lib[book].path, &st) && st.st_size > 64L * 1024 * 1024;
    int ok = !large_mobi && !(dot && !strcasecmp(dot, ".txt")) && /* text or an oversized MOBI gets a card */
             ask(r, sizeof r, "cover\t%s\t%d\t%d\t%s", lib[book].path, COVER_W, COVER_H, tmp);
    if (ok && !rename(tmp, p)) return;
    unlink(tmp);
    FILE *f = fopen(p, "w"); /* none, so it isn't tried again until the book changes */
    if (f) fclose(f);
}

typedef struct { int x, y, lines; } card_ctx;
static void cover_card_line(const char *line, int n, void *c) {
    card_ctx *k = c;
    char t[200];
    if (++k->lines > 6) return;
    snprintf(t, sizeof t, "%.*s", n, line);
    text(&f_ui_bold, 28, k->x, k->y + (k->lines - 1) * 36, t, BLACK);
}

/* Draws im shrunk to fit w x h at (x, y), centred, each pixel the average
 * of the ones it covers. Returns the rectangle drawn. */
static rect blit_shrunk(const image *im, int x, int y, int w, int h) {
    float f = fminf(1.0f, fminf((float)w / im->w, (float)h / im->h));
    int dw = (int)(im->w * f), dh = (int)(im->h * f), dx = x + (w - dw) / 2, dy = y + (h - dh) / 2;
    for (int j = 0; j < dh; j++) {
        int y0 = (int)(j / f), y1 = (int)((j + 1) / f);
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > im->h) y1 = im->h;
        for (int i = 0; i < dw; i++) {
            int x0 = (int)(i / f), x1 = (int)((i + 1) / f), sum = 0, n = 0;
            if (x1 <= x0) x1 = x0 + 1;
            if (x1 > im->w) x1 = im->w;
            for (int b = y0; b < y1; b++)
                for (int a = x0; a < x1; a++) sum += im->px[b * im->w + a], n++;
            if (dy + j >= 0 && dy + j < H && dx + i >= 0 && dx + i < W) fb[(dy + j) * PITCH + dx + i] = (unsigned char)(n ? sum / n : 255);
        }
    }
    return (rect){dx, dy, dw, dh};
}

/* One book in the covers grid: its cover, or a card with its title and
 * author, then the title and progress under it. */
/* A first-level folder in documents, shown as one item when Folders is on. */
typedef struct { char name[200]; int count; } folder_row;
static folder_row shelf[400];
static int nshelf;

/* A folder in the covers grid: a card on a second card, with its name. */
static void shelf_tile(const folder_row *f, grid g, rect r) {
    int x = r.x + 12, y = r.y + 4, w = g.cw - 10, h = g.ch - 10, px = g.cw >= 280 ? 30 : 24;
    char fit[240];
    frame(x + 10, y + 10, w, h, 2, 0x80);
    fill(x, y, w, h, WHITE);
    frame(x, y, w, h, 2, BLACK);
    card_ctx c = {x + 16, y + 20, 0};
    text_wrap(&f_ui_bold, 28, f->name, w - 32, cover_card_line, &c);
    text_fit(&f_ui_bold, px, f->name, g.cw, fit, sizeof fit);
    text(&f_ui_bold, px, x, y + g.ch + 8, fit, BLACK);
    snprintf(fit, sizeof fit, f->count == 1 ? "1 book" : "%d books", f->count);
    text(&f_ui, px - 2, x, y + g.ch + 14 + px, fit, 0x60);
}

static void cover_tile(int book, rect r) {
    grid g = grid_now();
    if (book < 0) { shelf_tile(&shelf[-1 - book], g, r); return; }
    const entry *e = &lib[book];
    int x = r.x + 12, y = r.y + 4, px = g.cw >= 280 ? 30 : 24;
    char p[600], fit[240];
    image im = {0, 0, 0};
    state_path(e->path, ".cover", p, sizeof p);
    if (!read_pgm(p, &im)) {
        rect d = blit_shrunk(&im, x, y, g.cw, g.ch);
        frame(d.x - 1, d.y - 1, d.w + 2, d.h + 2, 1, 0xA0);
    } else {
        frame(x, y, g.cw, g.ch, 2, BLACK);
        card_ctx c = {x + 16, y + 20, 0};
        text_wrap(&f_ui_bold, 28, e->b.title, g.cw - 32, cover_card_line, &c);
        if (e->b.author[0]) {
            text_fit(&f_ui, 24, e->b.author, g.cw - 32, fit, sizeof fit);
            text(&f_ui, 24, x + 16, y + g.ch - 50, fit, 0x50);
        }
    }
    free(im.px);
    text_fit(&f_ui_bold, px, e->b.title, g.cw, fit, sizeof fit);
    text(&f_ui_bold, px, x, y + g.ch + 8, fit, BLACK);
    book_sub(e, fit, sizeof fit);
    text(&f_ui, px - 2, x, y + g.ch + 14 + px, fit, 0x60);
}

/* Deletes the selected book and its Inkwell state, details, highlights and
 * cover. Other readers' sidecar folders can be shared across books. */
static int delete_book(const char *path) {
    if (strncmp(path, DOCS "/", sizeof DOCS) || strstr(path, "/../")) return -1; /* only what the scan found */
    struct stat st;
    if (lstat(path, &st) || !S_ISREG(st.st_mode)) return -1;
    char *base = realpath(DOCS, 0), *resolved = realpath(path, 0);
    size_t n = base ? strlen(base) : 0;
    int inside = base && resolved && !strncmp(resolved, base, n) && resolved[n] == '/';
    free(base); free(resolved);
    if (!inside || unlink(path)) return -1;
    static const char *const exts[] = {".txt", ".meta", ".notes", ".cover"};
    char p[600];
    for (int i = 0; i < COUNT(exts); i++) {
        state_path(path, exts[i], p, sizeof p);
        unlink(p);
    }
    return 0;
}

/* A book's details, with Open and Delete. Returns 1 to open the book, -1
 * when it was deleted, and 0 for Back. */
static int book_details(const entry *e) {
    const char *dot = strrchr(e->path, '.');
    char fmt[8] = "";
    for (int k = 0; dot && dot[k + 1] && k < 6; k++) fmt[k] = (char)toupper((unsigned char)dot[k + 1]), fmt[k + 1] = 0;
    const rect open_b = {MARGIN, H - 150, (W - 2 * MARGIN - 30) / 2, 100};
    const rect del_b = {W - MARGIN - open_b.w, H - 150, open_b.w, 100};
    struct stat st;
    char size[32] = "", opened[48] = "Never", progress[48] = "Not started", where[300];
    if (!stat(e->path, &st)) snprintf(size, sizeof size, "%.1f MB", st.st_size / 1048576.0);
    if (e->b.opened) {
        time_t t = (time_t)e->b.opened;
        strftime(opened, sizeof opened, "%e %B %Y", localtime(&t));
    }
    if (e->b.pages) snprintf(progress, sizeof progress, "Page %d of %d", e->b.page + 1, e->b.pages);
    snprintf(where, sizeof where, "%s", e->path + sizeof DOCS); /* inside documents */
    const char *rows[][2] = {{"Format", fmt}, {"Size", size}, {"Progress", progress}, {"Last read", opened}, {"File", where}};
    for (;;) {
        header("Book");
        char fit[240];
        text_fit(&f_ui_bold, 40, e->b.title, W - 2 * MARGIN, fit, sizeof fit);
        text(&f_ui_bold, 40, MARGIN, LIST_Y + 20, fit, BLACK);
        if (e->b.author[0]) {
            text_fit(&f_ui, 32, e->b.author, W - 2 * MARGIN, fit, sizeof fit);
            text(&f_ui, 32, MARGIN, LIST_Y + 80, fit, 0x50);
        }
        for (int i = 0; i < COUNT(rows); i++) {
            int y = LIST_Y + 180 + i * 80;
            text(&f_ui, 30, MARGIN, y, rows[i][0], 0x60);
            text_fit(&f_ui, 30, rows[i][1], W - 2 * MARGIN - 220, fit, sizeof fit);
            text(&f_ui, 30, MARGIN + 220, y, fit, BLACK);
        }
        pill(open_b, "Open", 1);
        pill(del_b, "Delete...", 0);
        flip_flash(); /* a whole new screen */
        for (;;) {
            event ev = input_wait(-1);
            if (ev.type == EV_POWER) { sleep_now(); continue; }
            if (ev.type != EV_TAP) continue;
            if (hit(back_btn, ev.x, ev.y)) return 0;
            if (hit(open_b, ev.x, ev.y)) return 1;
            if (!hit(del_b, ev.x, ev.y)) continue;
            char msg[600];
            /* the file, not the title: two books can share a title */
            snprintf(msg, sizeof msg, "Delete %s and its Inkwell reading data?", e->path + sizeof DOCS);
            if (confirm("Delete book", msg, "Delete")) {
                if (delete_book(e->path)) { toast("The book could not be deleted."); sleep(2); break; }
                return -1;
            }
            break; /* draws the details again over the question */
        }
    }
}

static int shelf_cmp(const void *a, const void *b) { return strcasecmp(((const folder_row *)a)->name, ((const folder_row *)b)->name); }

/* The first folder of a book's path inside documents, or "" when the book
 * is at the top. */
static void shelf_name(const entry *e, char *out, int n) {
    const char *rel = e->path + sizeof DOCS, *slash = strchr(rel, '/');
    snprintf(out, n, "%.*s", slash ? (int)(slash - rel) : 0, rel);
}

static void library(void) {
    static item it[400];
    char query[100] = "", title[120]; /* while query is set, only the books it finds are shown */
    char folder[200] = "";            /* the folder open, with Folders on */
    int at = -1;                      /* the book last held, to come back to its page */
    int folder_at = -1;               /* the open folder's place in the library */
    for (;;) {
        nlib = reading_shown = 0;
        scan(DOCS, 0);
        qsort(lib, nlib, sizeof *lib, lib_cmp);
        int shelves = style.folders && !query[0] && !folder[0], n = 0;
        char name[200];
        nshelf = 0;
        for (int i = 0; shelves && i < nlib; i++) {
            shelf_name(&lib[i], name, sizeof name);
            if (!name[0]) continue;
            int f = 0;
            while (f < nshelf && strcmp(shelf[f].name, name)) f++;
            if (f == nshelf) { snprintf(shelf[nshelf].name, sizeof shelf[0].name, "%s", name); shelf[nshelf++].count = 0; }
            shelf[f].count++;
        }
        qsort(shelf, nshelf, sizeof *shelf, shelf_cmp);
        for (int f = 0; f < nshelf; f++) {
            snprintf(it[n].label, sizeof it[n].label, "%s", shelf[f].name);
            snprintf(it[n].note, sizeof it[n].note, shelf[f].count == 1 ? "1 book" : "%d books", shelf[f].count);
            snprintf(it[n].sub, sizeof it[n].sub, "Folder");
            it[n].value = -1 - f;
            it[n++].depth = 0;
        }
        for (int i = 0; i < nlib; i++) {
            if (query[0]) {
                if (!search_match(query, lib[i].b.title, lib[i].b.author, lib[i].path + sizeof DOCS)) continue;
            } else if (style.folders) {
                shelf_name(&lib[i], name, sizeof name);
                if (strcmp(name, folder)) continue; /* the top shows loose books; a folder, its own */
            }
            snprintf(it[n].label, sizeof it[n].label, "%s", lib[i].b.title);
            snprintf(it[n].note, sizeof it[n].note, "%s", lib[i].b.author);
            book_sub(&lib[i], it[n].sub, sizeof it[n].sub);
            it[n].value = i;
            it[n++].depth = 0;
        }
        if (folder[0] && !query[0] && !n) { folder[0] = 0; at = folder_at; continue; } /* its last book was deleted */
        if (at >= n) at = n - 1;
        const char *head = query[0] ? query : folder[0] ? folder : "Books";
        char fit[100];
        text_fit(&f_serif_bold, 76, head, query[0] ? 330 : 400, fit, sizeof fit); /* it ends before the search button */
        snprintf(title, sizeof title, query[0] ? "\"%s\"" : "%s", fit);
        int flags = PICK_GEAR | PICK_SORT | PICK_SEARCH | (style.view ? PICK_COVERS : 0);
        int held, k = pick(title, it, n, query[0] ? "No book has all of these words. Tap the magnifier to search again."
                                                  : "Copy EPUB, PDF or text files into documents.", at, flags, &held);
        at = -1;
        if (k == -2) { library_settings(); continue; }
        if (k == -3) {
            setting rows[] = {{"Sort by", &style.sort, COUNT(SORTS)}, {"View", &style.view, COUNT(VIEWS)},
                              {"Grid", &style.grid, COUNT(GRIDS)}, {"Folders", &style.folders, COUNT(FOLDERS)}};
            edit_settings("Sort", rows, 4, "Grid is columns by rows. Folders: one item per folder.", 0, 0);
            settings_save();
            if (!style.folders) folder[0] = 0;
            continue;
        }
        if (k == -4) {
            char q[sizeof query];
            snprintf(q, sizeof q, "%s", query);
            if (text_entry("Search", "Words from a title, an author or a folder.", q, sizeof q, 0)) {
                char *w = q + strspn(q, " ");
                snprintf(query, sizeof query, "%s", w);
            }
            continue;
        }
        if (k == -1 && query[0]) { query[0] = 0; continue; } /* Back from results is the library, or the folder */
        if (k == -1 && folder[0]) { folder[0] = 0; at = folder_at; continue; }
        if (k < 0) return;
        if (it[k].value < 0) { /* a folder: a tap or a hold opens it */
            snprintf(folder, sizeof folder, "%s", shelf[-1 - it[k].value].name);
            folder_at = k;
            continue;
        }
        entry *e = &lib[it[k].value];
        if (held) {
            at = k;
            if (book_details(e) != 1) continue;
        }
        toast("Opening...");
        if (open_book(e->path)) { toast("This file could not be opened."); sleep(2); continue; }
        read_book();
        screen_turn(UPRIGHT);
    }
}

int main(int argc, char **argv) {
    if (fb_open() || fonts_load()) return 1;
    input_open();
    signal(SIGPIPE, SIG_IGN);
    font_families_scan(READER_FONTS);
    settings_load(SETTINGS);
    helper_start();
    if (argc > 1) {
        if (argc > 2) title_hint = argv[2];
        if (open_book(argv[1])) {
            header("Books");
            text(&f_ui, 36, MARGIN, 220, "This file could not be opened.", BLACK);
            flip();
            sleep(2);
        } else read_book();
    } else library();
    helper_stop();
    return 0;
}
