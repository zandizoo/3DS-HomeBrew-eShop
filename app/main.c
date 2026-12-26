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
#include <dirent.h>
#include <unistd.h>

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
static int asking;
/* full-screen status message */
static void message(const char *title, const char *body) {
    begin();
    screen(top, BG);
    header();
    text(12, 6, 0.7f, WHITE, 0, title);
    text(12, 60, 0.55f, INK, 376, body);
    screen(bottom, BG);
    if (asking) {
        rect(10, 180, 145, 40, TEAL); text(50, 191, 0.55f, BG, 0, "A: Yes / OK");
        rect(165, 180, 145, 40, SOFT); text(205, 191, 0.55f, WHITE, 0, "B: No / Back");
    } else text(12, 110, 0.55f, GREY, 0, "Hold B to cancel");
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
static u64 st[21]; static curl_off_t sb[21]; static int samples;
static int progress(void *u, curl_off_t total, curl_off_t now, curl_off_t ut, curl_off_t un) {
    if (!aptMainLoop()) return 1;
    hidScanInput();
    if ((hidKeysDown() | hidKeysHeld()) & KEY_B) return 1;
    u64 t = osGetTime();
    if (samples && t - st[(samples - 1) % 21] < 500) return 0;
    st[samples % 21] = t; sb[samples % 21] = now; samples++;
    int old = samples > 21 ? samples % 21 : 0;
    double speed = t > st[old] ? (now - sb[old]) * 1000.0 / (t - st[old]) : 0;
    char m[160], eta[32] = "calculating...";
    if (speed > 0 && total > 0) {
        int sec = (total - now) / speed + 0.5;
        snprintf(eta, sizeof eta, "%dm %02ds", sec / 60, sec % 60);
    }
    snprintf(m, sizeof m, "%lld / %lld KB\n%.0f KB/s\nTime left: %s", (long long)now / 1024,
             (long long)total / 1024, speed / 1024, eta);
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
    samples = 0;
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
#define PENDING "sdmc:/3ds/hbeshop-pending.txt"
static int ask(const char *title, const char *body) {
    asking = 1;
    message(title, body);
    asking = 0;
    while (aptMainLoop()) {
        hidScanInput();
        u32 k = hidKeysDown();
        touchPosition t;
        hidTouchRead(&t);
        if ((k & KEY_TOUCH) && t.py >= 175) k = t.px < 160 ? KEY_A : KEY_B;
        if (k & KEY_A) return 1;
        if (k & KEY_B) return 0;
        gspWaitForVBlank();
    }
    return 0;
}
static json_t *find_app(const char *repo) {
    size_t i; json_t *a;
    json_array_foreach(apps, i, a) if (!strcmp(str(a, "repo"), repo)) return a;
    return NULL;
}
static int outdated(json_t *rec) {
    json_t *a = find_app(str(rec, "repo"));
    return a && strcmp(str(a, "version"), str(rec, "version"));
}
static const char *status(json_t *a) {
    const char *k, *res = ""; json_t *rec;
    json_object_foreach(got, k, rec)
        if (!strcmp(str(rec, "repo"), str(a, "repo"))) {
            if (outdated(rec)) return "UPDATE";
            res = "Got";
        }
    return res;
}
static void file_path(json_t *fl, char *path, size_t n, const char *prefix) {
    char safe[128];
    snprintf(safe, sizeof safe, "%s%s", prefix, str(fl, "filename"));
    for (char *p = safe; *p; p++) if (strchr("/\\:*?\"<>|", *p)) *p = '_';
    snprintf(path, n, "%s/%s", strcmp(str(fl, "type"), "cia") ? "sdmc:/3ds" : "sdmc:/cias", safe);
}
static void record(const char *path, json_t *a, json_t *fl) {
    json_object_set_new(got, path, json_pack("{s:s,s:s,s:s,s:s}", "repo", str(a, "repo"),
        "name", str(a, "name"), "version", str(a, "version"), "type", str(fl, "type")));
    json_dump_file(got, GOT, 0);
}
/* older versions of this app saved only repo -> version */
static void migrate(void) {
    json_t *old = json_copy(got), *v, *a, *fl;
    const char *repo; size_t j;
    json_object_foreach(old, repo, v) {
        if (!json_is_string(v) || !(a = find_app(repo))) continue;
        json_t *files = json_object_get(a, "files"), *pick = json_array_get(files, 0);
        char path[192];
        json_array_foreach(files, j, fl) {
            file_path(fl, path, sizeof path, "");
            if (!access(path, F_OK)) pick = fl;
        }
        file_path(pick, path, sizeof path, "");
        record(path, a, pick);
        json_object_set_new(json_object_get(got, path), "version", json_incref(v));
        json_object_del(got, repo);
        json_dump_file(got, GOT, 0);
    }
    json_decref(old);
}
/* add files already on the SD card that match the list */
static void adopt(void) {
    size_t i, j; json_t *a, *fl;
    for (int exact = 1; exact >= 0; exact--) /* size matches claim a file first */
        json_array_foreach(apps, i, a)
            json_array_foreach(json_object_get(a, "files"), j, fl) {
                char path[192];
                struct stat st_;
                file_path(fl, path, sizeof path, "");
                if (json_object_get(got, path) || stat(path, &st_)) continue;
                int same = st_.st_size == json_integer_value(json_object_get(fl, "size"));
                if (exact != same) continue;
                if (!same) { /* a shared name like boot.3dsx can't be identified */
                    size_t x, y; json_t *b, *g; int owners = 0;
                    json_array_foreach(apps, x, b)
                        json_array_foreach(json_object_get(b, "files"), y, g)
                            if (!strcasecmp(str(g, "filename"), str(fl, "filename"))) owners++;
                    if (owners != 1) continue;
                }
                record(path, a, fl);
                if (!same) {
                    json_object_set_new(json_object_get(got, path), "version", json_string("unknown"));
                    json_dump_file(got, GOT, 0);
                }
            }
}
/* target is the existing file when updating, so it keeps its name */
static void download(json_t *a, json_t *fl, const char *target) {
    const char *url = str(fl, "url");
    int cia = !strcmp(str(fl, "type"), "cia");
    char path[192], part[200], m[400];
    if (target) snprintf(path, sizeof path, "%s", target);
    else {
        file_path(fl, path, sizeof path, "");
        json_t *other = json_object_get(got, path);
        if (other && strcmp(str(other, "repo"), str(a, "repo"))) {
            char prefix[64];
            snprintf(prefix, sizeof prefix, "%.60s-", str(a, "name"));
            file_path(fl, path, sizeof path, prefix);
        }
    }
    snprintf(part, sizeof part, "%s.part", path);
    busy = "Downloading";
    message(busy, "Starting...");
    mkdir("sdmc:/3ds", 0777);
    if (cia) mkdir("sdmc:/cias", 0777);
    FILE *p = fopen(PENDING, "w");
    if (p) { fputs(part, p); fclose(p); }
    CURLcode r = CURLE_WRITE_ERROR;
    FILE *f = strncmp(url, "https://", 8) ? NULL : fopen(part, "wb");
    int bad = 1;
    if (f) {
        r = fetch(url, to_file, f);
        bad = fclose(f);
        if (r == CURLE_OK && !bad) { remove(path); bad = rename(part, path); }
    }
    remove(part);
    remove(PENDING);
    if (r == CURLE_OK && !bad) {
        record(path, a, fl);
        snprintf(m, sizeof m, "Saved to %s\n\n%s", path, !cia ? "Open it from Homebrew Launcher." :
                 target ? "In FBI, install it over the old one. Do NOT delete the old title first, so your save is kept." :
                 "Now install it with FBI.");
        ask("Done", m);
    } else if (r == CURLE_ABORTED_BY_CALLBACK) ask("Cancelled", "The partial download was deleted.");
    else ask("Download failed", r ? curl_easy_strerror(r) : "SD card write error");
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

#define LIST "sdmc:/3ds/hbeshop-index.json"
#define TAG "sdmc:/3ds/hbeshop-index.etag"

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
    if (!strcmp(old, etag)) { note = ""; return saved; }
    if (!ask("Update available", "There is a newer app list.\n\nA: update now\nB: not now")) return saved;
    json_t *fresh = update_list();
    if (!fresh) { note = "update failed"; return saved; }
    json_decref(saved);
    return fresh;
}

static json_t *root, *picking; /* app whose files are on screen */
static const char *pick_type;
static char pick_path[192];
static int view, pick, dsel, net; /* view 0 browse, 1 downloads */

static int choices(json_t **out) {
    json_t *f; size_t j; int n = 0;
    json_array_foreach(json_object_get(picking, "files"), j, f)
        if (n < 6 && (!pick_type || !strcmp(str(f, "type"), pick_type))) out[n++] = f;
    return n;
}
static int records(const char **keys) {
    const char *k; json_t *v; int n = 0;
    json_object_foreach(got, k, v) if (n < 256 && json_is_object(v)) keys[n++] = k;
    return n;
}
static void open_picker(json_t *a) { picking = a; pick = 0; pick_type = NULL; pick_path[0] = 0; }
static void use_list(json_t *r) {
    if (r) { json_decref(root); root = r; apps = json_object_get(root, "apps"); refilter(); }
}
static void check_updates(void) {
    note = "";
    /* load_list frees its saved copy if it returns a newer one */
    use_list(load_list(net));
    adopt();
    char m[120];
    const char *keys[256];
    int n = records(keys), u = 0;
    for (int i = 0; i < n; i++) u += outdated(json_object_get(got, keys[i]));
    snprintf(m, sizeof m, "%d download(s) have an update.\n%s", u, note);
    ask("Update check", m);
}
static void update_one(const char *path) {
    json_t *rec = json_object_get(got, path), *a = find_app(str(rec, "repo")), *f[6];
    if (!outdated(rec)) { ask("Up to date", "Nothing newer is listed. Use Check to refresh."); return; }
    open_picker(a);
    pick_type = strcmp(str(rec, "type"), "cia") ? "3dsx" : "cia";
    snprintf(pick_path, sizeof pick_path, "%s", path);
    int n = choices(f);
    for (int i = 0; i < n; i++)
        if (n == 1 || !strcmp(str(f[i], "filename"), strrchr(path, '/') + 1)) {
            picking = NULL;
            download(a, f[i], pick_path);
            return;
        }
    if (!n) { picking = NULL; ask("No update file", "The new release has no file of this type."); }
}
static void remove_tree(const char *dir) {
    DIR *d = opendir(dir);
    struct dirent *e;
    char p[512];
    while (d && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (remove(p)) remove_tree(p);
    }
    if (d) closedir(d);
    rmdir(dir);
}
static void delete_one(const char *path) {
    json_t *rec = json_object_get(got, path);
    char m[500], folder[192];
    if (!strcmp(str(rec, "type"), "cia")) {
        if (!ask("Uninstall a CIA", "1. Open FBI\n2. Choose Titles\n3. Select the app\n4. Delete Title And Ticket\n5. Confirm\n\n"
                 "Done that, or never installed it?\nA: delete the .cia file and remove from this list")) return;
        remove(path);
    } else {
        snprintf(m, sizeof m, "Delete this file?\n%s", path);
        if (!ask("Delete", m)) return;
        if (remove(path) && !access(path, F_OK)) { ask("Error", "Could not delete the file."); return; }
        snprintf(folder, sizeof folder, "%s", path);
        char *dot = strrchr(folder, '.'), *slash = strrchr(folder, '/');
        if (dot && slash && dot > slash) *dot = 0;
        DIR *d = slash && slash[1] && slash[1] != '.' ? opendir(folder) : NULL;
        if (d) {
            closedir(d);
            snprintf(m, sizeof m, "Also delete this folder and EVERYTHING in it? It may hold save data.\n\n%s", folder);
            if (ask("Delete save folder?", m)) remove_tree(folder);
        }
    }
    json_object_del(got, path);
    json_dump_file(got, GOT, 0);
    dsel = 0;
}
static void draw_picker(void) {
    json_t *f[6];
    int n = choices(f);
    char s[128];
    text(8, 5, 0.5f, INK, 0, "Choose a file to download");
    for (int i = 0; i < n; i++) {
        float y = 24 + i * 30;
        card(6, y, 306, 26, i == pick ? SOFT : CARD);
        snprintf(s, sizeof s, "%s  %.24s", str(f[i], "type"), str(f[i], "filename"));
        text(12, y + 6, 0.45f, INK, 0, s);
        double kb = json_integer_value(json_object_get(f[i], "size")) / 1024.0;
        snprintf(s, sizeof s, kb < 1024 ? "%.0f KB" : "%.1f MB", kb < 1024 ? kb : kb / 1024);
        text(254, y + 6, 0.45f, TEAL, 0, s);
    }
    button(6, 211, 306, "Cancel (B)", SOFT);
}
static void draw_downloads(void) {
    const char *keys[256];
    int n = records(keys), first = dsel / 6 * 6;
    char s[320];
    screen(top, BG);
    header();
    text(12, 6, 0.7f, WHITE, 0, "My downloads");
    if (n) {
        json_t *rec = json_object_get(got, keys[dsel]), *a = find_app(str(rec, "repo"));
        snprintf(s, sizeof s, "%.36s\n\nInstalled version: %.20s\nLatest version: %.20s\n%s", str(rec, "name"),
                 str(rec, "version"), a ? str(a, "version") : "no longer listed", keys[dsel]);
        text(12, 46, 0.55f, INK, 376, s);
    } else text(12, 60, 0.6f, INK, 376, "Nothing downloaded yet.");
    screen(bottom, BG);
    button(3, 3, 100, "Back (B)", SOFT);
    button(110, 3, 204, "Check for updates (Y)", ACCENT);
    for (int i = first; i < n && i < first + 6; i++) {
        json_t *rec = json_object_get(got, keys[i]);
        float y = 32 + (i - first) * 30;
        card(3, y, 312, 26, i == dsel ? SOFT : CARD);
        snprintf(s, sizeof s, "%.26s (%s)", str(rec, "name"), str(rec, "type"));
        text(10, y + 5, 0.5f, INK, 0, s);
        if (outdated(rec)) text(260, y + 7, 0.4f, ORANGE, 0, "UPDATE");
    }
    button(3, 213, 152, "Update (A)", TEAL);
    button(161, 213, 153, "Delete (X)", SOFT);
}
static void draw(void) {
    char s[320];
    json_t *a = count ? json_array_get(apps, shown[sel]) : NULL;
    begin();
    if (view) { draw_downloads(); C3D_FrameEnd(0); return; }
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
        text(12, 214, 0.45f, TEAL, 0, "Tap an app or press A to choose a file");
    } else text(12, 60, 0.6f, INK, 376, apps ? "No matches. Try another search." : "Could not load the list. Check Wi-Fi and the console clock, then restart.");
    screen(bottom, BG);
    if (picking) { draw_picker(); C3D_FrameEnd(0); return; }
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
    button(108, 213, 208, "My downloads (R)", TEAL);
    C3D_FrameEnd(0);
}
static void act(u32 k) {
    if (picking) {
        json_t *f[6], *a = picking;
        int n = choices(f);
        if (k & KEY_B) picking = NULL;
        else if (n && (k & KEY_DOWN)) pick = (pick + 1) % n;
        else if (n && (k & KEY_UP)) pick = (pick + n - 1) % n;
        else if (n && (k & KEY_A)) { picking = NULL; download(a, f[pick], pick_path[0] ? pick_path : NULL); }
        return;
    }
    if (view) {
        const char *keys[256];
        int n = records(keys);
        if (k & KEY_B) view = 0;
        if (k & KEY_Y) { check_updates(); return; }
        if (!n) return;
        if (k & KEY_DOWN) dsel = (dsel + 1) % n;
        if (k & KEY_UP) dsel = (dsel + n - 1) % n;
        if (k & KEY_A) update_one(keys[dsel]);
        else if (k & KEY_X) delete_one(keys[dsel]);
        return;
    }
    if (k & KEY_R) { view = 1; dsel = 0; return; }
    if (k & KEY_Y) { search(); refilter(); }
    if (k & KEY_X) { filter = (filter + 1) % 3; refilter(); }
    if (k & KEY_SELECT) { field = (field + 1) % 4; refilter(); }
    if (!count) return;
    if (k & KEY_DOWN) sel = (sel + 1) % count;
    if (k & KEY_UP) sel = (sel + count - 1) % count;
    if (k & KEY_RIGHT) sel = sel + ROWS < count ? sel + ROWS : count - 1;
    if (k & KEY_LEFT) sel = sel > ROWS ? sel - ROWS : 0;
    page = sel / ROWS * ROWS;
    if (k & KEY_A) open_picker(json_array_get(apps, shown[sel]));
}
/* turn a tap into the matching button press */
static u32 touch(void) {
    touchPosition t;
    hidTouchRead(&t);
    int row = t.py >= 32 && t.py < 212 ? (t.py - 32) / 30 : -1;
    if (picking) {
        json_t *f[6];
        if (t.py >= 208) return KEY_B;
        int i = t.py >= 24 ? (t.py - 24) / 30 : -1;
        if (i >= 0 && i < choices(f)) { pick = i; return KEY_A; }
        return 0;
    }
    if (view) {
        const char *keys[256];
        int n = records(keys), i = dsel / 6 * 6 + row;
        if (t.py < 30) return t.px < 106 ? KEY_B : KEY_Y;
        if (t.py >= 212) return t.px < 158 ? KEY_A : KEY_X;
        if (row >= 0 && i < n) dsel = i;
        return 0;
    }
    if (t.py < 30) return t.px < 120 ? KEY_Y : t.px < 200 ? KEY_X : KEY_SELECT;
    if (t.py >= 212) return t.px < 53 ? KEY_LEFT : t.px < 106 ? KEY_RIGHT : KEY_R;
    if (row >= 0 && page + row < count) { sel = page + row; return KEY_A; }
    return 0;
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
    net = soc && R_SUCCEEDED(socInit(soc, 0x100000));
    sslcInit(0);
    psInit();
    curl_global_init(CURL_GLOBAL_DEFAULT);

    root = load_list(net);
    apps = json_object_get(root, "apps");
    got = json_load_file(GOT, 0, NULL);
    if (!got) got = json_object();
    migrate();
    adopt();
    FILE *p = fopen(PENDING, "r"); /* clear a download cut off by power loss */
    if (p) {
        char part[200] = "";
        if (fgets(part, sizeof part, p) && strstr(part, ".part")) remove(part);
        fclose(p);
        remove(PENDING);
    }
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
