/*
 * Simulator: ESP-IDF's HTTP server (esp_http_server.h) for components/rest-api, on
 * 127.0.0.1 only (--http-port, default 8080), so the web page and the REST API can be used
 * from the desktop's browser or by tests. As in ESP-IDF, one task handles one request at a
 * time; URIs match exactly (the query is not part of the match), a known URI with another
 * method gets 405, an unknown one the registered 404 handler. Each response closes its
 * connection.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_http_server.h"

static const char *TAG = "HTTPD-SIM";

int sim_http_port = 8080;

#define MAX_HANDLERS 16
#define MAX_HDR 8192
#define MAX_RESP_HDRS 8

struct server {
    int listen_fd;
    volatile int stop;
    TaskHandle_t task;
    httpd_uri_t handlers[MAX_HANDLERS];
    int n_handlers, max_handlers;
    httpd_err_handler_func_t err_handlers[HTTPD_ERR_CODE_MAX];
};

/* per request (httpd_req_t.aux) */
struct req_aux {
    int fd;
    char hdr[MAX_HDR + 1];      /* the request as received (head, maybe some body) */
    char lines[MAX_HDR + 2];    /* the head's lines, each NUL-terminated, then an empty one */
    char *body_start;           /* body bytes read along with the head */
    int body_buffered;
    char path[512], query[512];
    const char *status, *type;
    char status_buf[64];
    const char *resp_hdr[MAX_RESP_HDRS][2];
    int n_resp_hdrs;
    int sent;
    int chunked;                /* httpd_resp_send_chunk has sent the head */
};

static int send_all(int fd, const char *p, size_t n)
{
    while (n > 0) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

/* ------------------------------------------------------------------ requests */

int httpd_req_recv(httpd_req_t *r, char *buf, size_t buf_len)
{
    struct req_aux *a = r->aux;
    if (a->body_buffered > 0) {
        int n = (size_t)a->body_buffered < buf_len ? a->body_buffered : (int)buf_len;
        memcpy(buf, a->body_start, n);
        a->body_start += n;
        a->body_buffered -= n;
        return n;
    }
    ssize_t n;
    do n = recv(a->fd, buf, buf_len, 0); while (n < 0 && errno == EINTR);
    if (n < 0) return (errno == EAGAIN || errno == EWOULDBLOCK) ? HTTPD_SOCK_ERR_TIMEOUT : HTTPD_SOCK_ERR_FAIL;
    return n == 0 ? HTTPD_SOCK_ERR_FAIL : (int)n;
}

/* the value of a request header (case-insensitive name), or NULL */
static const char *find_hdr(httpd_req_t *r, const char *field)
{
    struct req_aux *a = r->aux;
    size_t fl = strlen(field);
    for (const char *line = a->lines + strlen(a->lines) + 1; *line; line += strlen(line) + 1) {
        if (strncasecmp(line, field, fl) == 0 && line[fl] == ':') {
            const char *v = line + fl + 1;
            while (*v == ' ' || *v == '\t') v++;
            return v;
        }
    }
    return NULL;
}

size_t httpd_req_get_hdr_value_len(httpd_req_t *r, const char *field)
{
    const char *v = find_hdr(r, field);
    return v ? strlen(v) : 0;
}

esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *field, char *val, size_t val_size)
{
    const char *v = find_hdr(r, field);
    if (v == NULL) return ESP_ERR_NOT_FOUND;
    snprintf(val, val_size, "%s", v);
    return strlen(v) < val_size ? ESP_OK : ESP_ERR_HTTPD_RESULT_TRUNC;
}

size_t httpd_req_get_url_query_len(httpd_req_t *r) { return strlen(((struct req_aux *)r->aux)->query); }

esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *buf, size_t buf_len)
{
    struct req_aux *a = r->aux;
    if (a->query[0] == '\0') return ESP_ERR_NOT_FOUND;
    snprintf(buf, buf_len, "%s", a->query);
    return strlen(a->query) < buf_len ? ESP_OK : ESP_ERR_HTTPD_RESULT_TRUNC;
}

/* as in ESP-IDF: the value is copied as it is in the query (not URL-decoded) */
esp_err_t httpd_query_key_value(const char *qry, const char *key, char *val, size_t val_size)
{
    size_t kl = strlen(key);
    for (const char *p = qry; p && *p; p = strchr(p, '&') ? strchr(p, '&') + 1 : NULL) {
        if (strncmp(p, key, kl) == 0 && p[kl] == '=') {
            const char *v = p + kl + 1;
            size_t n = strcspn(v, "&");
            snprintf(val, val_size, "%.*s", (int)n, v);
            return n < val_size ? ESP_OK : ESP_ERR_HTTPD_RESULT_TRUNC;
        }
    }
    return ESP_ERR_NOT_FOUND;
}

/* ------------------------------------------------------------------ responses */

esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *status) { ((struct req_aux *)r->aux)->status = status; return ESP_OK; }
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *type) { ((struct req_aux *)r->aux)->type = type; return ESP_OK; }

esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *field, const char *value)
{
    struct req_aux *a = r->aux;
    if (a->n_resp_hdrs == MAX_RESP_HDRS) return ESP_ERR_NO_MEM;
    a->resp_hdr[a->n_resp_hdrs][0] = field;
    a->resp_hdr[a->n_resp_hdrs++][1] = value;
    return ESP_OK;
}

esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, ssize_t buf_len)
{
    struct req_aux *a = r->aux;
    if (buf_len == HTTPD_RESP_USE_STRLEN) buf_len = buf ? (ssize_t)strlen(buf) : 0;
    char head[2048];
    int n = snprintf(head, sizeof(head), "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zd\r\n",
                     a->status, a->type, buf_len);
    for (int i = 0; i < a->n_resp_hdrs && n < (int)sizeof(head); i++)
        n += snprintf(head + n, sizeof(head) - n, "%s: %s\r\n", a->resp_hdr[i][0], a->resp_hdr[i][1]);
    if (n < (int)sizeof(head)) n += snprintf(head + n, sizeof(head) - n, "Connection: close\r\n\r\n");
    if (n >= (int)sizeof(head)) return ESP_ERR_INVALID_ARG;
    a->sent = 1;
    if (send_all(a->fd, head, n) != 0 || (buf_len > 0 && send_all(a->fd, buf, buf_len) != 0))
        return ESP_FAIL;
    return ESP_OK;
}

/* as ESP-IDF: Transfer-Encoding chunked; buf NULL or length 0 ends the response */
esp_err_t httpd_resp_send_chunk(httpd_req_t *r, const char *buf, ssize_t buf_len)
{
    struct req_aux *a = r->aux;
    if (buf_len == HTTPD_RESP_USE_STRLEN) buf_len = buf ? (ssize_t)strlen(buf) : 0;
    if (!a->chunked) {
        char head[2048];
        int n = snprintf(head, sizeof(head), "HTTP/1.1 %s\r\nContent-Type: %s\r\nTransfer-Encoding: chunked\r\n",
                         a->status, a->type);
        for (int i = 0; i < a->n_resp_hdrs && n < (int)sizeof(head); i++)
            n += snprintf(head + n, sizeof(head) - n, "%s: %s\r\n", a->resp_hdr[i][0], a->resp_hdr[i][1]);
        if (n < (int)sizeof(head)) n += snprintf(head + n, sizeof(head) - n, "Connection: close\r\n\r\n");
        if (n >= (int)sizeof(head)) return ESP_ERR_INVALID_ARG;
        a->sent = a->chunked = 1;
        if (send_all(a->fd, head, n) != 0) return ESP_FAIL;
    }
    char len[16];
    int n = snprintf(len, sizeof(len), "%zx\r\n", buf ? buf_len : 0);
    if (send_all(a->fd, len, n) != 0) return ESP_FAIL;
    if (buf && buf_len > 0 && send_all(a->fd, buf, buf_len) != 0) return ESP_FAIL;
    return send_all(a->fd, "\r\n", 2) == 0 ? ESP_OK : ESP_FAIL;
}

static const char *err_status(httpd_err_code_t e)
{
    switch (e) {
    case HTTPD_400_BAD_REQUEST: return "400 Bad Request";
    case HTTPD_404_NOT_FOUND: return "404 Not Found";
    case HTTPD_405_METHOD_NOT_ALLOWED: return "405 Method Not Allowed";
    case HTTPD_408_REQ_TIMEOUT: return "408 Request Timeout";
    case HTTPD_411_LENGTH_REQUIRED: return "411 Length Required";
    case HTTPD_414_URI_TOO_LONG: return "414 URI Too Long";
    case HTTPD_431_REQ_HDR_FIELDS_TOO_LARGE: return "431 Request Header Fields Too Large";
    case HTTPD_501_METHOD_NOT_IMPLEMENTED: return "501 Method Not Implemented";
    default: return "500 Internal Server Error";
    }
}

esp_err_t httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t error, const char *msg)
{
    httpd_resp_set_status(r, err_status(error));
    httpd_resp_set_type(r, "text/html");
    return httpd_resp_send(r, msg, HTTPD_RESP_USE_STRLEN);
}

/* ------------------------------------------------------------------ the server task */

static const char *method_name(int m)
{
    static const char *const names[] = { "DELETE", "GET", "HEAD", "POST", "PUT" };
    return m >= 0 && m < 5 ? names[m] : "?";
}

static int method_from(const char *s)
{
    for (int m = 0; m < 5; m++)
        if (strcmp(s, method_name(m)) == 0) return m;
    return -1;
}

static void send_error(struct server *s, httpd_req_t *r, httpd_err_code_t e)
{
    if (s->err_handlers[e]) s->err_handlers[e](r, e);
    else httpd_resp_send_err(r, e, err_status(e));
}

static void handle(struct server *s, int fd)
{
    struct req_aux *a = calloc(1, sizeof(*a));
    httpd_req_t *r = calloc(1, sizeof(*r));
    if (a == NULL || r == NULL) { free(a); free(r); return; }
    a->fd = fd;
    a->status = "200 OK";
    a->type = "text/html";
    r->aux = a;
    r->handle = s;

    /* the request head, up to the empty line */
    int len = 0;
    char *end = NULL;
    while ((end = strstr(a->hdr, "\r\n\r\n")) == NULL && len < MAX_HDR) {
        ssize_t n = recv(fd, a->hdr + len, MAX_HDR - len, 0);
        if (n <= 0) goto out;
        len += (int)n;
        a->hdr[len] = '\0';
    }
    if (end == NULL) { send_error(s, r, HTTPD_431_REQ_HDR_FIELDS_TOO_LARGE); goto out; }
    a->body_start = end + 4;
    a->body_buffered = len - (int)(a->body_start - a->hdr);
    *end = '\0';
    char *w = a->lines;
    for (const char *line = a->hdr;;) {
        const char *nl = strstr(line, "\r\n");
        size_t l = nl ? (size_t)(nl - line) : strlen(line);
        memcpy(w, line, l);
        w[l] = '\0';
        w += l + 1;
        if (nl == NULL) break;
        line = nl + 2;
    }
    *w = '\0';

    char method[16] = "", target[1024] = "";
    sscanf(a->lines, "%15s %1023s", method, target);
    size_t tl = strlen(target);
    if (tl >= sizeof(r->uri)) { send_error(s, r, HTTPD_414_URI_TOO_LONG); goto out; }   /* as ESP-IDF */
    memcpy((char *)r->uri, target, tl + 1);
    char *q = strchr(target, '?');
    if (q) { *q = '\0'; memcpy(a->query, q + 1, strlen(q + 1) + 1); }
    memcpy(a->path, target, strlen(target) + 1);
    r->method = method_from(method);
    const char *cl = find_hdr(r, "Content-Length");
    r->content_len = cl ? strtoul(cl, NULL, 10) : 0;
    ESP_LOGI(TAG, "%s %s", method, a->path);   /* no query: it may hold user input */

    int path_known = 0;
    for (int i = 0; i < s->n_handlers; i++) {
        if (strcmp(s->handlers[i].uri, a->path) != 0) continue;
        path_known = 1;
        if ((int)s->handlers[i].method != r->method) continue;
        r->user_ctx = s->handlers[i].user_ctx;
        if (s->handlers[i].handler(r) != ESP_OK && !a->sent)
            send_error(s, r, HTTPD_500_INTERNAL_SERVER_ERROR);
        goto out;
    }
    send_error(s, r, path_known ? HTTPD_405_METHOD_NOT_ALLOWED : HTTPD_404_NOT_FOUND);
out:
    free(a);
    free(r);
}

static void server_task(void *p)
{
    struct server *s = p;
    while (!s->stop) {
        int fd = accept(s->listen_fd, NULL, NULL);
        if (fd < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            break;
        }
        struct timeval tv = { .tv_sec = 5 };   /* ESP-IDF's default recv timeout */
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        handle(s, fd);
        shutdown(fd, SHUT_WR);
        close(fd);
    }
    vTaskDelete(NULL);
}

esp_err_t httpd_start(httpd_handle_t *handle, const httpd_config_t *config)
{
    signal(SIGPIPE, SIG_IGN);
    struct server *s = calloc(1, sizeof(*s));
    if (s == NULL) return ESP_ERR_NO_MEM;
    s->max_handlers = config->max_uri_handlers < MAX_HANDLERS ? config->max_uri_handlers : MAX_HANDLERS;
    s->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(s->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    /* accept() wakes up now and then, so that httpd_stop() can end the task */
    struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
    setsockopt(s->listen_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(sim_http_port),
                                .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    if (bind(s->listen_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(s->listen_fd, 8) != 0) {
        ESP_LOGE(TAG, "Cannot listen on 127.0.0.1:%d: %s (another simulator? try --http-port)",
                 sim_http_port, strerror(errno));
        close(s->listen_fd);
        free(s);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Web page: http://127.0.0.1:%d/ (the module's port %d)", sim_http_port, config->server_port);
    if (xTaskCreate(server_task, "httpd", config->stack_size, s, config->task_priority, &s->task) != pdPASS) {
        close(s->listen_fd);
        free(s);
        return ESP_ERR_NO_MEM;
    }
    *handle = s;
    return ESP_OK;
}

esp_err_t httpd_stop(httpd_handle_t handle)
{
    struct server *s = handle;
    if (s == NULL) return ESP_ERR_INVALID_ARG;
    s->stop = 1;          /* the task ends within 0.2 s; the server's memory stays */
    return ESP_OK;
}

esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *u)
{
    struct server *s = handle;
    if (s->n_handlers == s->max_handlers) return ESP_ERR_HTTPD_HANDLERS_FULL;
    s->handlers[s->n_handlers++] = *u;
    return ESP_OK;
}

esp_err_t httpd_register_err_handler(httpd_handle_t handle, httpd_err_code_t error,
                                     httpd_err_handler_func_t fn)
{
    struct server *s = handle;
    if ((unsigned)error >= HTTPD_ERR_CODE_MAX) return ESP_ERR_INVALID_ARG;
    s->err_handlers[error] = fn;
    return ESP_OK;
}
