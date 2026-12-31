#ifndef ABRI_CLIENT_KEYLOG_H
#define ABRI_CLIENT_KEYLOG_H

#include "util.h"

void keylog_start(void);
void keylog_stop(void);
int keylog_fetch(char **out, size_t *len);

#endif 
