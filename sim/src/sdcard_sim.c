/*
 * Simulator: the SD card is a FAT disk image file, used through ESP-IDF's FatFS (compiled
 * for the host), so file names, long-name and case handling behave as on the module.
 *
 * The firmware reaches the card two ways, as on the module:
 *  - FatFS directly: f_open("/pool/123.mp3", ...)
 *  - stdio/POSIX under the VFS mount point: fopen("/sdcard/CONFIG.JSN", ...)
 * The second is redirected here with the linker's --wrap option: fopen, stat, mkdir,
 * remove, unlink, rename, opendir, readdir and closedir check for "/sdcard" and use FatFS
 * (fopencookie() turns a FatFS file into a real FILE*); other paths go to the host.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <dirent.h>
#include <sys/stat.h>
#include "ff.h"
#include "diskio.h"
#include "esp_log.h"
#include "sdcard_sim.h"
#include "card_retry.h"

static const char *TAG = "SIM-SD";
static int img_fd = -1;
static uint64_t img_sectors;
static FATFS fatfs;
static int mounted;

#define SECTOR 512
#define MOUNT_POINT "/sdcard"

/* ------------------------------------------------------------------ FatFS disk I/O */

DSTATUS disk_status(BYTE pdrv) { return (pdrv == 0 && img_fd >= 0) ? 0 : STA_NOINIT; }
DSTATUS disk_initialize(BYTE pdrv) { return disk_status(pdrv); }

/* SIM_SD_SLOW=READ,WRITE,EVERY,STALL: a card as slow as a real one, in us for 8 KB read and written; every
 * EVERYth write of 4 KB or more takes STALL us instead (a card stops to tidy up now and then) */
static unsigned slow[4];

static void card_takes(int write, UINT count)
{
    static unsigned writes;
    if (!slow[0]) return;
    unsigned us = slow[write] * count / 16;
    if (write && count >= 8 && slow[2] && ++writes % slow[2] == 0) us = slow[3];
    usleep(us);
}

/* as on the module: a card that stops (th: cardstop=N) is started again under the file system */
typedef struct { void *in; const void *out; LBA_t sector; UINT count; } sectors_t;

static int card_access(void *arg)
{
    const sectors_t *s = arg;
    const size_t len = (size_t)s->count * SECTOR;
    const off_t at = (off_t)s->sector * SECTOR;
    card_takes(!s->in, s->count);
    return (s->in ? pread(img_fd, s->in, len, at) : pwrite(img_fd, s->out, len, at)) == (ssize_t)len ? 0 : -1;
}

static bool card_fault(int err) { (void)err; return false; }     /* (an error of the image file is one) */
static bool card_answers(void) { return true; }
static card_start_t card_start(card_level_t level, bool ask) { (void)ask; if (level) usleep(60000); return CARD_STARTED; }
static void card_wait(uint32_t ms) { usleep(ms * 1000); }
static uint32_t card_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
static const card_ops_t card_ops = { card_access, card_fault, card_answers, card_start, card_ms, card_wait };

DRESULT disk_read(BYTE pdrv, BYTE *buf, LBA_t sector, UINT count)
{
    if (pdrv != 0 || img_fd < 0) return RES_NOTRDY;
    sectors_t s = { .in = buf, .sector = sector, .count = count };
    return cardAccess(&card_ops, &s) == 0 ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buf, LBA_t sector, UINT count)
{
    if (pdrv != 0 || img_fd < 0) return RES_NOTRDY;
    sectors_t s = { .out = buf, .sector = sector, .count = count };
    return cardAccess(&card_ops, &s) == 0 ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buf)
{
    if (pdrv != 0 || img_fd < 0) return RES_NOTRDY;
    switch (cmd) {
    case CTRL_SYNC: fsync(img_fd); return RES_OK;
    case GET_SECTOR_COUNT: *(LBA_t *)buf = (LBA_t)img_sectors; return RES_OK;
    case GET_SECTOR_SIZE: *(WORD *)buf = SECTOR; return RES_OK;
    case GET_BLOCK_SIZE: *(DWORD *)buf = 1; return RES_OK;
    default: return RES_PARERR;
    }
}

DWORD get_fattime(void)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    return ((DWORD)(tm.tm_year - 80) << 25) | ((DWORD)(tm.tm_mon + 1) << 21) | ((DWORD)tm.tm_mday << 16) |
           ((DWORD)tm.tm_hour << 11) | ((DWORD)tm.tm_min << 5) | ((DWORD)tm.tm_sec >> 1);
}

#if FF_MULTI_PARTITION
/* as in ESP-IDF: logical drive n is physical drive n, partition found automatically */
PARTITION VolToPart[FF_VOLUMES] = { { 0, 0 }, { 1, 0 } };
#endif

/* FatFS OS layer (the firmware's FatFS is built re-entrant, with LFN buffers on the heap) */
static pthread_mutex_t ff_mutexes[FF_VOLUMES + 1];
int ff_mutex_create(int vol) { return pthread_mutex_init(&ff_mutexes[vol], NULL) == 0; }
void ff_mutex_delete(int vol) { pthread_mutex_destroy(&ff_mutexes[vol]); }
int ff_mutex_take(int vol) { return pthread_mutex_lock(&ff_mutexes[vol]) == 0; }
void ff_mutex_give(int vol) { pthread_mutex_unlock(&ff_mutexes[vol]); }
void *ff_memalloc(UINT size) { return malloc(size); }
void ff_memfree(void *p) { free(p); }

/* ------------------------------------------------------------------ image handling */

int sim_sd_open(const char *image_path, unsigned new_size_mb)
{
    if (getenv("SIM_SD_SLOW")) sscanf(getenv("SIM_SD_SLOW"), "%u,%u,%u,%u", &slow[0], &slow[1], &slow[2], &slow[3]);
    int created = 0;
    img_fd = open(image_path, O_RDWR);
    if (img_fd < 0 && errno == ENOENT) {
        img_fd = open(image_path, O_RDWR | O_CREAT | O_EXCL, 0644);
        if (img_fd < 0 || ftruncate(img_fd, (off_t)new_size_mb * 1024 * 1024) != 0) {
            fprintf(stderr, "cannot create SD image %s: %s\n", image_path, strerror(errno));
            return -1;
        }
        created = 1;
    }
    if (img_fd < 0) {
        fprintf(stderr, "cannot open SD image %s: %s\n", image_path, strerror(errno));
        return -1;
    }
    img_sectors = (uint64_t)lseek(img_fd, 0, SEEK_END) / SECTOR;

    if (created) {
        ESP_LOGI(TAG, "Formatting new %u MB SD image %s", new_size_mb, image_path);
        static BYTE work[FF_MAX_SS * 8];
        MKFS_PARM opt = { .fmt = FM_FAT32 | FM_SFD, .au_size = 8192 };
        FRESULT fr = f_mkfs("", &opt, work, sizeof(work));
        if (fr != FR_OK) {
            /* too small for FAT32 */
            opt.fmt = FM_ANY | FM_SFD;
            opt.au_size = 0;
            fr = f_mkfs("", &opt, work, sizeof(work));
        }
        if (fr != FR_OK) {
            fprintf(stderr, "formatting the SD image failed (%d)\n", fr);
            return -1;
        }
    }
    FRESULT fr = f_mount(&fatfs, "", 1);
    if (fr != FR_OK) {
        fprintf(stderr, "SD image %s has no FAT file system (%d); delete it to start with a fresh one\n",
                image_path, fr);
        return -1;
    }
    mounted = 1;
    ESP_LOGI(TAG, "Mounted SD image %s (%llu MB)", image_path,
             (unsigned long long)(img_sectors * SECTOR / (1024 * 1024)));
    return 0;
}

int sim_sd_is_mounted(void) { return mounted; }

/* copies a host file or directory tree into the image (dst is a FatFS path like "/usr") */
static int import_path(const char *src, const char *dst)
{
    struct stat st;
    if (lstat(src, &st) != 0) {
        fprintf(stderr, "import: %s: %s\n", src, strerror(errno));
        return -1;
    }
    if (S_ISDIR(st.st_mode)) {
        if (dst[0] && strcmp(dst, "/") != 0) {
            FRESULT fr = f_mkdir(dst);
            if (fr != FR_OK && fr != FR_EXIST) {
                fprintf(stderr, "import: mkdir %s failed (%d)\n", dst, fr);
                return -1;
            }
        }
        DIR *d = opendir(src);   /* host directory: not under /sdcard, so not redirected */
        if (!d) return -1;
        struct dirent *e;
        int rc = 0;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.') continue;
            char s[4096], t[1024];
            snprintf(s, sizeof(s), "%s/%s", src, e->d_name);
            snprintf(t, sizeof(t), "%s/%s", strcmp(dst, "/") == 0 ? "" : dst, e->d_name);
            rc |= import_path(s, t);
        }
        closedir(d);
        return rc;
    }
    if (!S_ISREG(st.st_mode)) return 0;
    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    FIL f;
    FRESULT fr = f_open(&f, dst, FA_CREATE_ALWAYS | FA_WRITE);
    if (fr != FR_OK) {
        fprintf(stderr, "import: cannot create %s (%d)\n", dst, fr);
        close(in);
        return -1;
    }
    char buf[16384];
    ssize_t n;
    UINT bw;
    int rc = 0;
    while ((n = read(in, buf, sizeof(buf))) > 0) {
        if (f_write(&f, buf, (UINT)n, &bw) != FR_OK || bw != (UINT)n) { rc = -1; break; }
    }
    f_close(&f);
    close(in);
    printf("imported %s -> %s (%lld bytes)\n", src, dst, (long long)st.st_size);
    return rc;
}

int sim_sd_import(const char *host_dir)
{
    return import_path(host_dir, "/");
}

static int export_path(const char *src, const char *dst)
{
    FILINFO fno;
    FF_DIR dir;
    if (f_opendir(&dir, src[0] ? src : "/") == FR_OK) {
        mkdir(dst, 0755);
        int rc = 0;
        while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0]) {
            char s[1024], t[4096];
            snprintf(s, sizeof(s), "%s/%s", src, fno.fname);
            snprintf(t, sizeof(t), "%s/%s", dst, fno.fname);
            rc |= export_path(s, t);
        }
        f_closedir(&dir);
        return rc;
    }
    FIL f;
    if (f_open(&f, src, FA_READ) != FR_OK) return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) { f_close(&f); return -1; }
    char buf[16384];
    UINT br;
    while (f_read(&f, buf, sizeof(buf), &br) == FR_OK && br > 0) {
        if (write(out, buf, br) != (ssize_t)br) break;
    }
    close(out);
    f_close(&f);
    return 0;
}

int sim_sd_export(const char *host_dir)
{
    return export_path("", host_dir);
}

/* ------------------------------------------------------------------ /sdcard redirection */

/* returns the FatFS path for an /sdcard path, or NULL if the path is not on the card */
static const char *card_path(const char *path)
{
    size_t n = strlen(MOUNT_POINT);
    if (path == NULL || strncmp(path, MOUNT_POINT, n) != 0) return NULL;
    if (path[n] == '\0') return "/";
    if (path[n] != '/') return NULL;
    return path + n;
}

static int fresult_errno(FRESULT fr)
{
    switch (fr) {
    case FR_OK: return 0;
    case FR_NO_FILE: case FR_NO_PATH: case FR_INVALID_NAME: return ENOENT;
    case FR_DENIED: case FR_WRITE_PROTECTED: return EACCES;
    case FR_EXIST: return EEXIST;
    case FR_TOO_MANY_OPEN_FILES: return ENFILE;
    case FR_NOT_ENOUGH_CORE: return ENOMEM;
    case FR_LOCKED: return EBUSY;
    default: return EIO;
    }
}

static ssize_t ck_read(void *c, char *buf, size_t size)
{
    UINT br = 0;
    FRESULT fr = f_read((FIL *)c, buf, (UINT)size, &br);
    if (fr != FR_OK) { errno = fresult_errno(fr); return -1; }
    return br;
}

static ssize_t ck_write(void *c, const char *buf, size_t size)
{
    UINT bw = 0;
    FRESULT fr = f_write((FIL *)c, buf, (UINT)size, &bw);
    if (fr != FR_OK) { errno = fresult_errno(fr); return -1; }
    return bw;   /* short write = card full */
}

static int ck_seek(void *c, off64_t *offset, int whence)
{
    FIL *f = c;
    int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? (int64_t)f_tell(f) : (int64_t)f_size(f);
    int64_t pos = base + *offset;
    if (pos < 0) { errno = EINVAL; return -1; }
    FRESULT fr = f_lseek(f, (FSIZE_t)pos);
    if (fr != FR_OK) { errno = fresult_errno(fr); return -1; }
    *offset = pos;
    return 0;
}

static int ck_close(void *c)
{
    FRESULT fr = f_close((FIL *)c);
    free(c);
    if (fr != FR_OK) { errno = fresult_errno(fr); return -1; }
    return 0;
}

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode)
{
    const char *p = card_path(path);
    if (!p) return __real_fopen(path, mode);
    BYTE m;
    int plus = strchr(mode, '+') != NULL;
    switch (mode[0]) {
    case 'r': m = FA_READ | (plus ? FA_WRITE : 0); break;
    case 'w': m = FA_CREATE_ALWAYS | FA_WRITE | (plus ? FA_READ : 0); break;
    case 'a': m = FA_OPEN_APPEND | FA_WRITE | (plus ? FA_READ : 0); break;
    default: errno = EINVAL; return NULL;
    }
    if (strchr(mode, 'x')) m = (m & ~FA_CREATE_ALWAYS) | FA_CREATE_NEW;
    FIL *f = calloc(1, sizeof(FIL));
    if (!f) { errno = ENOMEM; return NULL; }
    FRESULT fr = f_open(f, p, m);
    if (fr != FR_OK) {
        free(f);
        errno = fresult_errno(fr);
        return NULL;
    }
    cookie_io_functions_t io = { ck_read, ck_write, ck_seek, ck_close };
    FILE *fp = fopencookie(f, mode, io);
    if (!fp) { f_close(f); free(f); }
    return fp;
}

int __real_stat(const char *path, struct stat *st);
int __wrap_stat(const char *path, struct stat *st)
{
    const char *p = card_path(path);
    if (!p) return __real_stat(path, st);
    memset(st, 0, sizeof(*st));
    if (strcmp(p, "/") == 0) {
        st->st_mode = S_IFDIR | 0777;
        return 0;
    }
    FILINFO fno;
    FRESULT fr = f_stat(p, &fno);
    if (fr != FR_OK) { errno = fresult_errno(fr); return -1; }
    st->st_mode = (fno.fattrib & AM_DIR) ? (S_IFDIR | 0777) : (S_IFREG | 0666);
    st->st_size = (off_t)fno.fsize;
    st->st_nlink = 1;
    st->st_blksize = SECTOR;
    struct tm tm = {
        .tm_year = ((fno.fdate >> 9) & 0x7f) + 80, .tm_mon = ((fno.fdate >> 5) & 15) - 1,
        .tm_mday = fno.fdate & 31, .tm_hour = (fno.ftime >> 11) & 31,
        .tm_min = (fno.ftime >> 5) & 63, .tm_sec = (fno.ftime & 31) * 2, .tm_isdst = -1,
    };
    st->st_mtime = st->st_atime = st->st_ctime = mktime(&tm);
    return 0;
}

int __real_mkdir(const char *path, mode_t mode);
int __wrap_mkdir(const char *path, mode_t mode)
{
    const char *p = card_path(path);
    if (!p) return __real_mkdir(path, mode);
    FRESULT fr = f_mkdir(p);
    if (fr != FR_OK) { errno = fresult_errno(fr); return -1; }
    return 0;
}

static int card_unlink(const char *p)
{
    FRESULT fr = f_unlink(p);
    if (fr != FR_OK) { errno = fresult_errno(fr); return -1; }
    return 0;
}

int __real_remove(const char *path);
int __wrap_remove(const char *path)
{
    const char *p = card_path(path);
    return p ? card_unlink(p) : __real_remove(path);
}

int __real_unlink(const char *path);
int __wrap_unlink(const char *path)
{
    const char *p = card_path(path);
    return p ? card_unlink(p) : __real_unlink(path);
}

int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to)
{
    const char *pf = card_path(from), *pt = card_path(to);
    if (!pf && !pt) return __real_rename(from, to);
    if (!pf || !pt) { errno = EXDEV; return -1; }
    FRESULT fr = f_rename(pf, pt);
    if (fr != FR_OK) { errno = fresult_errno(fr); return -1; }
    return 0;
}

/* directory handles on the card; told apart from host DIR* by keeping a list of them */
struct card_dir {
    struct card_dir *next;
    FF_DIR dir;
    struct dirent de;
};
static struct card_dir *card_dirs;
static pthread_mutex_t card_dirs_m = PTHREAD_MUTEX_INITIALIZER;

static struct card_dir *find_card_dir(void *d)
{
    pthread_mutex_lock(&card_dirs_m);
    struct card_dir *c = card_dirs;
    while (c && (void *)c != d) c = c->next;
    pthread_mutex_unlock(&card_dirs_m);
    return c;
}

DIR *__real_opendir(const char *path);
DIR *__wrap_opendir(const char *path)
{
    const char *p = card_path(path);
    if (!p) return __real_opendir(path);
    struct card_dir *c = calloc(1, sizeof(*c));
    if (!c) { errno = ENOMEM; return NULL; }
    FRESULT fr = f_opendir(&c->dir, p);
    if (fr != FR_OK) {
        free(c);
        errno = fresult_errno(fr);
        return NULL;
    }
    pthread_mutex_lock(&card_dirs_m);
    c->next = card_dirs;
    card_dirs = c;
    pthread_mutex_unlock(&card_dirs_m);
    return (DIR *)c;
}

struct dirent *__real_readdir(DIR *d);
struct dirent *__wrap_readdir(DIR *d)
{
    struct card_dir *c = find_card_dir(d);
    if (!c) return __real_readdir(d);
    FILINFO fno;
    if (f_readdir(&c->dir, &fno) != FR_OK || fno.fname[0] == '\0') return NULL;
    memset(&c->de, 0, sizeof(c->de));
    c->de.d_ino = 1;
    c->de.d_type = (fno.fattrib & AM_DIR) ? DT_DIR : DT_REG;
    snprintf(c->de.d_name, sizeof(c->de.d_name), "%s", fno.fname);
    return &c->de;
}

int __real_closedir(DIR *d);
int __wrap_closedir(DIR *d)
{
    struct card_dir *c = find_card_dir(d);
    if (!c) return __real_closedir(d);
    pthread_mutex_lock(&card_dirs_m);
    struct card_dir **pp = &card_dirs;
    while (*pp != c) pp = &(*pp)->next;
    *pp = c->next;
    pthread_mutex_unlock(&card_dirs_m);
    f_closedir(&c->dir);
    free(c);
    return 0;
}
