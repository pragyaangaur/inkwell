/* keyboard.h: a real keyboard, over Bluetooth or anything else the kernel
 * makes an input device of. eink.h includes it. One can come and go while an
 * app runs. An app that sets want_keys gets EV_KEYPRESS events, with a
 * character or an HK_ code in x and the MOD_ keys held in y, and
 * EV_KEYBOARD when a keyboard arrives or leaves. In other apps typing only
 * keeps the Kindle awake. The layout is US English. */
#ifndef KEYBOARD_H
#define KEYBOARD_H
#include <sys/inotify.h>
#include <sys/stat.h>

#ifndef INPUT_DIR
#define INPUT_DIR "/dev/input"
#endif
enum { HK_ENTER = 2000, HK_BACK, HK_ESC, HK_TAB, HK_UP, HK_DOWN, HK_LEFT, HK_RIGHT, HK_HOME, HK_END,
       HK_PGUP, HK_PGDN, HK_INSERT, HK_DELETE, HK_F1 /* to HK_F1 + 11 */ };
enum { MOD_SHIFT = 1, MOD_CTRL = 2, MOD_ALT = 4 };

#define MAX_KEYBOARDS 4
#define KEYBOARD_EVENTS 32 /* event0 to event31 */
static struct { int fd, num; } hw_kb[MAX_KEYBOARDS] = {{-1, 0}, {-1, 0}, {-1, 0}, {-1, 0}};
static int hw_watch = -1, hw_caps;
static unsigned hw_held; /* a bit for each modifier key, left and right apart */
static int want_keys;

static int keyboards(void) {
    int n = 0;
    for (int i = 0; i < MAX_KEYBOARDS; i++) n += hw_kb[i].fd >= 0;
    return n;
}

/* 1 for something with letters on it, not a power button or a headset. */
static int is_keyboard(int fd) {
    static const unsigned char need[] = {KEY_Q, KEY_P, KEY_A, KEY_L, KEY_Z, KEY_M, KEY_SPACE, KEY_ENTER};
    unsigned char bits[KEY_MAX / 8 + 1] = {0};
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof bits), bits) < 0) return 0;
    for (unsigned i = 0; i < sizeof need; i++)
        if (!(bits[need[i] / 8] >> need[i] % 8 & 1)) return 0;
    return 1;
}

static const struct { unsigned char code, mod; } hw_mods[] = {
    {KEY_LEFTSHIFT, MOD_SHIFT}, {KEY_RIGHTSHIFT, MOD_SHIFT}, {KEY_LEFTCTRL, MOD_CTRL}, {KEY_RIGHTCTRL, MOD_CTRL},
    {KEY_LEFTALT, MOD_ALT}, {KEY_RIGHTALT, MOD_ALT},
};
#define NMODS (int)(sizeof hw_mods / sizeof hw_mods[0])

static int mods_held(void) {
    int m = 0;
    for (int i = 0; i < NMODS; i++) if (hw_held >> i & 1) m |= hw_mods[i].mod;
    return m;
}
/* Asks the keyboards which modifiers are down, for when events were lost or
 * went to another app. */
static void mods_sync(void) {
    hw_held = 0;
    for (int k = 0; k < MAX_KEYBOARDS; k++) {
        unsigned char down[KEY_MAX / 8 + 1] = {0};
        if (hw_kb[k].fd < 0 || ioctl(hw_kb[k].fd, EVIOCGKEY(sizeof down), down) < 0) continue;
        for (int i = 0; i < NMODS; i++)
            if (down[hw_mods[i].code / 8] >> hw_mods[i].code % 8 & 1) hw_held |= 1u << i;
    }
}

/* Opens keyboards that have arrived. 1 if there was one. */
static int keyboards_scan(void) {
    int found = 0;
    for (int n = 0; n < KEYBOARD_EVENTS; n++) {
        int slot = -1, have = 0;
        for (int i = 0; i < MAX_KEYBOARDS; i++) {
            if (hw_kb[i].fd >= 0 && hw_kb[i].num == n) have = 1;
            if (hw_kb[i].fd < 0 && slot < 0) slot = i;
        }
        if (have || slot < 0) continue;
        char path[64];
        snprintf(path, sizeof path, INPUT_DIR "/event%d", n);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        if (!is_keyboard(fd)) { close(fd); continue; }
        hw_kb[slot].fd = fd;
        hw_kb[slot].num = n;
        found = 1;
    }
    if (found) mods_sync();
    return found;
}

static void keyboards_open(void) {
    if (hw_watch < 0) {
        hw_watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        /* IN_ATTRIB too: a device can appear before it may be opened. */
        if (hw_watch >= 0) inotify_add_watch(hw_watch, INPUT_DIR, IN_CREATE | IN_ATTRIB);
    }
    keyboards_scan();
}

/* The character or HK_ code for a key, or 0 for one with no meaning here. */
static int key_meaning(int code, int mods) {
    static const char plain[] = "\0\0331234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
    static const char shifted[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    switch (code) {
    case KEY_ENTER: case KEY_KPENTER: return HK_ENTER;
    case KEY_BACKSPACE: return HK_BACK;
    case KEY_ESC: return HK_ESC;
    case KEY_TAB: return HK_TAB;
    case KEY_UP: return HK_UP;
    case KEY_DOWN: return HK_DOWN;
    case KEY_LEFT: return HK_LEFT;
    case KEY_RIGHT: return HK_RIGHT;
    case KEY_HOME: return HK_HOME;
    case KEY_END: return HK_END;
    case KEY_PAGEUP: return HK_PGUP;
    case KEY_PAGEDOWN: return HK_PGDN;
    case KEY_INSERT: return HK_INSERT;
    case KEY_DELETE: return HK_DELETE;
    case KEY_F11: return HK_F1 + 10;
    case KEY_F12: return HK_F1 + 11;
    case KEY_102ND: return mods & MOD_SHIFT ? '|' : '\\';
    case KEY_KPSLASH: return '/';
    }
    if (code >= KEY_F1 && code <= KEY_F10) return HK_F1 + code - KEY_F1;
    if (code >= KEY_KP7 && code <= KEY_KPDOT) return "789-456+1230."[code - KEY_KP7];
    if (code < 0 || code >= (int)sizeof plain - 1) return 0;
    int shift = !!(mods & MOD_SHIFT), c = plain[code];
    if (c >= 'a' && c <= 'z') shift ^= hw_caps;
    return shift ? shifted[code] : c;
}

/* These three are in eink.h. */
static void keypress(int code, int mods);
static void keyboards_changed(void);
static int events_waiting(void);

/* Reads what was typed. With quiet set it is dropped. */
static void keyboards_read(int quiet) {
    int changed = 0;
    char note[512];
    while (hw_watch >= 0 && read(hw_watch, note, sizeof note) > 0) changed = 1;
    if (changed) changed = keyboards_scan();
    for (int k = 0; k < MAX_KEYBOARDS; k++) {
        struct input_event ev[32];
        long n = 0;
        while (hw_kb[k].fd >= 0 && (n = read(hw_kb[k].fd, ev, sizeof ev)) > 0)
            for (int i = 0; i < n / (long)sizeof *ev; i++) {
                if (ev[i].type == EV_SYN && ev[i].code == SYN_DROPPED) { mods_sync(); continue; }
                if (ev[i].type != EV_KEY) continue;
                int mod = 0;
                for (int m = 0; m < NMODS; m++)
                    if (ev[i].code == hw_mods[m].code) {
                        mod = 1;
                        if (ev[i].value) hw_held |= 1u << m; else hw_held &= ~(1u << m);
                    }
                if (mod || !ev[i].value) continue;
                if (ev[i].code == KEY_CAPSLOCK) { hw_caps ^= ev[i].value == 1; continue; }
                int mods = mods_held(), c = key_meaning(ev[i].code, mods);
                /* A held key repeats faster than the panel can draw, so it
                 * waits until the app has caught up. */
                if (c && !quiet && (ev[i].value == 1 || !events_waiting())) keypress(c, mods);
            }
        if (hw_kb[k].fd >= 0 && (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR))) {
            close(hw_kb[k].fd); /* it left */
            hw_kb[k].fd = -1;
            mods_sync();
            changed = 1;
        }
    }
    if (changed) keyboards_changed();
}
#endif
