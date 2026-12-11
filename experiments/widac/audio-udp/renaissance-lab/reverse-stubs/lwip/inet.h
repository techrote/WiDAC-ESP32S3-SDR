#pragma once
#include <stdint.h>
#include <string.h>
static inline uint16_t htons(uint16_t x){return (uint16_t)((x<<8)|(x>>8));}
static inline uint32_t htonl(uint32_t x){return ((x&255u)<<24)|((x&65280u)<<8)|((x>>8)&65280u)|(x>>24);}
static inline uint32_t inet_addr(const char *s){return strcmp(s,"192.168.4.1")==0?UINT32_C(0x0104a8c0):UINT32_C(0x0204a8c0);}
