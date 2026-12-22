// Saving a JSON file (fileio.c) with the power cut at every point of it: afterwards, as after
// a restart, the file is the old one or the new one, never missing or half of one. The
// firmware's source, its file functions replaced by ones that stop working after `power`
// steps; as on the card, rename refuses to replace a file.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <errno.h>
#include <setjmp.h>
#include <sys/stat.h>
#include <unistd.h>

static int power = -1;      // steps left; -1: no cut
static int full;            // the card is full: writes come up short
static jmp_buf cut;
static FILE *open_file;     // (closed after a cut: what was written so far is on the card)

static void step(void)
{
    if (power < 0) return;
    if (power-- == 0) {
        power = -1;
        if (open_file) fclose(open_file);
        open_file = NULL;
        longjmp(cut, 1);
    }
}
static FILE *t_fopen(const char *n, const char *m)
{
    if (m[0] != 'w') return fopen(n, m);
    step();
    return open_file = fopen(n, m);
}
static size_t t_fwrite(const void *b, size_t s, size_t n, FILE *f)
{
    if (full) return fwrite(b, 1, s * n / 2, f) / s;
    if (power == 0) fwrite(b, 1, s * n / 2, f);     // cut half-way through
    step();
    return fwrite(b, s, n, f);
}
static int t_fclose(FILE *f)
{
    if (f == open_file) { step(); open_file = NULL; }
    return fclose(f);
}
static int t_remove(const char *n) { step(); return remove(n); }
static int t_rename(const char *a, const char *b)
{
    struct stat st;
    step();
    if (stat(b, &st) == 0) { errno = EEXIST; return -1; }
    return rename(a, b);
}
#define fopen t_fopen
#define fwrite t_fwrite
#define fclose t_fclose
#define remove t_remove
#define rename t_rename
#include "../../components/util/fileio.c"
#undef fopen
#undef fwrite
#undef fclose
#undef remove
#undef rename

void initBank(char *fileName) { (void)fileName; }
int validateConfig() { return 0; }
void esp_log_write(esp_log_level_t level, const char *tag, const char *format, ...) { (void)level; (void)tag; (void)format; }
size_t heap_caps_get_free_size(uint32_t caps) { (void)caps; return 0; }

static int failed;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok   " : "FAIL ", what);
    if (!ok) failed++;
}

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    fwrite(text, 1, strlen(text), f);
    fclose(f);
}

// 1: old, 2: new, 0: anything else
static int what_is(const char *path)
{
    cJSON *j = readJSONFileAsCJSON(path);
    const cJSON *v = cJSON_GetObjectItem(j, "v");
    const int r = !cJSON_IsString(v) ? 0 : strcmp(v->valuestring, "old") == 0 ? 1 : strcmp(v->valuestring, "new") == 0 ? 2 : 0;
    cJSON_Delete(j);
    return r;
}

int main(void)
{
    char dir[] = "save-test-XXXXXX", path[64], left[80], msg[160];
    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/CONFIG.JSN", dir);
    snprintf(left, sizeof(left), "%s.NEW", path);
    struct stat st;

    volatile int cuts = 0, kept = 0, renewed = 0, bad = 0, litter = 0;
    for (volatile int at = 0; at < 50; at++) {
        put(path, "{\"v\": \"old\", \"more\": 1}");
        power = at;
        if (setjmp(cut) == 0) {
            const int ok = writeJSONFile(path, "{\"v\": \"new\", \"more\": 2}");
            power = -1;
            check(ok && what_is(path) == 2, "no cut: written");
            break;
        }
        cuts++;
        recoverDir(dir);        // the restart
        const int w = what_is(path);
        if (w == 1) kept++;
        else if (w == 2) renewed++;
        else bad++;
        if (stat(left, &st) == 0) litter++;
        remove(left);
    }
    snprintf(msg, sizeof(msg), "power cut at each of %d steps: old kept %d, new %d, lost %d", cuts, kept, renewed, bad);
    check(cuts >= 4 && bad == 0, msg);
    check(litter == 0, "nothing left behind");

    put(path, "{\"v\": \"old\"}");
    full = 1;
    int ok = writeJSONFile(path, "{\"v\": \"new\"}");
    full = 0;
    check(!ok && what_is(path) == 1 && stat(left, &st) != 0, "a full card: refused, the old one kept");

    remove(path);
    check(writeJSONFile(path, "{\"v\": \"new\"}") && what_is(path) == 2, "a file that was not there yet");
    remove(path);
    put(left, "{\"v\": \"ne");
    recoverDir(dir);
    check(stat(path, &st) != 0 && stat(left, &st) != 0, "a cut in a first save: no half file");
    rmdir(dir);
    printf("%d failed\n", failed);
    return failed != 0;
}
