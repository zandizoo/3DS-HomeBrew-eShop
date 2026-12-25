#define _GNU_SOURCE
#include <3ds.h>
#include <curl/curl.h>
#include <jansson.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define INDEX_URL "https://raw.githubusercontent.com/zandizoo/3DS-HomeBrew-eShop/main/index.json"
#define ROWS 20
u32 __stacksize__ = 0x40000;

typedef struct { char *data; size_t len; } Buf;
static json_t *apps;
static size_t shown[2048], count;
static char query[64];
static int filter; /* 0 all, 1 3dsx, 2 cia */
static const char *FILTERS[] = {"all", "3dsx", "cia"};

static const char *str(json_t *o, const char *key) {
    const char *s = json_string_value(json_object_get(o, key));
    return s ? s : "";
}
static void present(void) { gfxFlushBuffers(); gfxSwapBuffers(); gspWaitForVBlank(); }

static size_t to_mem(char *p, size_t s, size_t n, void *u) {
    Buf *b = u;
    char *d = realloc(b->data, b->len + s * n + 1);
    if (!d) return 0;
    memcpy(d + b->len, p, s * n);
    b->data = d; b->len += s * n; d[b->len] = 0;
    return s * n;
}
static int progress(void *u, curl_off_t total, curl_off_t now, curl_off_t ut, curl_off_t un) {
    if (!aptMainLoop()) return 1;
    hidScanInput();
    if (hidKeysDown() & KEY_B) return 1;
    printf("\x1b[15;1H%lld / %lld KB (B cancels)   ", (long long)now / 1024, (long long)total / 1024);
    present();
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
    CURLcode r = curl_easy_perform(c);
    curl_easy_cleanup(c);
    return r;
}
static size_t to_file(char *p, size_t s, size_t n, void *f) { return fwrite(p, s, n, f) * s; }

static void refilter(void) {
    count = 0;
    for (size_t i = 0; i < json_array_size(apps) && count < 2048; i++) {
        json_t *a = json_array_get(apps, i), *f;
        size_t j; int ok = filter == 0;
        json_array_foreach(json_object_get(a, "files"), j, f)
            if (!strcmp(str(f, "type"), FILTERS[filter])) ok = 1;
        if (ok && (!query[0] || strcasestr(str(a, "name"), query) ||
                   strcasestr(str(a, "description"), query) || strcasestr(str(a, "author"), query)))
            shown[count++] = i;
    }
}
static void download(json_t *file) {
    const char *url = str(file, "url"), *name = str(file, "filename");
    const char *dir = strcmp(str(file, "type"), "cia") ? "sdmc:/3ds" : "sdmc:/cias";
    char safe[128], path[192], part[200];
    snprintf(safe, sizeof safe, "%s", name);
    for (char *p = safe; *p; p++) if (strchr("/\\:*?\"<>|", *p)) *p = '_';
    snprintf(path, sizeof path, "%s/%s", dir, safe);
    snprintf(part, sizeof part, "%s.part", path);
    consoleClear();
    printf("Downloading %s\n", safe);
    mkdir(dir, 0777);
    FILE *f = strncmp(url, "https://", 8) ? NULL : fopen(part, "wb");
    if (!f) { printf("Could not start download.\n"); }
    else {
        CURLcode r = fetch(url, to_file, f);
        int bad = fclose(f);
        if (r == CURLE_OK && !bad) {
            remove(path);
            bad = rename(part, path);
        }
        if (r != CURLE_OK || bad) {
            remove(part);
            printf("\x1b[17;1HFailed: %s\n", r ? curl_easy_strerror(r) : "SD write error");
        } else printf("\x1b[17;1HSaved to %s\n", path);
    }
    printf("\nPress B to go back.\n");
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_B) break;
        present();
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

int main(void) {
    gfxInitDefault();
    consoleInit(GFX_TOP, NULL);
    romfsInit();
    u32 *soc = memalign(0x1000, 0x100000);
    int net = soc && R_SUCCEEDED(socInit(soc, 0x100000));
    sslcInit(0);
    psInit();
    curl_global_init(CURL_GLOBAL_DEFAULT);

    printf("Loading app list...\n");
    present();
    Buf b = {0};
    CURLcode r = net ? fetch(INDEX_URL, to_mem, &b) : CURLE_COULDNT_CONNECT;
    json_t *root = r == CURLE_OK && b.data ? json_loads(b.data, 0, NULL) : NULL;
    free(b.data);
    apps = json_object_get(root, "apps");
    refilter();

    size_t sel = 0, file = 0;
    int dirty = 1;
    while (aptMainLoop()) {
        hidScanInput();
        u32 k = hidKeysDown();
        if (k & KEY_START) break;
        if (apps && k) {
            dirty = 1;
            if (k & KEY_Y) { search(); refilter(); sel = file = 0; }
            if (k & KEY_X) { filter = (filter + 1) % 3; refilter(); sel = file = 0; }
            if (count) {
                if (k & KEY_DOWN) { sel = (sel + 1) % count; file = 0; }
                if (k & KEY_UP) { sel = (sel + count - 1) % count; file = 0; }
                if (k & KEY_RIGHT) { sel = sel + ROWS < count ? sel + ROWS : count - 1; file = 0; }
                if (k & KEY_LEFT) { sel = sel > ROWS ? sel - ROWS : 0; file = 0; }
                json_t *files = json_object_get(json_array_get(apps, shown[sel]), "files");
                if (k & KEY_R) file = (file + 1) % json_array_size(files);
                if (k & KEY_A) download(json_array_get(files, file));
            }
        }
        if (dirty) {
            consoleClear();
            if (!apps) printf("Could not load list:\n%s\n\nCheck Wi-Fi and the clock.\nSTART exits.\n",
                              r ? curl_easy_strerror(r) : "bad JSON");
            else {
                printf("Y search  X type:%s  '%.20s'\n", FILTERS[filter], query);
                for (size_t i = sel / ROWS * ROWS; i < count && i < sel / ROWS * ROWS + ROWS; i++)
                    printf("%c %.46s\n", i == sel ? '>' : ' ', str(json_array_get(apps, shown[i]), "name"));
                if (count) {
                    json_t *a = json_array_get(apps, shown[sel]);
                    json_t *files = json_object_get(a, "files");
                    printf("\x1b[23;1H%.99s\nby %.40s%s\n", str(a, "description"), str(a, "author"),
                           json_is_true(json_object_get(a, "verified")) ? "" : " (unverified)");
                    printf("\x1b[28;1HFile %u/%u (R): %.32s\nA download  START exit", (unsigned)file + 1,
                           (unsigned)json_array_size(files), str(json_array_get(files, file), "filename"));
                } else printf("\nNo matches.\n");
            }
            dirty = 0;
        }
        present();
    }
    json_decref(root);
    curl_global_cleanup();
    psExit();
    sslcExit();
    if (net) socExit();
    free(soc);
    romfsExit();
    gfxExit();
    return 0;
}
