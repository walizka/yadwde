/* yadwde: the yadwOS desktop.
 * One small X11 program that is the whole desktop:
 *   - window manager: windows get a title bar with close / minimize / zoom buttons,
 *     drag to move, drag the edge to resize, click to focus, Alt+Tab
 *   - top bar: the Y menu, the active app's name, battery and clock
 *   - dock: app icons; click to open, a dot under running apps, click again to bring it back
 *   - launcher: Super+Space or Alt+Space, type a program name, Enter
 *   - wallpaper
 * Shortcuts work with Super or Alt (QEMU hosts often keep Super for themselves):
 *   Super/Alt+Enter terminal, Super/Alt+Space launcher, Alt+Tab next window,
 *   Alt+F4 or Super+Q close, Super+F zoom, Super+M minimize. */
#define _DEFAULT_SOURCE
#include <X11/Xatom.h>
#include <X11/Xft/Xft.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <ctype.h>
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __FreeBSD__
#include <sys/sysctl.h>
#endif

#define BAR_H    28
#define TITLE_H  28
#define EDGE     4            /* frame edge you can grab to resize */
#define ICON     52
#define DOCK_PAD 10
#define DOCK_H   (ICON + 2 * DOCK_PAD + 8)
#define MENU_W   230
#define ITEM_H   28
#define LAUNCH_W 560
#define LAUNCH_ROWS 8

/* ---------- colors (yadwOS: deep teal and cyan) ---------- */
enum { C_BAR, C_BARTEXT, C_ACCENT, C_TITLE_ON, C_TITLE_OFF, C_TITLETEXT, C_TITLETEXT_OFF, C_EDGE,
       C_RED, C_YELLOW, C_GREEN, C_DOCK, C_DOCKEDGE, C_MENU, C_MENUSEL, C_DIM, C_COUNT };
static const char *colname[C_COUNT] = {
    "#0c1a22", "#e6f1f5", "#22c3e6", "#2a3a46", "#1b262e", "#e6f1f5", "#8297a3", "#0e171d",
    "#ff5f57", "#febc2e", "#28c840", "#14232c", "#2f4a58", "#16252e", "#1f7f99", "#6f8792",
};

typedef struct Client {
    Window win, frame;
    int x, y, w, h;                 /* client area */
    int min, max, ox, oy, ow, oh;   /* minimized, zoomed (+ geometry before zoom) */
    char title[256], cls[64];
    struct Client *next;
} Client;

typedef struct { char name[32], cmd[256], cls[64], color[16], glyph[16]; int x; } DockItem;

static Display *dpy;
static int scr, sw, sh;
static Window root, bar, dock, menu, launcher;
static Visual *vis;
static Colormap cmap;
static unsigned long px[C_COUNT];
static XftColor xc[C_COUNT];
static XftFont *font, *bold, *big;
static Client *clients, *focused;
static Atom wm_protocols, wm_delete, wm_state, wm_change_state, net_wm_name, net_active, net_supported,
            net_client_list, net_wm_type, net_type_dock, net_type_desktop, utf8;
static DockItem items[16];
static int nitems, dock_x, dock_w;
static int menu_open, launch_open, launch_sel;
static char launch_text[128];
static char **progs;
static int nprogs;
static unsigned int numlock;
static const char *terminal = "st";

/* drag state */
static enum { DRAG_NONE, DRAG_MOVE, DRAG_RESIZE } drag;
static Client *drag_c;
static int drag_px, drag_py, drag_x, drag_y, drag_w, drag_h;

static int xerror(Display *d, XErrorEvent *e) { (void)d; (void)e; return 0; }   /* windows vanish: fine */

/* ---------- helpers ---------- */
static void spawn(const char *cmd) {
    if (fork() == 0) {
        setsid();
        signal(SIGCHLD, SIG_DFL);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
}

static int in_path(const char *cmd) {
    char prog[128], *path = getenv("PATH"), buf[512];
    size_t n = strcspn(cmd, " ");
    if (n >= sizeof prog) return 0;
    memcpy(prog, cmd, n); prog[n] = 0;
    if (strchr(prog, '/')) return access(prog, X_OK) == 0;
    char *p = strdup(path ? path : "/bin:/usr/bin:/usr/local/bin"), *save, *d;
    int found = 0;
    for (d = strtok_r(p, ":", &save); d && !found; d = strtok_r(NULL, ":", &save)) {
        snprintf(buf, sizeof buf, "%s/%s", d, prog);
        found = access(buf, X_OK) == 0;
    }
    free(p);
    return found;
}

static int text_w(XftFont *f, const char *s) {
    XGlyphInfo g;
    XftTextExtentsUtf8(dpy, f, (const FcChar8 *)s, strlen(s), &g);
    return g.xOff;
}

static void text(XftDraw *d, XftFont *f, int c, int x, int y, const char *s) {
    XftDrawStringUtf8(d, &xc[c], f, x, y, (const FcChar8 *)s, strlen(s));
}

static void fill(Drawable d, GC gc, int c, int x, int y, int w, int h) {
    XSetForeground(dpy, gc, px[c]);
    XFillRectangle(dpy, d, gc, x, y, w, h);
}

static void round_rect(Drawable d, GC gc, unsigned long color, int x, int y, int w, int h, int r) {
    XSetForeground(dpy, gc, color);
    XFillRectangle(dpy, d, gc, x + r, y, w - 2 * r, h);
    XFillRectangle(dpy, d, gc, x, y + r, w, h - 2 * r);
    XFillArc(dpy, d, gc, x, y, 2 * r, 2 * r, 0, 360 * 64);
    XFillArc(dpy, d, gc, x + w - 2 * r, y, 2 * r, 2 * r, 0, 360 * 64);
    XFillArc(dpy, d, gc, x, y + h - 2 * r, 2 * r, 2 * r, 0, 360 * 64);
    XFillArc(dpy, d, gc, x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 360 * 64);
}

static unsigned long rgb(const char *spec) {
    XColor c;
    XParseColor(dpy, cmap, spec, &c);
    XAllocColor(dpy, cmap, &c);
    return c.pixel;
}

static Client *find(Window w) {
    for (Client *c = clients; c; c = c->next) if (c->win == w || c->frame == w) return c;
    return NULL;
}

static void work_area(int *x, int *y, int *w, int *h) {
    *x = 0; *y = BAR_H; *w = sw; *h = sh - BAR_H - DOCK_H;
}

/* ---------- titles and classes ---------- */
static void update_title(Client *c) {
    XTextProperty tp;
    c->title[0] = 0;
    if ((XGetTextProperty(dpy, c->win, &tp, net_wm_name) || XGetWMName(dpy, c->win, &tp)) && tp.value) {
        snprintf(c->title, sizeof c->title, "%s", (char *)tp.value);
        XFree(tp.value);
    }
    XClassHint ch = {0};
    if (XGetClassHint(dpy, c->win, &ch)) {
        snprintf(c->cls, sizeof c->cls, "%s", ch.res_class ? ch.res_class : "");
        if (ch.res_name) XFree(ch.res_name);
        if (ch.res_class) XFree(ch.res_class);
    }
}

static void app_name(Client *c, char *out, size_t n) {
    if (!c) { snprintf(out, n, "Desktop"); return; }
    for (int i = 0; i < nitems; i++)
        if (!strcasecmp(items[i].cls, c->cls)) { snprintf(out, n, "%s", items[i].name); return; }
    if (!strncasecmp(c->cls, "st", 2) && (!c->cls[2] || c->cls[2] == '-')) { snprintf(out, n, "Terminal"); return; }
    snprintf(out, n, "%s", c->cls[0] ? c->cls : "App");
    out[0] = toupper((unsigned char)out[0]);
}

/* ---------- drawing ---------- */
static void draw_frame(Client *c) {
    int fw = c->w + 2 * EDGE, fh = c->h + TITLE_H + EDGE;
    int on = c == focused;
    Pixmap pm = XCreatePixmap(dpy, c->frame, fw, TITLE_H, DefaultDepth(dpy, scr));
    GC gc = XCreateGC(dpy, pm, 0, NULL);
    fill(pm, gc, on ? C_TITLE_ON : C_TITLE_OFF, 0, 0, fw, TITLE_H);
    int cols[3] = { C_RED, C_YELLOW, C_GREEN };
    for (int i = 0; i < 3; i++) {
        XSetForeground(dpy, gc, px[on ? cols[i] : C_DIM]);
        XFillArc(dpy, pm, gc, 12 + i * 20, (TITLE_H - 12) / 2, 12, 12, 0, 360 * 64);
    }
    XftDraw *d = XftDrawCreate(dpy, pm, vis, cmap);
    char t[256];
    snprintf(t, sizeof t, "%s", c->title[0] ? c->title : c->cls);
    int tw = text_w(bold, t);
    while (tw > fw - 140 && strlen(t) > 4) { t[strlen(t) - 4] = 0; strcat(t, "..."); tw = text_w(bold, t); }
    text(d, bold, on ? C_TITLETEXT : C_TITLETEXT_OFF, (fw - tw) / 2, (TITLE_H + bold->ascent - bold->descent) / 2, t);
    XftDrawDestroy(d);
    XCopyArea(dpy, pm, c->frame, gc, 0, 0, fw, TITLE_H, 0, 0);
    XSetForeground(dpy, gc, px[C_EDGE]);
    XFillRectangle(dpy, c->frame, gc, 0, TITLE_H, EDGE, fh - TITLE_H);
    XFillRectangle(dpy, c->frame, gc, fw - EDGE, TITLE_H, EDGE, fh - TITLE_H);
    XFillRectangle(dpy, c->frame, gc, 0, fh - EDGE, fw, EDGE);
    XFreeGC(dpy, gc);
    XFreePixmap(dpy, pm);
}

static void draw_bar(void) {
    Pixmap pm = XCreatePixmap(dpy, bar, sw, BAR_H, DefaultDepth(dpy, scr));
    GC gc = XCreateGC(dpy, pm, 0, NULL);
    fill(pm, gc, C_BAR, 0, 0, sw, BAR_H);
    XftDraw *d = XftDrawCreate(dpy, pm, vis, cmap);
    int base = (BAR_H + bold->ascent - bold->descent) / 2;
    if (menu_open) round_rect(pm, gc, px[C_MENUSEL], 6, 3, 30, BAR_H - 6, 6);
    text(d, bold, C_ACCENT, 15, base, "Y");
    char name[64];
    app_name(focused, name, sizeof name);
    text(d, bold, C_BARTEXT, 48, base, name);

    char right[96] = "", clock[48];
    time_t now = time(NULL);
    strftime(clock, sizeof clock, "%a %d %b  %H:%M", localtime(&now));
#ifdef __FreeBSD__
    int life; size_t len = sizeof life;
    if (sysctlbyname("hw.acpi.battery.life", &life, &len, NULL, 0) == 0 && life >= 0)
        snprintf(right, sizeof right, "%d%%   ", life);
#endif
    strncat(right, clock, sizeof right - strlen(right) - 1);
    text(d, font, C_BARTEXT, sw - text_w(font, right) - 14, base, right);
    XftDrawDestroy(d);
    XCopyArea(dpy, pm, bar, gc, 0, 0, sw, BAR_H, 0, 0);
    XFreeGC(dpy, gc);
    XFreePixmap(dpy, pm);
}

static int item_running(DockItem *it) {
    for (Client *c = clients; c; c = c->next) if (!strcasecmp(c->cls, it->cls)) return 1;
    return 0;
}

static void layout_dock(void) {
    int shown = 0;
    for (int i = 0; i < nitems; i++) if (in_path(items[i].cmd)) shown++;
    dock_w = shown * (ICON + DOCK_PAD) + DOCK_PAD;
    dock_x = (sw - dock_w) / 2;
    int x = DOCK_PAD;
    for (int i = 0; i < nitems; i++) {
        items[i].x = in_path(items[i].cmd) ? x : -1;
        if (items[i].x >= 0) x += ICON + DOCK_PAD;
    }
    XMoveResizeWindow(dpy, dock, dock_x, sh - DOCK_H + 4, dock_w, DOCK_H - 8);
}

static void draw_dock(void) {
    int dh = DOCK_H - 8;
    Pixmap pm = XCreatePixmap(dpy, dock, dock_w, dh, DefaultDepth(dpy, scr));
    GC gc = XCreateGC(dpy, pm, 0, NULL);
    XSetForeground(dpy, gc, px[C_BAR]);
    XFillRectangle(dpy, pm, gc, 0, 0, dock_w, dh);      /* behind the rounded corners: wallpaper-ish */
    round_rect(pm, gc, px[C_DOCKEDGE], 0, 0, dock_w, dh, 16);
    round_rect(pm, gc, px[C_DOCK], 1, 1, dock_w - 2, dh - 2, 15);
    XftDraw *d = XftDrawCreate(dpy, pm, vis, cmap);
    for (int i = 0; i < nitems; i++) {
        DockItem *it = &items[i];
        if (it->x < 0) continue;
        round_rect(pm, gc, rgb(it->color), it->x, DOCK_PAD, ICON, ICON, 12);
        int gw = text_w(big, it->glyph);
        text(d, big, C_BARTEXT, it->x + (ICON - gw) / 2, DOCK_PAD + (ICON + big->ascent - big->descent) / 2, it->glyph);
        if (item_running(it)) {
            XSetForeground(dpy, gc, px[C_BARTEXT]);
            XFillArc(dpy, pm, gc, it->x + ICON / 2 - 2, DOCK_PAD + ICON + 3, 5, 5, 0, 360 * 64);
        }
    }
    XftDrawDestroy(d);
    XCopyArea(dpy, pm, dock, gc, 0, 0, dock_w, dh, 0, 0);
    XFreeGC(dpy, gc);
    XFreePixmap(dpy, pm);
}

/* Y menu */
static const char *menu_items[] = { "About yadwOS", "Terminal", "Apps...", "-", "Log Out", "Restart", "Shut Down" };
#define NMENU (int)(sizeof menu_items / sizeof *menu_items)

static int menu_h(void) {
    int h = 8;
    for (int i = 0; i < NMENU; i++) h += menu_items[i][0] == '-' ? 9 : ITEM_H;
    return h;
}

static void draw_menu(int hover) {
    int h = menu_h();
    Pixmap pm = XCreatePixmap(dpy, menu, MENU_W, h, DefaultDepth(dpy, scr));
    GC gc = XCreateGC(dpy, pm, 0, NULL);
    fill(pm, gc, C_DOCKEDGE, 0, 0, MENU_W, h);
    fill(pm, gc, C_MENU, 1, 1, MENU_W - 2, h - 2);
    XftDraw *d = XftDrawCreate(dpy, pm, vis, cmap);
    int y = 4;
    for (int i = 0; i < NMENU; i++) {
        if (menu_items[i][0] == '-') { fill(pm, gc, C_DOCKEDGE, 10, y + 4, MENU_W - 20, 1); y += 9; continue; }
        if (i == hover) round_rect(pm, gc, px[C_MENUSEL], 5, y, MENU_W - 10, ITEM_H, 5);
        text(d, font, C_BARTEXT, 16, y + (ITEM_H + font->ascent - font->descent) / 2, menu_items[i]);
        y += ITEM_H;
    }
    XftDrawDestroy(d);
    XCopyArea(dpy, pm, menu, gc, 0, 0, MENU_W, h, 0, 0);
    XFreeGC(dpy, gc);
    XFreePixmap(dpy, pm);
}

static int menu_hit(int y) {
    int top = 4;
    for (int i = 0; i < NMENU; i++) {
        int ih = menu_items[i][0] == '-' ? 9 : ITEM_H;
        if (y >= top && y < top + ih) return menu_items[i][0] == '-' ? -1 : i;
        top += ih;
    }
    return -1;
}

/* launcher */
static int prog_cmp(const void *a, const void *b) { return strcmp(*(char **)a, *(char **)b); }

static void load_progs(void) {
    if (progs) return;
    const char *dirs[] = { "/usr/local/bin", "/usr/bin", "/bin", "/usr/local/sbin", "/usr/sbin" };
    int cap = 4096;
    progs = malloc(cap * sizeof *progs);
    for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
        DIR *dir = opendir(dirs[i]);
        struct dirent *e;
        while (dir && (e = readdir(dir))) {
            if (e->d_name[0] == '.') continue;
            int dup = 0;
            for (int j = 0; j < nprogs && !dup; j++) dup = !strcmp(progs[j], e->d_name);
            if (dup) continue;
            if (nprogs == cap) { cap *= 2; progs = realloc(progs, cap * sizeof *progs); }
            progs[nprogs++] = strdup(e->d_name);
        }
        if (dir) closedir(dir);
    }
    qsort(progs, nprogs, sizeof *progs, prog_cmp);
}

static int matches(char **out, int max) {
    int n = 0;
    size_t len = strlen(launch_text);
    for (int pass = 0; pass < 2 && n < max; pass++)          /* names starting with the text, then containing it */
        for (int i = 0; i < nprogs && n < max; i++) {
            int pre = !strncmp(progs[i], launch_text, len);
            if ((pass == 0 && pre) || (pass == 1 && !pre && len && strstr(progs[i], launch_text))) out[n++] = progs[i];
        }
    return n;
}

static int valid_pkg(const char *s) {
    for (; *s; s++) if (!(islower((unsigned char)*s) || isdigit((unsigned char)*s) || *s == '-' || *s == '_')) return 0;
    return 1;
}

static void draw_launcher(void) {
    int h = 56 + LAUNCH_ROWS * ITEM_H + 8;
    Pixmap pm = XCreatePixmap(dpy, launcher, LAUNCH_W, h, DefaultDepth(dpy, scr));
    GC gc = XCreateGC(dpy, pm, 0, NULL);
    fill(pm, gc, C_ACCENT, 0, 0, LAUNCH_W, h);
    fill(pm, gc, C_MENU, 2, 2, LAUNCH_W - 4, h - 4);
    XftDraw *d = XftDrawCreate(dpy, pm, vis, cmap);
    char shown[160];
    snprintf(shown, sizeof shown, "%s_", launch_text);
    text(d, big, launch_text[0] ? C_BARTEXT : C_DIM, 18, 38, launch_text[0] ? shown : "Type an app name...");
    fill(pm, gc, C_DOCKEDGE, 12, 52, LAUNCH_W - 24, 1);
    char *m[LAUNCH_ROWS];
    int n = matches(m, LAUNCH_ROWS);
    if (launch_sel >= n) launch_sel = n ? n - 1 : 0;
    if (!n && launch_text[0]) {
        char hint[200];
        snprintf(hint, sizeof hint, valid_pkg(launch_text) ? "Not installed. Enter: install \"%s\" with pkg"
                                                           : "No app named \"%s\"", launch_text);
        round_rect(pm, gc, px[C_MENUSEL], 8, 58, LAUNCH_W - 16, ITEM_H, 5);
        text(d, font, C_BARTEXT, 20, 58 + (ITEM_H + font->ascent - font->descent) / 2, hint);
    }
    for (int i = 0; i < n; i++) {
        int y = 58 + i * ITEM_H;
        if (i == launch_sel) round_rect(pm, gc, px[C_MENUSEL], 8, y, LAUNCH_W - 16, ITEM_H, 5);
        text(d, font, C_BARTEXT, 20, y + (ITEM_H + font->ascent - font->descent) / 2, m[i]);
    }
    XftDrawDestroy(d);
    XCopyArea(dpy, pm, launcher, gc, 0, 0, LAUNCH_W, h, 0, 0);
    XFreeGC(dpy, gc);
    XFreePixmap(dpy, pm);
}

/* wallpaper: a deep teal gradient with a faint Y */
static void wallpaper(void) {
    Pixmap pm = XCreatePixmap(dpy, root, sw, sh, DefaultDepth(dpy, scr));
    GC gc = XCreateGC(dpy, pm, 0, NULL);
    for (int y = 0; y < sh; y += 2) {
        double t = (double)y / sh;
        int r = 8 + (int)(10 * t), g = 38 - (int)(18 * t), b = 52 - (int)(14 * t);
        char spec[16];
        snprintf(spec, sizeof spec, "#%02x%02x%02x", r, g, b);
        XSetForeground(dpy, gc, rgb(spec));
        XFillRectangle(dpy, pm, gc, 0, y, sw, 2);
    }
    XSetForeground(dpy, gc, rgb("#1d4a5c"));
    XSetLineAttributes(dpy, gc, sh / 40, LineSolid, CapRound, JoinRound);
    int cx = sw / 2, cy = sh / 2 - sh / 20, s = sh / 6;
    XDrawLine(dpy, pm, gc, cx - s, cy - s, cx, cy);
    XDrawLine(dpy, pm, gc, cx + s, cy - s, cx, cy);
    XDrawLine(dpy, pm, gc, cx, cy, cx, cy + s);
    XSetWindowBackgroundPixmap(dpy, root, pm);
    XClearWindow(dpy, root);
    XFreeGC(dpy, gc);
    XFreePixmap(dpy, pm);
}

/* ---------- window management ---------- */
static void client_list(void) {
    Window ws[256];
    int n = 0;
    for (Client *c = clients; c && n < 256; c = c->next) ws[n++] = c->win;
    XChangeProperty(dpy, root, net_client_list, XA_WINDOW, 32, PropModeReplace, (unsigned char *)ws, n);
}

static void place(Client *c) {
    XMoveResizeWindow(dpy, c->frame, c->x - EDGE, c->y - TITLE_H, c->w + 2 * EDGE, c->h + TITLE_H + EDGE);
    XMoveResizeWindow(dpy, c->win, EDGE, TITLE_H, c->w, c->h);
}

static void keep_panels_on_top(void) {
    XRaiseWindow(dpy, bar);
    XRaiseWindow(dpy, dock);
    if (menu_open) XRaiseWindow(dpy, menu);
    if (launch_open) XRaiseWindow(dpy, launcher);
}

static void focus(Client *c) {
    Client *old = focused;
    focused = c;
    if (old && old != c) draw_frame(old);
    if (c) {
        XRaiseWindow(dpy, c->frame);
        XSetInputFocus(dpy, c->win, RevertToPointerRoot, CurrentTime);
        XChangeProperty(dpy, root, net_active, XA_WINDOW, 32, PropModeReplace, (unsigned char *)&c->win, 1);
        draw_frame(c);
    } else {
        XSetInputFocus(dpy, root, RevertToPointerRoot, CurrentTime);
    }
    keep_panels_on_top();
    draw_bar();
}

static void set_wm_state(Client *c, long state) {
    long data[2] = { state, None };
    XChangeProperty(dpy, c->win, wm_state, wm_state, 32, PropModeReplace, (unsigned char *)data, 2);
}

static void manage(Window w) {
    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, w, &wa) || wa.override_redirect || find(w)) return;
    Atom type; int fmt; unsigned long n, after; unsigned char *prop = NULL;
    if (XGetWindowProperty(dpy, w, net_wm_type, 0, 1, False, XA_ATOM, &type, &fmt, &n, &after, &prop) == Success && prop) {
        Atom t = *(Atom *)prop;
        XFree(prop);
        if (t == net_type_dock || t == net_type_desktop) { XMapWindow(dpy, w); return; }
    }
    Client *c = calloc(1, sizeof *c);
    c->win = w;
    update_title(c);
    int ax, ay, aw, ah;
    work_area(&ax, &ay, &aw, &ah);
    c->w = wa.width < 80 ? 640 : wa.width;
    c->h = wa.height < 40 ? 420 : wa.height;
    if (c->w > aw - 2 * EDGE) c->w = aw - 2 * EDGE;
    if (c->h > ah - TITLE_H - EDGE) c->h = ah - TITLE_H - EDGE;
    static int cascade;
    XSizeHints hints; long supplied;
    if (XGetWMNormalHints(dpy, w, &hints, &supplied) && (hints.flags & USPosition) && wa.x > 0) {
        c->x = wa.x; c->y = wa.y < ay + TITLE_H ? ay + TITLE_H : wa.y;
    } else {                                            /* centered, cascading a little */
        c->x = ax + (aw - c->w) / 2 + cascade;
        c->y = ay + TITLE_H + (ah - c->h - TITLE_H) / 3 + cascade;
        cascade = (cascade + 28) % 140;
    }
    c->frame = XCreateSimpleWindow(dpy, root, 0, 0, 1, 1, 0, 0, px[C_TITLE_OFF]);
    XSelectInput(dpy, c->frame, ButtonPressMask | ButtonReleaseMask | ExposureMask | SubstructureRedirectMask | SubstructureNotifyMask);
    XSelectInput(dpy, w, PropertyChangeMask | StructureNotifyMask);
    XAddToSaveSet(dpy, w);
    XSetWindowBorderWidth(dpy, w, 0);
    XReparentWindow(dpy, w, c->frame, EDGE, TITLE_H);
    /* clicks inside a window focus it, then pass through */
    XGrabButton(dpy, AnyButton, AnyModifier, w, False, ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);
    place(c);
    c->next = clients;
    clients = c;
    set_wm_state(c, NormalState);
    XMapWindow(dpy, w);
    XMapWindow(dpy, c->frame);
    client_list();
    focus(c);
    draw_dock();
}

static void unmanage(Client *c, int destroyed) {
    Client **p = &clients;
    while (*p && *p != c) p = &(*p)->next;
    if (*p) *p = c->next;
    if (!destroyed) {
        XUngrabButton(dpy, AnyButton, AnyModifier, c->win);
        XReparentWindow(dpy, c->win, root, c->x, c->y);
        XRemoveFromSaveSet(dpy, c->win);
    }
    XDestroyWindow(dpy, c->frame);
    if (focused == c) {
        focused = NULL;
        for (Client *n = clients; n; n = n->next) if (!n->min) { focus(n); break; }
        if (!focused) focus(NULL);
    }
    free(c);
    client_list();
    draw_dock();
    draw_bar();
}

static void close_client(Client *c) {
    Atom *protos; int n, can = 0;
    if (XGetWMProtocols(dpy, c->win, &protos, &n)) {
        for (int i = 0; i < n; i++) if (protos[i] == wm_delete) can = 1;
        XFree(protos);
    }
    if (can) {
        XEvent e = { .xclient = { .type = ClientMessage, .window = c->win, .message_type = wm_protocols,
                                  .format = 32, .data.l = { (long)wm_delete, CurrentTime } } };
        XSendEvent(dpy, c->win, False, NoEventMask, &e);
    } else {
        XKillClient(dpy, c->win);
    }
}

static void minimize(Client *c) {
    c->min = 1;
    XUnmapWindow(dpy, c->frame);
    set_wm_state(c, IconicState);
    if (focused == c) {
        focused = NULL;
        for (Client *n = clients; n; n = n->next) if (!n->min) { focus(n); break; }
        if (!focused) focus(NULL);
    }
}

static void restore(Client *c) {
    if (c->min) { c->min = 0; XMapWindow(dpy, c->frame); set_wm_state(c, NormalState); }
    focus(c);
}

static void zoom(Client *c) {
    if (c->max) {
        c->x = c->ox; c->y = c->oy; c->w = c->ow; c->h = c->oh; c->max = 0;
    } else {
        int ax, ay, aw, ah;
        work_area(&ax, &ay, &aw, &ah);
        c->ox = c->x; c->oy = c->y; c->ow = c->w; c->oh = c->h; c->max = 1;
        c->x = ax + EDGE; c->y = ay + TITLE_H; c->w = aw - 2 * EDGE; c->h = ah - TITLE_H - EDGE;
    }
    place(c);
    draw_frame(c);
}

static void next_window(void) {
    if (!clients) return;
    Client *c = focused && focused->next ? focused->next : clients;   /* next in the list, wrapping */
    restore(c);
}

/* ---------- menus and launcher ---------- */
static void open_menu(void) {
    menu_open = 1;
    XMoveResizeWindow(dpy, menu, 6, BAR_H, MENU_W, menu_h());
    XMapRaised(dpy, menu);
    draw_menu(-1);
    XGrabPointer(dpy, root, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                 GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
    draw_bar();
}

static void close_menu(void) {
    menu_open = 0;
    XUnmapWindow(dpy, menu);
    XUngrabPointer(dpy, CurrentTime);
    draw_bar();
}

static void open_launcher(void) {
    load_progs();
    launch_open = 1;
    launch_text[0] = 0;
    launch_sel = 0;
    int h = 56 + LAUNCH_ROWS * ITEM_H + 8;
    XMoveResizeWindow(dpy, launcher, (sw - LAUNCH_W) / 2, sh / 5, LAUNCH_W, h);
    XMapRaised(dpy, launcher);
    XGrabKeyboard(dpy, root, True, GrabModeAsync, GrabModeAsync, CurrentTime);
    draw_launcher();
}

static void close_launcher(void) {
    launch_open = 0;
    XUnmapWindow(dpy, launcher);
    XUngrabKeyboard(dpy, CurrentTime);
    if (focused) XSetInputFocus(dpy, focused->win, RevertToPointerRoot, CurrentTime);
}

static void run_in_terminal(const char *what) {
    char cmd[512];
    snprintf(cmd, sizeof cmd, "%s %s", terminal, what);
    spawn(cmd);
}

static void menu_action(int i) {
    close_menu();
    if (i < 0) return;
    const char *m = menu_items[i];
    if (!strcmp(m, "About yadwOS"))
        run_in_terminal("-c About -g 72x20 -e sh -c 'clear; fastfetch; printf \"\\n  press Enter to close\"; read x'");
    else if (!strcmp(m, "Terminal")) spawn(terminal);
    else if (!strcmp(m, "Apps...")) open_launcher();
    else if (!strcmp(m, "Log Out")) exit(0);
    else if (!strcmp(m, "Restart")) spawn("shutdown -r now || sudo shutdown -r now");
    else if (!strcmp(m, "Shut Down")) spawn("shutdown -p now || sudo shutdown -p now");
}

static void dock_click(int x) {
    for (int i = 0; i < nitems; i++) {
        DockItem *it = &items[i];
        if (it->x < 0 || x < it->x || x >= it->x + ICON) continue;
        for (Client *c = clients; c; c = c->next)          /* already open: bring it back */
            if (!strcasecmp(c->cls, it->cls)) {
                if (c == focused && !c->min) minimize(c); else restore(c);
                return;
            }
        spawn(it->cmd);
        return;
    }
}

/* ---------- dock config ---------- */
static void add_item(const char *name, const char *cmd, const char *cls, const char *color, const char *glyph) {
    if (nitems == 16) return;
    DockItem *it = &items[nitems++];
    snprintf(it->name, sizeof it->name, "%s", name);
    snprintf(it->cmd, sizeof it->cmd, "%s", cmd);
    snprintf(it->cls, sizeof it->cls, "%s", cls);
    snprintf(it->color, sizeof it->color, "%s", color);
    snprintf(it->glyph, sizeof it->glyph, "%s", glyph);
}

/* ~/.config/yadwde/dock: one app per line,  Name | command | window class | #color | icon text */
static void load_dock(void) {
    char path[512], line[512];
    snprintf(path, sizeof path, "%s/.config/yadwde/dock", getenv("HOME") ? getenv("HOME") : ".");
    FILE *f = fopen(path, "r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            if (line[0] == '#' || line[0] == '\n') continue;
            char *field[5] = {0}, *save, *p = strtok_r(line, "|\n", &save);
            for (int i = 0; i < 5 && p; i++, p = strtok_r(NULL, "|\n", &save)) {
                while (*p == ' ') p++;
                char *e = p + strlen(p);
                while (e > p && e[-1] == ' ') *--e = 0;
                field[i] = p;
            }
            if (field[4]) add_item(field[0], field[1], field[2], field[3], field[4]);
        }
        fclose(f);
    }
    if (nitems) return;
    char cmd[256];
    add_item("Terminal", terminal, "st-256color", "#2b3a44", ">_");
    add_item("Browser", "firefox", "firefox", "#d1520f", "@");
    snprintf(cmd, sizeof cmd, "%s -c Matrix -e yadwsh -c cmatrix", terminal);
    add_item("Matrix", cmd, "Matrix", "#0f7a3b", "01");
    snprintf(cmd, sizeof cmd, "%s -c Snake -e yadwsh -c snake", terminal);
    add_item("Snake", cmd, "Snake", "#6b9a1d", "S");
    snprintf(cmd, sizeof cmd, "%s -c Monitor -e top", terminal);
    add_item("Monitor", cmd, "Monitor", "#7a3fa0", "%");
    snprintf(cmd, sizeof cmd, "%s -c About -g 72x20 -e sh -c 'clear; fastfetch; printf \"\\n  press Enter to close\"; read x'", terminal);
    add_item("About", cmd, "About", "#1f7f99", "Y");
}

/* ---------- keys ---------- */
static void grab(KeySym sym, unsigned int mod) {
    KeyCode k = XKeysymToKeycode(dpy, sym);
    unsigned int extra[] = { 0, LockMask, numlock, numlock | LockMask };
    for (int i = 0; i < 4; i++) XGrabKey(dpy, k, mod | extra[i], root, True, GrabModeAsync, GrabModeAsync);
}

static void setup_keys(void) {
    XModifierKeymap *mm = XGetModifierMapping(dpy);
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < mm->max_keypermod; j++)
            if (mm->modifiermap[i * mm->max_keypermod + j] == XKeysymToKeycode(dpy, XK_Num_Lock)) numlock = 1 << i;
    XFreeModifiermap(mm);
    unsigned int mods[] = { Mod4Mask, Mod1Mask };
    for (int i = 0; i < 2; i++) {
        grab(XK_Return, mods[i]);
        grab(XK_space, mods[i]);
    }
    grab(XK_Tab, Mod1Mask);
    grab(XK_F4, Mod1Mask);
    grab(XK_q, Mod4Mask);
    grab(XK_f, Mod4Mask);
    grab(XK_m, Mod4Mask);
}

static void key(XKeyEvent *e) {
    KeySym sym = XLookupKeysym(e, 0);
    unsigned int st = e->state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);
    if (launch_open) {
        char buf[32];
        KeySym s2;
        int n = XLookupString(e, buf, sizeof buf, &s2, NULL);
        char *m[LAUNCH_ROWS];
        int nm = matches(m, LAUNCH_ROWS);
        if (s2 == XK_Escape) { close_launcher(); return; }
        if (s2 == XK_Return || s2 == XK_KP_Enter) {
            char cmd[320];
            if (nm) snprintf(cmd, sizeof cmd, "%s", m[launch_sel]);
            else if (launch_text[0] && valid_pkg(launch_text))          /* not installed: offer pkg */
                snprintf(cmd, sizeof cmd, "%s -e yadwsh -c 'pkg install %s'", terminal, launch_text);
            else cmd[0] = 0;
            close_launcher();
            if (cmd[0]) spawn(cmd);
            return;
        }
        if (s2 == XK_Down && launch_sel < nm - 1) launch_sel++;
        else if (s2 == XK_Up && launch_sel > 0) launch_sel--;
        else if (s2 == XK_BackSpace) { size_t l = strlen(launch_text); if (l) launch_text[l - 1] = 0; launch_sel = 0; }
        else if (n == 1 && isprint((unsigned char)buf[0]) && strlen(launch_text) < sizeof launch_text - 1) {
            size_t l = strlen(launch_text);
            launch_text[l] = buf[0];
            launch_text[l + 1] = 0;
            launch_sel = 0;
        }
        draw_launcher();
        return;
    }
    if (sym == XK_Return && (st & (Mod4Mask | Mod1Mask))) spawn(terminal);
    else if (sym == XK_space && (st & (Mod4Mask | Mod1Mask))) open_launcher();
    else if (sym == XK_Tab && (st & Mod1Mask)) next_window();
    else if ((sym == XK_F4 && (st & Mod1Mask)) || (sym == XK_q && (st & Mod4Mask))) { if (focused) close_client(focused); }
    else if (sym == XK_f && (st & Mod4Mask)) { if (focused) zoom(focused); }
    else if (sym == XK_m && (st & Mod4Mask)) { if (focused) minimize(focused); }
}

/* ---------- mouse ---------- */
static void button(XButtonEvent *e) {
    if (menu_open) {
        if (e->window == menu) { menu_action(menu_hit(e->y)); return; }
        close_menu();
        if (e->window == bar && e->x < 40) return;          /* the Y button toggles */
    }
    if (e->window == bar) {
        if (e->x < 40) open_menu();
        return;
    }
    if (e->window == dock) { dock_click(e->x); return; }
    if (e->window == launcher) return;
    if (launch_open) close_launcher();

    Client *c = find(e->window);
    if (!c) return;
    if (e->window == c->win) {                                  /* click inside: focus, pass the click on */
        if (c != focused) focus(c);
        XAllowEvents(dpy, ReplayPointer, CurrentTime);
        return;
    }
    if (c != focused) focus(c);
    int fw = c->w + 2 * EDGE;
    if (e->y < TITLE_H && e->button == Button1) {
        for (int i = 0; i < 3; i++)
            if (e->x >= 10 + i * 20 && e->x < 26 + i * 20) {
                if (i == 0) close_client(c); else if (i == 1) minimize(c); else zoom(c);
                return;
            }
        if (e->type == ButtonPress && e->x > 70 && e->x < fw) {
            static Time last;
            if (e->time - last < 350) { zoom(c); last = 0; return; }   /* double-click the title */
            last = e->time;
        }
        drag = DRAG_MOVE;
    } else {
        drag = DRAG_RESIZE;
    }
    drag_c = c;
    drag_px = e->x_root; drag_py = e->y_root;
    drag_x = c->x; drag_y = c->y; drag_w = c->w; drag_h = c->h;
    XGrabPointer(dpy, c->frame, False, PointerMotionMask | ButtonReleaseMask, GrabModeAsync, GrabModeAsync,
                 None, None, CurrentTime);
}

static void motion(XMotionEvent *e) {
    if (menu_open && e->window == menu) { draw_menu(menu_hit(e->y)); return; }
    if (!drag || !drag_c) return;
    while (XCheckTypedEvent(dpy, MotionNotify, (XEvent *)e)) ;     /* only the latest position */
    int dx = e->x_root - drag_px, dy = e->y_root - drag_py;
    Client *c = drag_c;
    if (drag == DRAG_MOVE) {
        c->x = drag_x + dx;
        c->y = drag_y + dy;
        if (c->y < BAR_H + TITLE_H) c->y = BAR_H + TITLE_H;
        c->max = 0;
    } else {
        c->w = drag_w + dx < 120 ? 120 : drag_w + dx;
        c->h = drag_h + dy < 60 ? 60 : drag_h + dy;
    }
    place(c);
    if (drag == DRAG_RESIZE) draw_frame(c);
}

/* ---------- main ---------- */
static Window panel(int x, int y, int w, int h) {
    XSetWindowAttributes a = { .override_redirect = True, .background_pixel = px[C_BAR],
                               .event_mask = ButtonPressMask | ButtonReleaseMask | ExposureMask | PointerMotionMask };
    return XCreateWindow(dpy, root, x, y, w, h, 0, CopyFromParent, InputOutput, CopyFromParent,
                         CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
}

static int other_wm;
static int wm_check(Display *d, XErrorEvent *e) { (void)d; (void)e; other_wm = 1; return 0; }

int main(void) {
    if (!(dpy = XOpenDisplay(NULL))) { fprintf(stderr, "yadwde: no X display\n"); return 1; }
    signal(SIGCHLD, SIG_IGN);
    if (in_path("st")) terminal = "st -f monospace:size=12";
    else if (in_path("xterm")) terminal = "xterm";
    scr = DefaultScreen(dpy);
    root = RootWindow(dpy, scr);
    sw = DisplayWidth(dpy, scr);
    sh = DisplayHeight(dpy, scr);
    vis = DefaultVisual(dpy, scr);
    cmap = DefaultColormap(dpy, scr);

    XSetErrorHandler(wm_check);
    XSelectInput(dpy, root, SubstructureRedirectMask | SubstructureNotifyMask | ButtonPressMask | PropertyChangeMask);
    XSync(dpy, False);
    if (other_wm) { fprintf(stderr, "yadwde: another window manager is running\n"); return 1; }
    XSetErrorHandler(xerror);

    for (int i = 0; i < C_COUNT; i++) {
        px[i] = rgb(colname[i]);
        XftColorAllocName(dpy, vis, cmap, colname[i], &xc[i]);
    }
    font = XftFontOpenName(dpy, scr, "DejaVu Sans:size=10");
    bold = XftFontOpenName(dpy, scr, "DejaVu Sans:bold:size=10");
    big = XftFontOpenName(dpy, scr, "DejaVu Sans:bold:size=16");

    wm_protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    wm_state = XInternAtom(dpy, "WM_STATE", False);
    wm_change_state = XInternAtom(dpy, "WM_CHANGE_STATE", False);
    net_wm_name = XInternAtom(dpy, "_NET_WM_NAME", False);
    net_active = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    net_supported = XInternAtom(dpy, "_NET_SUPPORTED", False);
    net_client_list = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
    net_wm_type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    net_type_dock = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
    net_type_desktop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
    utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    Atom sup[] = { net_wm_name, net_active, net_client_list, net_wm_type };
    XChangeProperty(dpy, root, net_supported, XA_ATOM, 32, PropModeReplace, (unsigned char *)sup, 4);

    wallpaper();
    XDefineCursor(dpy, root, XCreateFontCursor(dpy, 68));    /* left_ptr */
    bar = panel(0, 0, sw, BAR_H);
    dock = panel(0, 0, 10, 10);
    menu = panel(0, 0, MENU_W, 10);
    launcher = panel(0, 0, LAUNCH_W, 10);
    load_dock();
    layout_dock();
    XMapWindow(dpy, bar);
    XMapWindow(dpy, dock);
    setup_keys();

    /* windows that were already open */
    Window r, p, *kids; unsigned int n;
    if (XQueryTree(dpy, root, &r, &p, &kids, &n)) {
        for (unsigned int i = 0; i < n; i++) {
            XWindowAttributes wa;
            if (kids[i] == bar || kids[i] == dock || kids[i] == menu || kids[i] == launcher) continue;
            if (XGetWindowAttributes(dpy, kids[i], &wa) && !wa.override_redirect && wa.map_state == IsViewable)
                manage(kids[i]);
        }
        if (kids) XFree(kids);
    }
    draw_bar();
    draw_dock();

    int fd = ConnectionNumber(dpy);
    time_t last_tick = 0;
    for (;;) {
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            Client *c;
            switch (ev.type) {
            case MapRequest:
                if ((c = find(ev.xmaprequest.window))) restore(c);
                else manage(ev.xmaprequest.window);
                break;
            case ConfigureRequest: {
                XConfigureRequestEvent *e = &ev.xconfigurerequest;
                if ((c = find(e->window)) && e->window == c->win) {
                    if (e->value_mask & CWWidth) c->w = e->width;
                    if (e->value_mask & CWHeight) c->h = e->height;
                    if (e->value_mask & CWX) c->x = e->x;
                    if (e->value_mask & CWY) c->y = e->y < BAR_H + TITLE_H ? BAR_H + TITLE_H : e->y;
                    place(c);
                    draw_frame(c);
                } else {
                    XWindowChanges wc = { e->x, e->y, e->width, e->height, e->border_width, e->above, e->detail };
                    XConfigureWindow(dpy, e->window, e->value_mask, &wc);
                }
                break;
            }
            case UnmapNotify:
                if ((c = find(ev.xunmap.window)) && ev.xunmap.window == c->win && !c->min) unmanage(c, 0);
                break;
            case DestroyNotify:
                if ((c = find(ev.xdestroywindow.window)) && ev.xdestroywindow.window == c->win) unmanage(c, 1);
                break;
            case PropertyNotify:
                if ((c = find(ev.xproperty.window)) &&
                    (ev.xproperty.atom == XA_WM_NAME || ev.xproperty.atom == net_wm_name)) {
                    update_title(c);
                    draw_frame(c);
                    if (c == focused) draw_bar();
                }
                break;
            case ClientMessage:
                if ((c = find(ev.xclient.window))) {
                    if (ev.xclient.message_type == net_active) restore(c);
                    else if (ev.xclient.message_type == wm_change_state && ev.xclient.data.l[0] == IconicState) minimize(c);
                }
                break;
            case Expose:
                if (ev.xexpose.count) break;
                if (ev.xexpose.window == bar) draw_bar();
                else if (ev.xexpose.window == dock) draw_dock();
                else if (ev.xexpose.window == menu) draw_menu(-1);
                else if (ev.xexpose.window == launcher) draw_launcher();
                else if ((c = find(ev.xexpose.window))) draw_frame(c);
                break;
            case ButtonPress: button(&ev.xbutton); break;
            case ButtonRelease:
                if (drag) { drag = DRAG_NONE; drag_c = NULL; XUngrabPointer(dpy, CurrentTime); }
                break;
            case MotionNotify: motion(&ev.xmotion); break;
            case KeyPress: key(&ev.xkey); break;
            }
        }
        time_t now = time(NULL);
        if (now / 15 != last_tick / 15) {                  /* clock, battery, newly installed apps */
            last_tick = now;
            draw_bar();
            layout_dock();
            draw_dock();
        }
        XFlush(dpy);
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(fd, &fds);
        struct timeval tv = { 1, 0 };
        select(fd + 1, &fds, NULL, NULL, &tv);
    }
}
