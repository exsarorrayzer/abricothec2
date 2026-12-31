#ifndef ABRI_CLIENT_PERSIST_H
#define ABRI_CLIENT_PERSIST_H

#include "util.h"

int persist_install(void);

void persist_clear_stopfile(void);

int persist_status(char *out, size_t cap);
int persist_enable(void);
int persist_disable(void);

void persist_remove_all(void);

void persist_uninstall_and_exit(void);

int persist_wd_run(unsigned long parent_pid);

#endif 
