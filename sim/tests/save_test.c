// Saving a JSON file (fileio.c) with the power cut at every point of it: afterwards, as after
// a restart, the file is the old one or the new one, never missing or half of one. The
// firmware's source, its file functions replaced by ones that stop working after `power`
// steps; as on the card, rename refuses to replace a file, and remove and rename refuse one
// that is open.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <errno.h>
#include <setjmp.h>
#include <sys/stat.h>
#include <unistd.h>
#include <pthread.h>
#include <stdatomic.h>

static int power = -1;      // steps left; -1: no cut
static int full;            // the card is full: writes come up short
static jmp_buf cut;
static int hiccups;         // so many times the card does not take what a close has to write
static int waits;           // vTaskDelay's calls
static atomic_int readers;   // files open for reading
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
    if (m[0] != 'w') {
        FILE *f = fopen(n, m);
        if (f) readers++;
        return f;
    }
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
static int locked;
static int t_fclose(FILE *f)
{
    if (f == open_file) {
        step();
        open_file = NULL;
        if (hiccups > 0) { hiccups--; locked = 1; fclose(f); errno = EIO; return -1; }
    }
    else { usleep(20); readers--; }
    return fclose(f);
}
static int t_remove(const char *n)
{
    step();
    if (readers > 0) { errno = EACCES; return -1; }
    return remove(n);
}
static int t_rename(const char *a, const char *b)
{
    struct stat st;
    step();
    if (readers > 0) { errno = EACCES; return -1; }
    if (stat(b, &st) == 0) { errno = EEXIST; return -1; }
    return rename(a, b);
}
// (as FatFS's: a close that fails leaves the file locked, and fsync says so before it is too late)
static int t_fsync(int fd)
{
    if (hiccups > 0) { hiccups--; errno = EIO; return -1; }
    return 0;
}
#define fopen t_fopen
#define fsync t_fsync
#define fwrite t_fwrite
#define fclose t_fclose
#define remove t_remove
#define rename t_rename
#include "../../components/util/fileio.c"

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buf) { return RES_NOTRDY; }     // (cardTooSmall: not tested here)
#undef fopen
#undef fwrite
#undef fclose
#undef remove
#undef rename
#undef fsync

bool initBank(char *fileName) { (void)fileName; return true; }
int validateConfig()
{ return 0; }
void vTaskDelay(TickType_t t) { (void)t; waits++; }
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

static atomic_int stop, reads, unread;
static void *reader(void *path)
{
    while (!stop) {
        if (what_is(path) == 0) unread++;
        reads++;
        usleep(50);
    }
    return NULL;
}

// one task saves while another reads the same file (the web page asks for the slots)
static void test_reader(char *path)
{
    char msg[120];
    pthread_t t;
    int refused = 0;
    put(path, "{\"v\": \"old\"}");
    pthread_create(&t, NULL, reader, path);
    for (int i = 0; i < 2000; i++) {
        refused += !writeJSONFile(path, i & 1 ? "{\"v\": \"old\"}" : "{\"v\": \"new\"}");
        usleep(50);
    }
    stop = 1;
    pthread_join(t, NULL);
    snprintf(msg, sizeof(msg), "2000 saves while another task read the file %d times: %d refused, %d not read", reads, refused, unread);
    check(reads > 100 && refused == 0 && unread == 0, msg);
    remove(path);
}

// 1: old, 2: new, 0: anything else
static int sound_is(const char *path)
{
    char b[16] = "";
    FILE *f = fopen(path, "rb");
    if (f == NULL) return 0;
    b[fread(b, 1, sizeof(b) - 1, f)] = 0;
    fclose(f);
    return strcmp(b, "old") == 0 ? 1 : strcmp(b, "new") == 0 ? 2 : 0;
}

// a sound replaced (an upload, a Freesound download) with the power cut at every step
static void test_replace(const char *base, const char *sub, const char *ext)
{
    char dir[64], file[80], part[80], done[80], msg[160];
    struct stat st;
    snprintf(dir, sizeof(dir), "%s%s", base, sub);
    mkdir(dir, 0777);
    snprintf(file, sizeof(file), "%s/123%s", dir, ext);
    snprintf(part, sizeof(part), "%s/123.UPL", dir);
    snprintf(done, sizeof(done), "%s/123.UPN", dir);
    volatile int cuts = 0, kept = 0, renewed = 0, bad = 0;
    for (volatile int at = 0; at < 20; at++) {
        remove(file);
        put(file, "old");
        put(part, "new");
        power = at;
        if (setjmp(cut) == 0) {
            const int ok = putFileInPlace(part, file);
            power = -1;
            check(ok && sound_is(file) == 2, "no cut: replaced");
            break;
        }
        cuts++;
        recoverDir(dir);
        const int w = sound_is(file);
        if (w == 1) kept++;
        else if (w == 2) renewed++;
        if (w == 0 || stat(part, &st) == 0 || stat(done, &st) == 0) bad++;
    }
    snprintf(msg, sizeof(msg), "%s: power cut at each of %d steps: old kept %d, new %d, lost %d", sub, cuts, kept, renewed, bad);
    check(cuts >= 3 && kept && renewed && bad == 0, msg);
    remove(file);
    put(file, "old");
    put(part, "new");
    readers = 1;                        // a voice has it open: not even the part can be renamed here
    int ok = putFileInPlace(part, file);
    readers = 0;
    check(!ok && sound_is(file) == 1, "one that is open: refused, the old one kept");
    remove(part);
    remove(file);
    put(part, "new");
    check(putFileInPlace(part, file) && sound_is(file) == 2 && stat(part, &st) != 0, "one that was not there yet");
    remove(file);
    rmdir(dir);
}

static void test_tags(void)
{
    static const char *const in[] = {"{\"tags\":[\"a\",\"bc\"]}", "{\"tags\":[\"a\",7,null,{},\"bc\"]}", "{\"tags\":[7]}",
                                     "{\"tags\":[]}", "{}", "{\"tags\":\"a\"}", "{\"tags\":[\"\",\"b\"]}"};
    static const char *const out[] = {"a, bc", "a, bc", "### no tags ###", "### no tags ###", "### no tags ###", "### no tags ###", "b"};
    int bad = 0;
    for (int i = 0; i < 7; i++) {
        cJSON *j = cJSON_Parse(in[i]);
        parseJSONAudioTags(j);
        const cJSON *t = cJSON_GetObjectItem(j, "tags_s");
        if (!cJSON_IsString(t) || strcmp(t->valuestring, out[i]) != 0) { bad++; printf("  %s: %s\n", in[i], t ? t->valuestring : "-"); }
        cJSON_Delete(j);
    }
    check(bad == 0, "tags, also ones that are not text");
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
        pthread_mutex_init(&json_lock, NULL);       // (as after a restart)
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
    put(path, "{\"v\": \"old\"}");
    hiccups = 3;
    ok = writeJSONFile(path, "{\"v\": \"new\"}");
    check(ok && !locked && waits == 3 && what_is(path) == 2, "the card fails three times at the end of a save: it waits, all is written");
    hiccups = 100;
    ok = writeJSONFile(path, "{\"v\": \"old\"}");
    hiccups = 0;
    check(!ok && what_is(path) == 2, "a card that goes on failing: refused, the old one kept");
    // the last rename had failed: the .NEW is all there is
    remove(path);
    put(left, "{\"v\": \"old\"}");
    full = 1;
    ok = writeJSONFile(path, "{\"v\": \"new\"}");
    full = 0;
    check(!ok && what_is(path) == 1, "the only copy is a .NEW and the card is full: it is not lost");
    remove(path);
    test_reader(path);
    test_replace(dir, "/usr", ".RAW");
    test_replace(dir, "/pool", ".mp3");
    test_tags();
    rmdir(dir);
    printf("%d failed\n", failed);
    return failed != 0;
}
