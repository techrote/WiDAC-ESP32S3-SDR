#pragma once
#include <stddef.h>
#include <stdint.h>
typedef unsigned socklen_t;
struct in_addr { uint32_t s_addr; };
struct sockaddr { unsigned short sa_family; char sa_data[14]; };
struct sockaddr_in { unsigned short sin_family,sin_port; struct in_addr sin_addr; unsigned char pad[8]; };
#define AF_INET 2
#define SOCK_DGRAM 2
#define IPPROTO_UDP 17
#define INADDR_ANY 0
int socket(int,int,int);
int bind(int,const struct sockaddr *,socklen_t);
int sendto(int,const void *,size_t,int,const struct sockaddr *,socklen_t);
int recvfrom(int,void *,size_t,int,struct sockaddr *,socklen_t *);
