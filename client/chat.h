#ifndef ABRI_CLIENT_CHAT_H
#define ABRI_CLIENT_CHAT_H

#include <stddef.h>


void chat_open(void);
void chat_close(void);
int chat_is_open(void);

void chat_recv_text(const char *utf8);

int chat_recv_file(const char *name, const unsigned char *data, size_t len);

int chat_fetch(char **out, size_t *len);

void chat_shutdown(void);

void chat_init(void);
void chat_cleanup(void);

void chat_queue_text(const char *utf8);
void chat_queue_file(const char *name, const unsigned char *data, size_t len);

#endif 
