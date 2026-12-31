#ifndef ABRI_CLIENT_CONFIG_H
#define ABRI_CLIENT_CONFIG_H

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#ifndef CFG_HOST
#define CFG_HOST "127.0.0.1"
#endif

#ifndef CFG_PORT
#define CFG_PORT 7777
#endif

#ifndef CFG_ANTIKILL
#define CFG_ANTIKILL 1
#endif

#ifndef CFG_REGISTRY
#define CFG_REGISTRY 1
#endif

#ifndef CFG_SCHTASK
#define CFG_SCHTASK 1
#endif

#ifndef CFG_APPNAME
#define CFG_APPNAME "SecurityHealthService"
#endif

#define ABRI_VERSION "1.0"

#define ABRI_MAX_LINE   (64u * 1024u * 1024u)  
#define ABRI_MAX_RESP   (60u * 1024u * 1024u)  
#define ABRI_MAX_READ   (40u * 1024u * 1024u) 

#endif 