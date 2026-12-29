/* arxiv: discover papers, search arXiv or open a paper by number.
 * arxiv-fetch provides metadata. Saved PDFs open in Books. */
#include "ui.h"
#include <ctype.h>
#include <strings.h>
#include <signal.h>
#include <sys/wait.h>

#define ADIR "/mnt/us/arxiv"
#define INDEX ADIR "/papers.txt"
#ifndef FETCH
#define FETCH "/usr/local/bin/arxiv-fetch"
#endif

typedef struct { char id[64], title[400], authors[400], date[16]; } paper;
static paper saved[300];
static int nsaved;

/* ---- the saved list ------------------------------------------------------------------ */

static void safe_name(const char *id, char *out, int n) {
    snprintf(out, n, "%s", id);
    for (char *c = out; *c; c++) if (*c == '/') *c = '_';
}
static void pdf_path(const char *id, char *out, int n) { char s[64]; safe_name(id, s, sizeof s); snprintf(out, n, ADIR "/%s.pdf", s); }
static void abs_path(const char *id, char *out, int n) { char s[64]; safe_name(id, s, sizeof s); snprintf(out, n, ADIR "/%s.txt", s); }

static void load_index(void) {
    char line[1400];
    nsaved = 0;
    FILE *f = fopen(INDEX, "r");
    while (f && fgets(line, sizeof line, f) && nsaved < 300) {
        line[strcspn(line, "\n")] = 0;
        char *t[4] = {line, 0, 0, 0};
        for (int i = 1; i < 4; i++) { t[i] = t[i - 1] ? strchr(t[i - 1], '\t') : 0; if (t[i]) *t[i]++ = 0; }
        if (!t[3]) continue;
        paper *p = &saved[nsaved++];
        snprintf(p->id, sizeof p->id, "%s", t[0]);
        snprintf(p->title, sizeof p->title, "%s", t[1]);
        snprintf(p->authors, sizeof p->authors, "%s", t[2]);
        snprintf(p->date, sizeof p->date, "%s", t[3]);
    }
    if (f) fclose(f);
}
static void save_index(void) {
    mkdir(ADIR, 0755);
    FILE *f = fopen(INDEX ".new", "w");
    if (!f) return;
    for (int i = 0; i < nsaved; i++) fprintf(f, "%s\t%s\t%s\t%s\n", saved[i].id, saved[i].title, saved[i].authors, saved[i].date);
    fclose(f);
    rename(INDEX ".new", INDEX);
}
static int find_saved(const char *id) {
    for (int i = 0; i < nsaved; i++) if (!strcmp(saved[i].id, id)) return i;
    return -1;
}

/* ---- talking to arXiv ------------------------------------------------------------------ */

/* Runs curl and waits. While it runs, shows how much has arrived. */
static int curl(const char *url, const char *out, const char *what) {
    pid_t pid = fork();
    if (pid == 0) {
        int null = open("/dev/null", O_WRONLY);
        dup2(null, 1);
        dup2(null, 2);
        execlp("curl", "curl", "-sfL", "--max-time", "180", "-A", "Mozilla/5.0 (Inkwell e-reader)", "-o", out, url, (char *)0);
        _exit(127);
    }
    if (pid < 0) return -1;
    int st = 0;
    long shown = -1;
    for (;;) {
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) break;
        struct stat sb;
        long kb = stat(out, &sb) == 0 ? (long)(sb.st_size / 1024) : 0;
        if (what && kb / 100 != shown) {
            char msg[80];
            shown = kb / 100;
            if (kb >= 100) snprintf(msg, sizeof msg, "%s %.1f MB", what, kb / 1024.0);
            else snprintf(msg, sizeof msg, "%s", what);
            toast(msg);
        }
        usleep(300000);
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* Metadata arrives in one bounded batch. A temporary file instead of a
 * pipe lets the worker finish while the keyboard or a saved paper is up. */
enum { TRENDING, SUBJECTS, SAVED, SEARCH, RECENT, NUMBER };
static int view, top, count, failed, stale;
static char query[128];
static paper results[24];
static char summaries[24][6000];
static FILE *batch;
static pid_t worker;
static const struct { const char *name, *code; } subjects[] = {
    {"Artificial intelligence", "cs.AI"}, {"Machine learning", "cs.LG"},
    {"Computer vision", "cs.CV"}, {"Language and computation", "cs.CL"},
    {"Robotics", "cs.RO"}, {"Software engineering", "cs.SE"},
    {"Statistics and machine learning", "stat.ML"}, {"Probability", "math.PR"},
    {"Quantum physics", "quant-ph"}, {"Astrophysics of galaxies", "astro-ph.GA"},
    {"Biological physics", "physics.bio-ph"}, {"Economics", "econ.GN"},
};
#define NSUBJECTS ((int)(sizeof subjects / sizeof *subjects))
static int subject;

static int read_batch(FILE *f) {
    char line[7200];
    int n = 0;
    rewind(f);
    while (n < 24 && fgets(line, sizeof line, f)) {
        if (!strchr(line, '\n')) break;
        line[strcspn(line, "\n")] = 0;
        char *field[5], *rest = line;
        for (int i = 0; i < 5; i++) field[i] = strsep(&rest, "\t");
        if (!field[4] || !*field[0] || strlen(field[0]) >= sizeof results[n].id) continue;
        paper *p = &results[n];
        snprintf(p->id, sizeof p->id, "%s", field[0]);
        snprintf(p->title, sizeof p->title, "%s", field[1]);
        snprintf(p->authors, sizeof p->authors, "%s", field[2]);
        snprintf(p->date, sizeof p->date, "%s", field[3]);
        snprintf(summaries[n], sizeof summaries[n], "%s", field[4]);
        n++;
    }
    return n;
}

static void cancel_fetch(void) {
    if (worker > 0) {
        kill(worker, SIGTERM);
        while (waitpid(worker, 0, 0) < 0 && errno == EINTR) {}
        worker = 0;
    }
    if (batch) { fclose(batch); batch = 0; }
}

static void show(int next, const char *value) {
    cancel_fetch();
    view = next;
    top = count = failed = stale = 0;
    if (view == SAVED || view == SUBJECTS) return;
    const char *mode = view == TRENDING ? "trending" : view == RECENT ? "subject" : view == NUMBER ? "id" : "search";
    batch = tmpfile();
    if (!batch) { failed = 1; return; }
    worker = fork();
    if (worker == 0) {
        if (dup2(fileno(batch), 1) < 0) _exit(127);
        execl(FETCH, "arxiv-fetch", mode, value, (char *)0);
        _exit(127);
    }
    if (worker < 0) { worker = 0; cancel_fetch(); failed = 1; }
}

static int finished(void) {
    int status;
    if (worker <= 0) return 0;
    pid_t r = waitpid(worker, &status, WNOHANG);
    if (!r || (r < 0 && errno == EINTR)) return 0;
    worker = 0;
    failed = r < 0 || !WIFEXITED(status) || (WEXITSTATUS(status) != 0 && WEXITSTATUS(status) != 2);
    if (!failed) {
        stale = WEXITSTATUS(status) == 2;
        count = read_batch(batch);
    }
    fclose(batch);
    batch = 0;
    return 1;
}

/* Accepts what people paste: arXiv:2401.01234v2, a URL, spaces. */
static int normalise(const char *in, char *out, int n) {
    const char *p = in;
    while (*p == ' ') p++;
    const char *slash = strstr(p, "/abs/");
    if (!slash) slash = strstr(p, "/pdf/");
    if (slash) p = slash + 5;
    if (!strncasecmp(p, "arxiv:", 6)) p += 6;
    size_t k = strcspn(p, " ?#");
    if (k >= (size_t)n) return -1;
    /* A number alone (possibly versioned), not a search containing one. */
    if (!slash && p[k + strspn(p + k, " ")]) return -1;
    if (k > 4 && !strncmp(p + k - 4, ".pdf", 4)) k -= 4;
    memcpy(out, p, k);
    out[k] = 0;
    const char *part = strchr(out, '/');
    int legacy = part != 0;
    if (legacy) {
        if (part == out || strspn(out, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-") != (size_t)(part - out)) return -1;
    } else {
        if (strspn(out, "0123456789") != 4 || out[4] != '.') return -1;
        part = out + 4;
    }
    int digits = strspn(++part, "0123456789");
    if (legacy ? digits != 7 : (digits != 4 && digits != 5)) return -1;
    part += digits;
    if (*part == 'v' && isdigit((unsigned char)part[1])) { part++; part += strspn(part, "0123456789"); }
    return *part ? -1 : 0;
}

/* ---- drawing ------------------------------------------------------------------------------ */

typedef struct { font *f; int px, x, y, lh, max, ink; int lines; } wrapctx;
static void wrap_line(const char *s, int n, void *v) {
    wrapctx *c = v;
    if (c->lines >= c->max) return;
    char b[600];
    n = n < 599 ? n : 599;
    memcpy(b, s, n);
    b[n] = 0;
    if (c->lines == c->max - 1 && s[n] && s[n + 1]) { /* the last line that fits ends in an ellipsis */
        if (n + 4 < (int)sizeof b) memcpy(b + n, " ...", 5);
    }
    text(c->f, c->px, c->x, c->y + c->lines * c->lh, b, (unsigned char)c->ink);
    c->lines++;
}
/* Word-wrapped text, at most max lines. Returns the y below it. */
static int wrapped(font *f, int px, int x, int y, int w, int lh, int max, const char *t, int ink) {
    wrapctx c = {f, px, x, y, lh, max, ink, 0};
    text_wrap(f, px, t, w, wrap_line, &c);
    return y + c.lines * lh;
}

static const rect entry_r = {MARGIN, 176, 1072 - 2 * MARGIN, 100};
static const rect prev_b = {MARGIN, 1324, 220, 90}, next_b = {1072 - MARGIN - 220, 1324, 220, 90};
static rect tab(int i) { return (rect){MARGIN + i * 326, 306, 308, 84}; }
#define LIST_Y 474
#define ROW_H 138
#define PER 6

static int total(void) { return view == SAVED ? nsaved : view == SUBJECTS ? NSUBJECTS : count; }
static void draw_main(void) {
    header("arXiv");
    rrect_fill(entry_r.x, entry_r.y, entry_r.w, entry_r.h, 24, 0xF0);
    text(&f_ui, 38, MARGIN + 30, 202, "Search papers or enter an arXiv number", 0x50);
    char label[180], fit[430];
    snprintf(label, sizeof label, "Saved (%d)", nsaved);
    pill(tab(TRENDING), "Trending", view == TRENDING);
    pill(tab(SUBJECTS), "Subjects", view == SUBJECTS || view == RECENT);
    pill(tab(SAVED), label, view == SAVED);
    if (view == TRENDING) snprintf(label, sizeof label, "Trending on Hugging Face%s", stale ? "  ·  Cached" : "");
    else if (view == SAVED) snprintf(label, sizeof label, "Saved for offline reading");
    else if (view == SUBJECTS) snprintf(label, sizeof label, "Choose a subject for recent papers");
    else if (view == RECENT) snprintf(label, sizeof label, "Latest in %s", subjects[subject].name);
    else snprintf(label, sizeof label, "Results for %s", query);
    text_fit(&f_ui_bold, 30, label, W - 2 * MARGIN, fit, sizeof fit);
    text(&f_ui_bold, 30, MARGIN, 422, fit, 0x40);
    if (!total()) {
        const char *msg = worker > 0 ? "Loading papers…" : failed ? "Couldn’t load papers. Check Wi-Fi." :
            view == SAVED ? "Papers you save will appear here." : "No matching papers.";
        text_center(&f_ui, 36, W / 2, 670, msg, 0x50);
        return;
    }
    for (int i = top; i < total() && i < top + PER; i++) {
        int y = LIST_Y + (i - top) * ROW_H;
        if (view == SUBJECTS) {
            text(&f_serif_bold, 43, MARGIN, y + 40, subjects[i].name, BLACK);
            text_right(&f_ui, 29, W - MARGIN, y + 48, subjects[i].code, 0x50);
        } else {
            paper *p = view == SAVED ? &saved[nsaved - 1 - i] : &results[i];
            wrapped(&f_serif_bold, 38, MARGIN, y + 4, W - 2 * MARGIN - 40, 43, 2, p->title, BLACK);
            int saved_here = find_saved(p->id) >= 0;
            const char *right = view == SAVED ? p->id : saved_here ? "Saved" : p->date;
            text_fit(&f_ui, 26, p->authors, W - 2 * MARGIN - text_width(&f_ui, 26, right) - 24, fit, sizeof fit);
            text(&f_ui, 26, MARGIN, y + 96, fit, 0x50);
            text_right(&f_ui, 26, W - MARGIN, y + 96, right, 0x50);
        }
        fill(MARGIN, y + ROW_H - 2, W - 2 * MARGIN, 1, 0xB0);
    }
    if (top > 0) pill(prev_b, "Previous", 0);
    if (top + PER < total()) pill(next_b, "Next", 0);
    snprintf(label, sizeof label, "%d / %d", top / PER + 1, (total() + PER - 1) / PER);
    text_center(&f_ui, 29, W / 2, 1350, label, 0x50);
}

/* ---- reading ------------------------------------------------------------------------------- */

static void open_reader(const paper *pp) {
    char p[200];
    pdf_path(pp->id, p, sizeof p);
    wait_last_update(); /* see eink.h: Books must not draw over an update in flight */
    pid_t pid = fork();
    if (pid == 0) { execl("/usr/local/bin/books", "books", p, pp->title, (char *)0); _exit(127); }
    if (pid > 0) waitpid(pid, 0, 0);
    input_drain();
    screen_taken_back();
}

/* One paper: title, authors, date, abstract, and Save, Read or Remove. */
static void detail(paper *pp, const char *summary) {
    int is_saved = !summary || find_saved(pp->id) >= 0;
    paper p = *pp;
    char ab[6000] = "";
    if (is_saved) {
        char ap[200];
        abs_path(p.id, ap, sizeof ap);
        FILE *f = fopen(ap, "r");
        if (f) { size_t n = fread(ab, 1, sizeof ab - 1, f); ab[n] = 0; fclose(f); }
    } else snprintf(ab, sizeof ab, "%s", summary);
    int confirm = 0;
    for (;;) {
        rect main_b = {MARGIN, H - 140, 440, 100}, side_b = {W - MARGIN - 400, H - 140, 400, 100};
        header(p.id);
        int y = wrapped(&f_serif_bold, 54, MARGIN, 180, W - 2 * MARGIN, 62, 4, p.title, BLACK) + 18;
        y = wrapped(&f_ui, 30, MARGIN, y, W - 2 * MARGIN, 40, 3, p.authors, 0x30) + 6;
        if (p.date[0]) { text(&f_ui, 28, MARGIN, y, p.date, 0x60); y += 50; }
        fill(MARGIN, y, W - 2 * MARGIN, 2, 0xB0);
        y += 26;
        int lines = (H - 170 - y) / 42;
        wrapped(&f_serif, 34, MARGIN, y, W - 2 * MARGIN, 42, lines, ab[0] ? ab : "No abstract.", BLACK);
        pill(main_b, is_saved ? "Read" : "Save offline", 1);
        pill(side_b, is_saved ? (confirm ? "Tap to confirm" : "Remove") : "Back", 0);
        flip();
        for (;;) {
            event e = input_wait(-1);
            if (e.type == EV_POWER) { sleep_now(); continue; }
            if (e.type == EV_DOWN) {
                if (hit(back_btn, e.x, e.y)) press_on(back_btn);
                else if (hit(main_b, e.x, e.y)) press_on(main_b);
                else if (hit(side_b, e.x, e.y)) press_on(side_b);
                continue;
            }
            if (e.type != EV_TAP) continue;
            press_forget();
            if (hit(back_btn, e.x, e.y) || (!is_saved && hit(side_b, e.x, e.y))) return;
            if (hit(main_b, e.x, e.y)) {
                if (!is_saved) {
                    if (nsaved >= 300) { toast("Remove a saved paper first."); sleep(2); break; }
                    char url[200], out[200], part[210];
                    mkdir(ADIR, 0755);
                    pdf_path(p.id, out, sizeof out);
                    snprintf(part, sizeof part, "%s.part", out);
                    snprintf(url, sizeof url, "https://arxiv.org/pdf/%s", p.id);
                    unlink(part);
                    if (curl(url, part, "Downloading...")) {
                        unlink(part);
                        toast("The download failed. Is Wi-Fi on?");
                        sleep(2);
                        break;
                    }
                    if (rename(part, out)) {
                        unlink(part);
                        toast("Couldn’t save the PDF.");
                        sleep(2);
                        break;
                    }
                    char ap[200];
                    abs_path(p.id, ap, sizeof ap);
                    FILE *f = fopen(ap, "w");
                    if (f) { fputs(ab, f); fclose(f); }
                    saved[nsaved++] = p;
                    save_index();
                    is_saved = 1;
                }
                open_reader(&p);
                break;
            }
            if (is_saved && hit(side_b, e.x, e.y)) {
                if (!confirm) { confirm = 1; break; }
                char a[200];
                pdf_path(p.id, a, sizeof a); unlink(a);
                abs_path(p.id, a, sizeof a); unlink(a);
                int k = find_saved(p.id);
                if (k >= 0) { memmove(&saved[k], &saved[k + 1], sizeof *saved * (nsaved - k - 1)); nsaved--; }
                save_index();
                return;
            }
            press_off();
        }
    }
}

int main(void) {
    if (fb_open() || fonts_load()) return 1;
    input_open();
    signal(SIGPIPE, SIG_IGN);
    load_index();
    show(TRENDING, "");
    for (;;) {
        if (top && top >= total()) top -= PER;
        draw_main();
        flip();
        event e;
        for (;;) {
            e = input_wait(worker > 0 ? 250 : -1);
            if (e.type == EV_POWER) { cancel_fetch(); return 0; }
            if (e.type == EV_DOWN) {
                if (hit(back_btn, e.x, e.y)) press_on(back_btn);
                else if (hit(entry_r, e.x, e.y)) press_on(entry_r);
                continue;
            }
            if (e.type == EV_TAP || (e.type == EV_NONE && finished())) break;
        }
        press_forget();
        if (e.type != EV_TAP) {
            if (view == NUMBER && count == 1) {
                detail(&results[0], summaries[0]);
                show(TRENDING, "");
            }
            continue;
        }
        if (hit(back_btn, e.x, e.y)) {
            if (view == TRENDING) { cancel_fetch(); return 0; }
            show(view == RECENT ? SUBJECTS : TRENDING, "");
        } else if (hit(tab(TRENDING), e.x, e.y)) show(TRENDING, "");
        else if (hit(tab(SUBJECTS), e.x, e.y)) show(SUBJECTS, "");
        else if (hit(tab(SAVED), e.x, e.y)) show(SAVED, "");
        else if (top > 0 && hit(prev_b, e.x, e.y)) top -= PER;
        else if (top + PER < total() && hit(next_b, e.x, e.y)) top += PER;
        else if (hit(entry_r, e.x, e.y)) {
            char buf[128] = "", id[64];
            if (!text_entry("arXiv", "Keywords, paper number or URL", buf, sizeof buf, 0) || !*buf) continue;
            if (!normalise(buf, id, sizeof id)) {
                int k = find_saved(id);
                if (k >= 0) { detail(&saved[k], 0); continue; }
                snprintf(query, sizeof query, "%s", id);
                show(NUMBER, id);
            } else {
                snprintf(query, sizeof query, "%s", buf);
                show(SEARCH, query);
            }
        } else if (e.y >= LIST_Y && e.y < LIST_Y + PER * ROW_H) {
            int i = top + (e.y - LIST_Y) / ROW_H;
            if (i >= total()) continue;
            if (view == SUBJECTS) { subject = i; show(RECENT, subjects[i].code); }
            else if (view == SAVED) detail(&saved[nsaved - 1 - i], 0);
            else detail(&results[i], summaries[i]);
        }
    }
}
