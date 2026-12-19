#pragma once
#include <arpa/inet.h>
#include <net/if.h>
#include <sys/socket.h>

#if defined(__APPLE__)
#ifdef SO_BINDTODEVICE
#undef SO_BINDTODEVICE
#endif
/* ESP-IDF interface binding has no equivalent using this option on Darwin. */
#define SO_BINDTODEVICE 0x7fff
int pk_host_setsockopt(int, int, int, const void *, socklen_t);
#define setsockopt pk_host_setsockopt
#endif
