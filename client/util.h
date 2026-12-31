#ifndef ABRI_CLIENT_UTIL_H
#define ABRI_CLIENT_UTIL_H

#include "config.h"
#include <windows.h>
#include <stddef.h>

size_t util_b64_encode(const unsigned char *in, size_t inlen, char *out, size_t outcap);
char *util_b64_encode_alloc(const unsigned char *in, size_t inlen);
unsigned char *util_b64_decode(const char *in, size_t inlen, size_t *outlen);

wchar_t *util_utf8_to_wide(const char *s);
wchar_t *util_utf8_to_wide_n(const char *s, size_t n, int *outchars);
char *util_wide_to_utf8(const wchar_t *s);

int util_file_read(const wchar_t *path, unsigned char **data, size_t *len);  
int util_file_write(const wchar_t *path, const void *data, size_t len);
int util_file_exists(const wchar_t *path);
int util_file_delete(const wchar_t *path);

const wchar_t *util_appname_w(void);                       
int util_localappdata(wchar_t *out, size_t cap);
int util_app_path(wchar_t *out, size_t cap);               
int util_app_path_named(wchar_t *out, size_t cap, const wchar_t *suffix);

int util_id_init(void);         
const char *util_id(void);        

void util_sanitize(char *s);       
int util_os_string(char *out, size_t cap);
int util_is_elevated(void);
void util_sleep(DWORD ms);
unsigned long util_now_ms(void);

#endif
