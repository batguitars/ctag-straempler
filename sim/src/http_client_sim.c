/*
 * Simulator: ESP-IDF's HTTP client (esp_http_client.h) for components/freesound, run by the
 * curl command line tool. The URL goes to curl on its standard input (-K -), not on its
 * command line, so the freesound API key in it does not show in the process list; URLs are
 * never logged with their query for the same reason.
 *
 * As in ESP-IDF: esp_http_client_open() connects and sends the request (here it also reads
 * the response headers, so a connection failure shows there, as on the module);
 * esp_http_client_fetch_headers() returns the Content-Length, or -1 without one (chunked);
 * esp_http_client_read() returns the body (curl removes the chunked encoding), 0 at its end.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>
#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"

extern char **environ;
static const char *TAG = "HTTP-SIM";

const char *sim_freesound_url = NULL;

esp_err_t esp_crt_bundle_attach(void *conf) { (void)conf; return ESP_OK; }

struct sim_http_client {
    char *url;
    int timeout_ms;
    pid_t pid;
    int fd;                    /* curl's standard output: response headers, then the body */
    char buf[4096];
    int buf_pos, buf_len;
    int status;
    int64_t content_length;    /* -1: not announced */
    int64_t body_read;
    int eof, exit_ok;
};

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config)
{
    signal(SIGPIPE, SIG_IGN);    /* curl may end before reading all of its input */
    struct sim_http_client *c = calloc(1, sizeof(*c));
    if (c == NULL || config->url == NULL) { free(c); return NULL; }
    c->url = strdup(config->url);
    c->timeout_ms = config->timeout_ms > 0 ? config->timeout_ms : 5000;
    c->pid = -1;
    c->fd = -1;
    c->content_length = -1;
    return c;
}

/* the URL to fetch: with --freesound, freesound.org's hosts are replaced */
static char *target_url(const char *url)
{
    static const char *const hosts[] = { "https://freesound.org", "https://cdn.freesound.org" };
    if (sim_freesound_url) {
        for (int i = 0; i < 2; i++) {
            size_t n = strlen(hosts[i]);
            if (strncmp(url, hosts[i], n) == 0 && (url[n] == '/' || url[n] == '\0')) {
                char *u = malloc(strlen(sim_freesound_url) + strlen(url + n) + 1);
                if (u) sprintf(u, "%s%s", sim_freesound_url, url + n);
                return u;
            }
        }
    }
    return strdup(url);
}

/* "scheme://host/path" of a URL, without its query (it may hold the API key) */
static void url_for_log(const char *url, char *out, size_t out_sz)
{
    size_t n = strcspn(url, "?");
    snprintf(out, out_sz, "%.*s%s", (int)n, url, url[n] ? "?..." : "");
}

static int fill(struct sim_http_client *c)
{
    if (c->eof) return 0;
    ssize_t n;
    do n = read(c->fd, c->buf, sizeof(c->buf)); while (n < 0 && errno == EINTR);
    if (n <= 0) {
        c->eof = 1;
        int st;
        if (c->pid > 0 && waitpid(c->pid, &st, 0) == c->pid) {
            c->exit_ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
            c->pid = -1;
        }
        return 0;
    }
    c->buf_pos = 0;
    c->buf_len = (int)n;
    return (int)n;
}

/* one header line, without CR LF; 0 at the end of the stream */
static int read_line(struct sim_http_client *c, char *line, int cap)
{
    int n = 0;
    for (;;) {
        if (c->buf_pos == c->buf_len && fill(c) == 0) return n > 0;
        char ch = c->buf[c->buf_pos++];
        if (ch == '\n') break;
        if (ch != '\r' && n < cap - 1) line[n++] = ch;
    }
    line[n] = '\0';
    return 1;
}

esp_err_t esp_http_client_open(esp_http_client_handle_t c, int write_len)
{
    (void)write_len;
    char *url = target_url(c->url), shown[160];
    if (url == NULL) return ESP_ERR_NO_MEM;
    url_for_log(url, shown, sizeof(shown));

    int in[2], out[2];
    if (pipe(in) != 0) { free(url); return ESP_FAIL; }
    if (pipe(out) != 0) { close(in[0]); close(in[1]); free(url); return ESP_FAIL; }
    char connect_s[16];
    snprintf(connect_s, sizeof(connect_s), "%d", (c->timeout_ms + 999) / 1000);
    /* -i: response headers first; -L: follow redirects (each response's headers are shown);
     * --speed-*: give up when no data arrives for the timeout, as the module does */
    char *argv[] = { "curl", "-sS", "-i", "-L", "--connect-timeout", connect_s,
                     "--speed-limit", "1", "--speed-time", connect_s, "-K", "-", NULL };
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, in[0], 0);
    posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_addclose(&fa, in[1]);
    posix_spawn_file_actions_addclose(&fa, out[0]);
    int e = posix_spawnp(&c->pid, "curl", &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(in[0]);
    close(out[1]);
    if (e != 0) {
        ESP_LOGE(TAG, "Cannot run curl: %s", strerror(e));
        close(in[1]); close(out[0]); free(url);
        c->pid = -1;
        return ESP_ERR_HTTP_CONNECT;
    }
    /* curl's config syntax: a quoted string with \" and \\ escaped */
    FILE *cfg = fdopen(in[1], "w");
    fputs("url = \"", cfg);
    for (const char *p = url; *p; p++) {
        if (*p == '"' || *p == '\\') fputc('\\', cfg);
        fputc(*p, cfg);
    }
    fputs("\"\n", cfg);
    fclose(cfg);
    free(url);
    c->fd = out[0];

    /* the response headers; with redirects or "100 Continue", the last block counts */
    char line[1024];
    for (;;) {
        if (!read_line(c, line, sizeof(line)) || strncmp(line, "HTTP/", 5) != 0) {
            ESP_LOGE(TAG, "GET %s: no response", shown);
            return ESP_ERR_HTTP_CONNECT;
        }
        c->status = atoi(strchr(line, ' ') ? strchr(line, ' ') + 1 : "0");
        c->content_length = -1;
        int has_location = 0;
        while (read_line(c, line, sizeof(line)) && line[0] != '\0') {
            if (strncasecmp(line, "Content-Length:", 15) == 0) c->content_length = atoll(line + 15);
            if (strncasecmp(line, "Location:", 9) == 0) has_location = 1;
        }
        if (c->status >= 100 && c->status < 200) continue;
        if (c->status >= 300 && c->status < 400 && has_location) continue;
        break;
    }
    ESP_LOGI(TAG, "GET %s: HTTP %d, length %lld", shown, c->status, (long long)c->content_length);
    return ESP_OK;
}

int64_t esp_http_client_fetch_headers(esp_http_client_handle_t c) { return c->content_length; }

int esp_http_client_get_status_code(esp_http_client_handle_t c) { return c->status; }

int esp_http_client_read(esp_http_client_handle_t c, char *buffer, int len)
{
    if (c->fd < 0) return -1;
    if (c->content_length >= 0 && c->body_read >= c->content_length) return 0;
    if (c->buf_pos == c->buf_len && fill(c) == 0) return 0;
    int n = c->buf_len - c->buf_pos;
    if (n > len) n = len;
    if (c->content_length >= 0 && n > c->content_length - c->body_read)
        n = (int)(c->content_length - c->body_read);
    memcpy(buffer, c->buf + c->buf_pos, n);
    c->buf_pos += n;
    c->body_read += n;
    return n;
}

bool esp_http_client_is_complete_data_received(esp_http_client_handle_t c)
{
    if (c->content_length >= 0) return c->body_read >= c->content_length;
    return c->eof && c->exit_ok;
}

esp_err_t esp_http_client_close(esp_http_client_handle_t c)
{
    if (c->fd >= 0) { close(c->fd); c->fd = -1; }
    if (c->pid > 0) {
        kill(c->pid, SIGTERM);
        waitpid(c->pid, NULL, 0);
        c->pid = -1;
    }
    return ESP_OK;
}

esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c)
{
    if (c == NULL) return ESP_FAIL;
    esp_http_client_close(c);
    free(c->url);
    free(c);
    return ESP_OK;
}
