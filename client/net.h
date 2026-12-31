#ifndef ABRI_CLIENT_NET_H
#define ABRI_CLIENT_NET_H

#include "util.h"

int net_init(void);

void net_run(void);

int net_send_line(const char *line);

int net_send_resp(const char *reqid, int ok, const char *payload, size_t plen);

#endif 
