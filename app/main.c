#define _GNU_SOURCE
#include <3ds.h>
#include <citro2d.h>
#include <curl/curl.h>
#include <jansson.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define INDEX_URL "https://raw.githubusercontent.com/zandizoo/3DS-HomeBrew-eShop/main/index.json"
u32 __stacksize__ = 0x40000;

typedef struct { char *data; size_t len; } Buf;
static json_t *apps;
static size_t shown[2048], count;
static char query[64];
static int filter; /* 0 all, 1 3dsx, 2 cia */
static const char *FILTERS[] = {"all", "3dsx", "cia"};
static const char *FIELDS[] = {"all", "title", "description", "author"};
static int field;
static size_t sel, file, page;
static json_t *got; /* repo -> version downloaded with this app */
#define GOT "sdmc:/3ds/hbeshop-downloads.json"
#define ROWS 6
#define WHITE C2D_Color32(255,255,255,255)
#define INK C2D_Color32(241,242,248,255)
#define GREY C2D_Color32(154,160,184,255)
#define BG C2D_Color32(18,20,29,255)
#define CARD C2D_Color32(32,35,50,255)
#define ACCENT C2D_Color32(124,108,240,255)
#define SOFT C2D_Color32(52,57,87,255)
#define TEAL C2D_Color32(45,212,191,255)
#define ORANGE C2D_Color32(255,180,84,255)
#define SHADOW C2D_Color32(0,0,0,110)
static C3D_RenderTarget *top, *bottom;
static C2D_TextBuf tb;

static void rect(float x, float y, float w, float h, u32 c) { C2D_DrawRectSolid(x, y, 0.5f, w, h, c); }
static void rounded(float x, float y, float w, float h, u32 c) {
    float r = 5;
    rect(x + r, y, w - 2 * r, h, c);
    rect(x, y + r, r, h - 2 * r, c);
    rect(x + w - r, y + r, r, h - 2 * r, c);
    for (int i = 0; i < 4; i++)
        C2D_DrawCircleSolid(i & 1 ? x + w - r : x + r, i & 2 ? y + h - r : y + r, 0.5f, r, c);
}
/* opaque shapes only: rounded() overlaps itself, so the shadow is two plain rects */
static void card(float x, float y, float w, float h, u32 c) {
    rect(x + 6, y + h, w - 8, 3, SHADOW);
    rect(x + w, y + 6, 2, h - 6, SHADOW);
    rounded(x, y, w, h, c);
}
static void header(void) {
    C2D_DrawRectangle(0, 0, 0.5f, 400, 34, ACCENT, TEAL, ACCENT, TEAL);
    rect(0, 34, 400, 3, SHADOW);
}
static void text(float x, float y, float size, u32 c, float wrap, const char *s) {
    C2D_Text t;
    C2D_TextParse(&t, tb, s);
    C2D_TextOptimize(&t);
    if (wrap) C2D_DrawText(&t, C2D_WithColor | C2D_WordWrap, x, y, 0.5f, size, size, c, wrap);
    else C2D_DrawText(&t, C2D_WithColor, x, y, 0.5f, size, size, c);
}
static void begin(void) { C3D_FrameBegin(C3D_FRAME_SYNCDRAW); C2D_TextBufClear(tb); }
static void screen(C3D_RenderTarget *t, u32 c) { C2D_TargetClear(t, c); C2D_SceneBegin(t); }
/* full-screen status message */
static void message(const char *title, const char *body) {
    begin();
    screen(top, BG);
    header();
    text(12, 6, 0.7f, WHITE, 0, title);
    text(12, 60, 0.55f, INK, 376, body);
    screen(bottom, BG);
    text(12, 110, 0.55f, GREY, 0, "Press B to cancel / go back");
    C3D_FrameEnd(0);
}

static const char *str(json_t *o, const char *key) {
    const char *s = json_string_value(json_object_get(o, key));
    return s ? s : "";
}
static size_t to_mem(char *p, size_t s, size_t n, void *u) {
    Buf *b = u;
    char *d = realloc(b->data, b->len + s * n + 1);
    if (!d) return 0;
    memcpy(d + b->len, p, s * n);
    b->data = d; b->len += s * n; d[b->len] = 0;
    return s * n;
}
static const char *busy = "Downloading", *note = "";
static char etag[128]; /* version tag GitHub sends for a file */
static int head_only;
static size_t on_header(char *p, size_t s, size_t n, void *u) {
    size_t len = s * n;
    if (len > 5 && !strncasecmp(p, "etag:", 5)) {
        size_t a = 5;
        while (a < len && p[a] == ' ') a++;
        snprintf(etag, sizeof etag, "%.*s", (int)(len - a), p + a);
        etag[strcspn(etag, "\r\n")] = 0;
    }
    return len;
}
static int progress(void *u, curl_off_t total, curl_off_t now, curl_off_t ut, curl_off_t un) {
    if (!aptMainLoop()) return 1;
    hidScanInput();
    if (hidKeysDown() & KEY_B) return 1;
    char m[64];
    snprintf(m, sizeof m, "%lld / %lld KB", (long long)now / 1024, (long long)total / 1024);
    message(busy, total ? m : "Please wait...");
    return 0;
}
static CURLcode fetch(const char *url, curl_write_callback write, void *dest) {
    CURL *c = curl_easy_init();
    if (!c) return CURLE_FAILED_INIT;
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "3ds-homebrew-eshop");
    curl_easy_setopt(c, CURLOPT_CAINFO, "romfs:/cacert.pem");
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 30L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, dest);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, progress);
    etag[0] = 0;
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(c, CURLOPT_NOBODY, (long)head_only);
    CURLcode r = curl_easy_perform(c);
    curl_easy_cleanup(c);
    return r;
}
static size_t to_file(char *p, size_t s, size_t n, void *f) { return fwrite(p, s, n, f) * s; }


static int matches(json_t *a) {
    const char *keys[] = {"name", "description", "author"};
    for (int i = 0; i < 3; i++)
        if ((!field || field == i + 1) && strcasestr(str(a, keys[i]), query)) return 1;
    return 0;
}
static void refilter(void) {
    count = sel = file = page = 0;
    for (size_t i = 0; i < json_array_size(apps) && count < 2048; i++) {
        json_t *a = json_array_get(apps, i), *f;
        size_t j; int ok = filter == 0;
        json_array_foreach(json_object_get(a, "files"), j, f)
            if (!strcmp(str(f, "type"), FILTERS[filter])) ok = 1;
        if (ok && (!query[0] || matches(a))) shown[count++] = i;
    }
}
static const char *status(json_t *a) {
    const char *v = json_string_value(json_object_get(got, str(a, "repo")));
    return !v ? "" : strcmp(v, str(a, "version")) ? "UPDATE" : "Got";
}
static void download(json_t *a, json_t *fl) {
    const char *url = str(fl, "url");
    int cia = !strcmp(str(fl, "type"), "cia");
    const char *dir = cia ? "sdmc:/cias" : "sdmc:/3ds";
    char safe[128], path[192], part[200], m[300];
    snprintf(safe, sizeof safe, "%s", str(fl, "filename"));
    for (char *p = safe; *p; p++) if (strchr("/\\:*?\"<>|", *p)) *p = '_';
    snprintf(path, sizeof path, "%s/%s", dir, safe);
    snprintf(part, sizeof part, "%s.part", path);
    busy = "Downloading";
    message(busy, safe);
    mkdir(dir, 0777);
    CURLcode r = CURLE_WRITE_ERROR;
    FILE *f = strncmp(url, "https://", 8) ? NULL : fopen(part, "wb");
    int bad = 1;
    if (f) {
        r = fetch(url, to_file, f);
        bad = fclose(f);
        if (r == CURLE_OK && !bad) { remove(path); bad = rename(part, path); }
    }
    if (r == CURLE_OK && !bad) {
        json_object_set_new(got, str(a, "repo"), json_string(str(a, "version")));
        json_dump_file(got, GOT, 0);
        snprintf(m, sizeof m, "Saved to %s\n\n%s", path,
                 cia ? "Now install it with FBI." : "Open it from Homebrew Launcher.");
        message("Done", m);
    } else {
        remove(part);
        message("Download failed", curl_easy_strerror(r));
    }
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & (KEY_B | KEY_TOUCH)) break;
        gspWaitForVBlank();
    }
}
static void search(void) {
    SwkbdState kb;
    char out[64] = "";
    swkbdInit(&kb, SWKBD_TYPE_NORMAL, 2, sizeof out - 1);
    swkbdSetHintText(&kb, "Search (leave empty for all)");
    swkbdSetInitialText(&kb, query);
    if (swkbdInputText(&kb, out, sizeof out) == SWKBD_BUTTON_CONFIRM) strcpy(query, out);
}
static void button(float x, float y, float w, const char *label, u32 c) {
    card(x, y, w, 24, c);
    text(x + 6, y + 5, 0.45f, c == TEAL ? BG : WHITE, 0, label);
}
static void draw(void) {
    char s[320];
    json_t *a = count ? json_array_get(apps, shown[sel]) : NULL;
    json_t *files = json_object_get(a, "files");
    begin();
    screen(top, BG);
    header();
    text(12, 6, 0.7f, WHITE, 0, "HomeBrew eShop");
    text(270, 11, 0.4f, WHITE, 0, note);
    card(6, 41, 386, 164, CARD);
    card(6, 210, 386, 24, SOFT);
    if (a) {
        snprintf(s, sizeof s, "%.36s", str(a, "name"));
        text(12, 42, 0.7f, INK, 0, s);
        snprintf(s, sizeof s, "by %.30s  |  %.16s  |  %.12s%s", str(a, "author"), str(a, "version"), str(a, "license"),
                 json_is_true(json_object_get(a, "verified")) ? "" : "  |  unverified");
        text(12, 66, 0.42f, GREY, 0, s);
        text(12, 88, 0.52f, INK, 376, str(a, "description"));
        snprintf(s, sizeof s, "File %u/%u: %.40s (%lld KB)", (unsigned)file + 1, (unsigned)json_array_size(files),
                 str(json_array_get(files, file), "filename"),
                 (long long)json_integer_value(json_object_get(json_array_get(files, file), "size")) / 1024);
        text(12, 214, 0.45f, TEAL, 0, s);
    } else text(12, 60, 0.6f, INK, 376, apps ? "No matches. Try another search." : "Could not load the list. Check Wi-Fi and the console clock, then restart.");
    screen(bottom, BG);
    snprintf(s, sizeof s, "Find: %.9s", query[0] ? query : "...");
    button(2, 2, 116, s, ACCENT);
    snprintf(s, sizeof s, "Type: %s", FILTERS[filter]);
    button(121, 2, 78, s, SOFT);
    snprintf(s, sizeof s, "In: %s", FIELDS[field]);
    button(202, 2, 116, s, SOFT);
    for (size_t i = 0; i < ROWS && page + i < count; i++) {
        json_t *r = json_array_get(apps, shown[page + i]);
        float y = 32 + i * 30;
        card(3, y, 312, 26, page + i == sel ? SOFT : CARD);
        if (page + i == sel) rect(3, y + 5, 4, 16, TEAL);
        snprintf(s, sizeof s, "%.30s", str(r, "name"));
        text(12, y + 5, 0.5f, INK, 0, s);
        text(260, y + 7, 0.4f, ORANGE, 0, status(r));
    }
    button(2, 213, 50, "  <", SOFT);
    button(55, 213, 50, "  >", SOFT);
    button(108, 213, 80, "Next file", SOFT);
    button(191, 213, 125, "Download", TEAL);
    C3D_FrameEnd(0);
}
static void act(u32 k) {
    if (k & KEY_Y) { search(); refilter(); }
    if (k & KEY_X) { filter = (filter + 1) % 3; refilter(); }
    if (k & KEY_SELECT) { field = (field + 1) % 4; refilter(); }
    if (!count) return;
    size_t old = sel;
    if (k & KEY_DOWN) sel = (sel + 1) % count;
    if (k & KEY_UP) sel = (sel + count - 1) % count;
    if (k & KEY_RIGHT) sel = sel + ROWS < count ? sel + ROWS : count - 1;
    if (k & KEY_LEFT) sel = sel > ROWS ? sel - ROWS : 0;
    if (sel != old) file = 0;
    page = sel / ROWS * ROWS;
    json_t *a = json_array_get(apps, shown[sel]), *files = json_object_get(a, "files");
    if (k & KEY_R) file = (file + 1) % json_array_size(files);
    if (k & KEY_A) download(a, json_array_get(files, file));
}
/* turn a tap into the matching button press */
static u32 touch(void) {
    touchPosition t;
    hidTouchRead(&t);
    if (t.py < 30) return t.px < 120 ? KEY_Y : t.px < 200 ? KEY_X : KEY_SELECT;
    if (t.py >= 212) return t.px < 53 ? KEY_LEFT : t.px < 106 ? KEY_RIGHT : t.px < 190 ? KEY_R : KEY_A;
    size_t i = page + (t.py - 32) / 30;
    if (t.py >= 32 && i < count) { sel = i; file = 0; }
    return 0;
}

#define LIST "sdmc:/3ds/hbeshop-index.json"
#define TAG "sdmc:/3ds/hbeshop-index.etag"

static int ask(const char *title, const char *body) {
    message(title, body);
    while (aptMainLoop()) {
        hidScanInput();
        u32 k = hidKeysDown();
        if (k & KEY_A) return 1;
        if (k & KEY_B) return 0;
        gspWaitForVBlank();
    }
    return 0;
}
/* download the list and save it; NULL if that fails */
static json_t *update_list(void) {
    Buf b = {0};
    busy = "Downloading app list";
    head_only = 0;
    message(busy, "Please wait...");
    json_t *root = fetch(INDEX_URL, to_mem, &b) == CURLE_OK && b.data ? json_loads(b.data, 0, NULL) : NULL;
    if (!json_is_array(json_object_get(root, "apps"))) {
        json_decref(root);
        root = NULL;
    } else {
        mkdir("sdmc:/3ds", 0777);
        FILE *f = fopen(LIST ".part", "wb");
        int ok = f && fwrite(b.data, 1, b.len, f) == b.len;
        if (f && fclose(f)) ok = 0;
        if (ok) { remove(LIST); ok = !rename(LIST ".part", LIST); }
        remove(TAG);
        if (ok && (f = fopen(TAG, "w"))) { fputs(etag, f); fclose(f); }
        if (!ok) note = "not saved";
    }
    free(b.data);
    return root;
}
static json_t *load_list(int net) {
    json_t *saved = json_load_file(LIST, 0, NULL);
    if (!json_is_array(json_object_get(saved, "apps"))) {
        json_decref(saved);
        return net ? update_list() : NULL;
    }
    char old[128] = "";
    FILE *f = fopen(TAG, "r");
    if (f) { if (!fgets(old, sizeof old, f)) old[0] = 0; fclose(f); }
    busy = "Checking for updates";
    message(busy, "Please wait...");
    head_only = 1; /* asks only for the version tag, not the file */
    CURLcode r = net ? fetch(INDEX_URL, to_mem, NULL) : CURLE_COULDNT_CONNECT;
    head_only = 0;
    if (r != CURLE_OK) { note = "offline, saved list"; return saved; }
    if (!strcmp(old, etag)) return saved;
    if (!ask("Update available", "There is a newer app list.\n\nA: update now\nB: not now")) return saved;
    json_t *fresh = update_list();
    if (!fresh) { note = "update failed"; return saved; }
    json_decref(saved);
    return fresh;
}

int main(void) {
    gfxInitDefault();
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
    C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
    C2D_Prepare();
    top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    bottom = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    tb = C2D_TextBufNew(4096);
    romfsInit();
    u32 *soc = memalign(0x1000, 0x100000);
    int net = soc && R_SUCCEEDED(socInit(soc, 0x100000));
    sslcInit(0);
    psInit();
    curl_global_init(CURL_GLOBAL_DEFAULT);

    json_t *root = load_list(net);
    apps = json_object_get(root, "apps");
    got = json_load_file(GOT, 0, NULL);
    if (!got) got = json_object();
    refilter();

    while (aptMainLoop()) {
        hidScanInput();
        u32 k = hidKeysDown();
        if (k & KEY_START) break;
        if (k & KEY_TOUCH) k = touch();
        if (apps && k) act(k);
        draw();
    }
    json_decref(root);
    json_decref(got);
    curl_global_cleanup();
    psExit();
    sslcExit();
    if (net) socExit();
    free(soc);
    romfsExit();
    C2D_TextBufDelete(tb);
    C2D_Fini();
    C3D_Fini();
    gfxExit();
    return 0;
}
