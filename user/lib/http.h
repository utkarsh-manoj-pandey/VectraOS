// SPDX-License-Identifier: GPL-3.0-or-later
// HTTP/1.1 client with TLS 1.2 (BearSSL). Keeps idle connections for reuse. Thread safe.
#pragma once
#include <stddef.h>
struct http_result;

struct http_opts {
    // headers: "Name: value\r\n" lines; save: write the body to this file
    const char *method, *headers, *body, *agent, *save;
    // seconds; defaults 10 and 30
    size_t body_len, max_size;
    int redirects, timeout, insecure;
    // total -1 when unknown; return non-zero to stop
    int (*progress)(void *arg, long long got, long long total);
    void *arg;
    long long resume;  // start at this byte of the file
    // called when the headers are here: returns a file for the body, or NULL to keep it in memory
    const char *(*choose)(void *arg, const struct http_result *r);
    int trust;     // accept any certificate
    int no_local;  // not when the name leads into the own network
};

struct http_result {
    int status, secure;
    char url[2048], type[128], charset[32], error[160], tls[64];
    char *headers, *body;
    size_t len;
    long long total;
};

// 0 when an answer arrived (see status), -1: see error
int http_get(const char *url, const struct http_opts *o, struct http_result *r);
void http_free(struct http_result *r);
int url_join(const char *base, const char *ref, char *out, size_t n);  // resolves a link relative to a page
const char *http_header(const struct http_result *r, const char *name, char *out, size_t n);
