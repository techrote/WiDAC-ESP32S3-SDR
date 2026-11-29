#include "widac_wire.h"

#include <string.h>

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) {
    p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); p[2]=(uint8_t)(v>>16); p[3]=(uint8_t)(v>>24);
}
static void put64(uint8_t *p, uint64_t v) { put32(p,(uint32_t)v); put32(p+4,(uint32_t)(v>>32)); }
static uint16_t get16(const uint8_t *p) { return (uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8); }
static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}
static uint64_t get64(const uint8_t *p) { return (uint64_t)get32(p) | ((uint64_t)get32(p+4)<<32); }

uint32_t widac_crc32(const void *data, size_t length) {
    const uint8_t *p=(const uint8_t *)data;
    uint32_t crc=UINT32_MAX;
    for(size_t i=0;i<length;++i) {
        crc^=p[i];
        for(unsigned b=0;b<8;++b) {
            uint32_t mask=(uint32_t)-(int32_t)(crc&1u);
            crc=(crc>>1)^(UINT32_C(0xEDB88320)&mask);
        }
    }
    return ~crc;
}

static uint32_t packet_crc(const uint8_t *header, const uint8_t *pcm) {
    uint32_t crc=UINT32_MAX;
    for(size_t part=0;part<2;++part) {
        const uint8_t *p=part==0?header:pcm;
        size_t count=part==0?36u:WIDAC_PACKET_PCM_BYTES;
        for(size_t i=0;i<count;++i) {
            crc^=p[i];
            for(unsigned b=0;b<8;++b) {
                uint32_t mask=(uint32_t)-(int32_t)(crc&1u);
                crc=(crc>>1)^(UINT32_C(0xEDB88320)&mask);
            }
        }
    }
    return ~crc;
}

size_t widac_packet_encode(uint8_t *dst,size_t cap,uint32_t session,uint32_t sequence,
                           uint64_t first_frame,uint64_t sender_us,const uint8_t *pcm,uint16_t frames) {
    if(!dst||!pcm||frames!=WIDAC_PACKET_FRAMES||cap<WIDAC_PACKET_BYTES) return 0;
    put32(dst,WIDAC_WIRE_MAGIC); dst[4]=WIDAC_WIRE_VERSION; dst[5]=0;
    put16(dst+6,WIDAC_WIRE_HEADER_BYTES); put32(dst+8,session); put32(dst+12,sequence);
    put64(dst+16,first_frame); put64(dst+24,sender_us);
    put16(dst+32,frames); put16(dst+34,WIDAC_PACKET_PCM_BYTES); put32(dst+36,0);
    memcpy(dst+WIDAC_WIRE_HEADER_BYTES,pcm,WIDAC_PACKET_PCM_BYTES);
    put32(dst+36,packet_crc(dst,dst+WIDAC_WIRE_HEADER_BYTES));
    return WIDAC_PACKET_BYTES;
}

bool widac_packet_decode(const uint8_t *src,size_t len,widac_packet_view_t *view) {
    if(!src||!view||len<WIDAC_WIRE_HEADER_BYTES) return false;
    if(get32(src)!=WIDAC_WIRE_MAGIC||src[4]!=WIDAC_WIRE_VERSION||
       get16(src+6)!=WIDAC_WIRE_HEADER_BYTES||get16(src+32)!=WIDAC_PACKET_FRAMES||
       get16(src+34)!=WIDAC_PACKET_PCM_BYTES||len!=WIDAC_PACKET_BYTES) return false;
    const uint8_t *pcm=src+WIDAC_WIRE_HEADER_BYTES;
    if(get32(src+36)!=packet_crc(src,pcm)) return false;
    view->session_id=get32(src+8); view->sequence=get32(src+12);
    view->first_frame=get64(src+16); view->sender_time_us=get64(src+24);
    view->frames=get16(src+32); view->pcm=pcm; view->pcm_bytes=get16(src+34);
    return true;
}
