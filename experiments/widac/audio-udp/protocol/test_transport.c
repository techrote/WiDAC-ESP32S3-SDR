#include "widac_frame_ring.h"
#include "widac_jitter.h"
#include "widac_wire.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void make_packet(uint8_t *wire,uint32_t session,uint32_t seq,uint64_t first,
                        uint8_t value,widac_packet_view_t *view) {
    static uint8_t pcm[WIDAC_PACKET_PCM_BYTES];
    memset(pcm,value,sizeof(pcm));
    assert(widac_packet_encode(wire,WIDAC_PACKET_BYTES,session,seq,first,seq*5000u,
                               pcm,WIDAC_PACKET_FRAMES)==WIDAC_PACKET_BYTES);
    assert(widac_packet_decode(wire,WIDAC_PACKET_BYTES,view));
}

static void test_wire(void) {
    static uint8_t wire[WIDAC_PACKET_BYTES],pcm[WIDAC_PACKET_PCM_BYTES];
    for(size_t i=0;i<sizeof(pcm);++i) pcm[i]=(uint8_t)(i*37u+11u);
    assert(widac_crc32("123456789",9)==UINT32_C(0xCBF43926));
    assert(widac_packet_encode(wire,sizeof(wire),0x12345678u,0xFFFFFFFEu,
      UINT64_C(0x123456789ABCDEF0),UINT64_C(0x0102030405060708),pcm,WIDAC_PACKET_FRAMES)==sizeof(wire));
    widac_packet_view_t view;
    assert(widac_packet_decode(wire,sizeof(wire),&view));
    assert(view.session_id==0x12345678u&&view.sequence==0xFFFFFFFEu);
    assert(view.first_frame==UINT64_C(0x123456789ABCDEF0));
    assert(view.sender_time_us==UINT64_C(0x0102030405060708));
    assert(view.frames==WIDAC_PACKET_FRAMES&&view.pcm_bytes==WIDAC_PACKET_PCM_BYTES);
    assert(memcmp(view.pcm,pcm,sizeof(pcm))==0);
    assert(!widac_packet_decode(wire,sizeof(wire)-1,&view));
    wire[WIDAC_WIRE_HEADER_BYTES+77]^=0x40;
    assert(!widac_packet_decode(wire,sizeof(wire),&view));
    wire[WIDAC_WIRE_HEADER_BYTES+77]^=0x40;
    wire[4]=9;
    assert(!widac_packet_decode(wire,sizeof(wire),&view));
    assert(widac_packet_encode(wire,sizeof(wire),1,2,0,0,pcm,239)==0);
}

static void test_jitter(void) {
    static uint8_t wire[WIDAC_PACKET_BYTES],out[WIDAC_PACKET_PCM_BYTES];
    widac_packet_view_t view; widac_jitter_t j; widac_playout_info_t info;
    widac_jitter_init(&j);
    make_packet(wire,9,100,24000,0x10,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,9,102,24480,0x12,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,9,101,24240,0x11,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,9,103,24720,0x13,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,9,104,24960,0x14,&view); assert(widac_jitter_push(&j,&view));
    assert(!widac_jitter_pop(&j,out,&info)); /* Six packets are required before playout. */
    make_packet(wire,9,102,24480,0x12,&view); assert(!widac_jitter_push(&j,&view));
    assert(j.duplicate_packets==1);
    make_packet(wire,9,105,25200,0x15,&view); assert(widac_jitter_push(&j,&view));
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==100&&!info.concealed&&out[0]==0x10);
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==101&&!info.concealed&&out[0]==0x11);
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==102&&!info.concealed&&out[0]==0x12);
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==103&&!info.concealed);
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==104&&!info.concealed);
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==105&&!info.concealed);

    /* A delayed packet arriving before six later packets are queued is recovered. */
    for (uint32_t sequence=107;sequence<=111;++sequence) {
        make_packet(wire,9,sequence,24000u+(sequence-100u)*WIDAC_PACKET_FRAMES,
                    (uint8_t)sequence,&view);
        assert(widac_jitter_push(&j,&view));
    }
    assert(j.queued==5&&!widac_jitter_pop(&j,out,&info));
    make_packet(wire,9,106,24000u+6u*WIDAC_PACKET_FRAMES,0x16,&view);
    assert(widac_jitter_push(&j,&view));
    for (uint32_t sequence=106;sequence<=111;++sequence)
        assert(widac_jitter_pop(&j,out,&info)&&info.sequence==sequence&&!info.concealed);
    assert(j.missing_packets==0&&j.duplicate_packets==1);

    /* Once six future packets are queued, conceal a genuinely absent frame. */
    make_packet(wire,9,113,24000u+13u*WIDAC_PACKET_FRAMES,0x17,&view);
    assert(widac_jitter_push(&j,&view));
    make_packet(wire,9,114,24000u+14u*WIDAC_PACKET_FRAMES,0x18,&view);
    assert(widac_jitter_push(&j,&view));
    make_packet(wire,9,115,24000u+15u*WIDAC_PACKET_FRAMES,0x19,&view);
    assert(widac_jitter_push(&j,&view));
    make_packet(wire,9,116,24000u+16u*WIDAC_PACKET_FRAMES,0x1A,&view);
    assert(widac_jitter_push(&j,&view));
    make_packet(wire,9,117,24000u+17u*WIDAC_PACKET_FRAMES,0x1B,&view);
    assert(widac_jitter_push(&j,&view));
    assert(j.queued==5&&!widac_jitter_pop(&j,out,&info));
    make_packet(wire,9,118,24000u+18u*WIDAC_PACKET_FRAMES,0x1C,&view);
    assert(widac_jitter_push(&j,&view));
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==112&&info.concealed&&out[0]==0);
    assert(j.missing_packets==1);
    widac_jitter_init(&j);
    make_packet(wire,1,UINT32_MAX,0,0xA1,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,1,0,240,0xA2,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,1,1,480,0xA3,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,1,2,720,0xA4,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,1,3,960,0xA5,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,1,4,1200,0xA6,&view); assert(widac_jitter_push(&j,&view));
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==UINT32_MAX);
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==0);
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==1);
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==2);
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==3);
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==4);
    make_packet(wire,2,45,1000,0xB0,&view); assert(widac_jitter_push(&j,&view));
    assert(j.session_resets==1);
    assert(!widac_jitter_push(&j,&view)&&j.duplicate_packets==1);

    /* A burst beyond the larger receive horizon re-anchors a starved window. */
    widac_jitter_init(&j);
    make_packet(wire,3,10,2400,0x10,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,3,11,2640,0x11,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,3,12,2880,0x12,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,3,13,3120,0x13,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,3,14,3360,0x14,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,3,15,3600,0x15,&view); assert(widac_jitter_push(&j,&view));
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==10&&!info.concealed);
    assert(j.queued==5&&j.expected_sequence==11);
    make_packet(wire,3,30,7200,0x30,&view); assert(widac_jitter_push(&j,&view));
    assert(j.sequence_resyncs==1&&j.missing_packets==19&&j.queued==1);
    for (uint32_t sequence=31;sequence<=35;++sequence) {
        make_packet(wire,3,sequence,7200u+(uint64_t)(sequence-30u)*WIDAC_PACKET_FRAMES,
                    (uint8_t)sequence,&view);
        assert(widac_jitter_push(&j,&view));
    }
    for (uint32_t sequence=30;sequence<=35;++sequence)
        assert(widac_jitter_pop(&j,out,&info)&&info.sequence==sequence&&!info.concealed);

    /* Sequence and frame origin must agree before a starved window is re-anchored. */
    widac_jitter_init(&j);
    make_packet(wire,4,0,0,0x10,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,4,1,240,0x11,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,4,2,480,0x12,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,4,3,720,0x13,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,4,4,960,0x14,&view); assert(widac_jitter_push(&j,&view));
    make_packet(wire,4,5,1200,0x15,&view); assert(widac_jitter_push(&j,&view));
    assert(widac_jitter_pop(&j,out,&info)&&info.sequence==0);
    make_packet(wire,4,18,4321,0x1C,&view); assert(!widac_jitter_push(&j,&view));
    assert(j.sequence_resyncs==0&&j.future_packets==1);
}

static void test_ring(void) {
    static widac_frame_ring_t ring;
    static widac_asrc_t asrc;
    static int16_t input[WIDAC_FRAME_RING_CAPACITY*2u],output[1024*2u];
    uint32_t underflow=0;
    widac_frame_ring_init(&ring);
    for(uint32_t i=0;i<WIDAC_FRAME_RING_CAPACITY;++i) {
        input[2*i]=(int16_t)i; input[2*i+1]=(int16_t)-((int32_t)i);
    }
    assert(widac_frame_ring_write(&ring,input,WIDAC_FRAME_RING_CAPACITY)==WIDAC_FRAME_RING_CAPACITY);
    assert(widac_frame_ring_used(&ring)==WIDAC_FRAME_RING_CAPACITY);
    assert(widac_frame_ring_write(&ring,input,1)==0);
    assert(widac_frame_ring_read_asrc(&ring,&asrc,output,512,720,&underflow)==512);
    assert(output[0]==input[0]&&output[1]==input[1]);
    assert(widac_frame_ring_used(&ring)<WIDAC_FRAME_RING_CAPACITY);
    assert(widac_frame_ring_write(&ring,input,512)==512);
    assert(widac_frame_ring_read(&ring,output,64)==64);
    assert(widac_frame_ring_write(&ring,input,64)==64);
    widac_frame_ring_discard_queued(&ring);
    assert(widac_frame_ring_used(&ring)==0);
    assert(widac_frame_ring_write(&ring,input,128)==128);
    widac_frame_ring_discard_produced(&ring);
    assert(widac_frame_ring_used(&ring)==0);
    widac_frame_ring_init(&ring); memset(&asrc,0,sizeof(asrc)); memset(output,0x55,sizeof(output));
    assert(widac_frame_ring_read_asrc(&ring,&asrc,output,128,720,&underflow)==0);
    assert(underflow==128);
    for(size_t i=0;i<128u*2u*sizeof(int16_t);++i) assert(((uint8_t *)output)[i]==0);
}

static void test_asrc_startup_target_boundaries(void) {
    static const uint32_t occupancies[]={719u,720u,959u,960u};
    widac_frame_ring_t ring;
    widac_asrc_t asrc;
    int16_t input[960u*2u], output[480u*2u];
    for(uint32_t i=0;i<960u;++i) {
        input[2u*i]=(int16_t)(i+1u);
        input[2u*i+1u]=(int16_t)-(int32_t)(i+1u);
    }
    for(size_t n=0;n<sizeof(occupancies)/sizeof(occupancies[0]);++n) {
        const uint32_t available=occupancies[n];
        uint32_t underflow=0;
        memset(&asrc,0,sizeof(asrc));
        memset(output,0x55,sizeof(output));
        widac_frame_ring_init(&ring);
        assert(widac_frame_ring_write(&ring,input,available)==available);
        const uint32_t delivered=widac_frame_ring_read_asrc(&ring,&asrc,output,
            480u,960u,&underflow);
        if(available<960u) {
            assert(delivered==0u&&underflow==480u&&!asrc.primed);
            for(size_t i=0;i<sizeof(output);++i) assert(((uint8_t *)output)[i]==0);
            assert(widac_frame_ring_used(&ring)==available);
        } else {
            assert(delivered==480u&&underflow==0u&&asrc.primed);
            assert(output[0]==input[0]&&output[1]==input[1]);
        }
    }
}

static void test_asrc_clock_drift(int32_t source_ppm, uint32_t target_frames) {
    static widac_frame_ring_t ring;
    static widac_asrc_t asrc;
    static int16_t input[(960u+WIDAC_PACKET_FRAMES+1u)*2u];
    static int16_t output[WIDAC_PACKET_FRAMES*2u];
    widac_frame_ring_init(&ring);
    memset(&asrc,0,sizeof(asrc));
    for(size_t i=0;i<sizeof(input)/sizeof(input[0]);++i) input[i]=(int16_t)(i*13u);
    assert(target_frames<=960u);
    assert(widac_frame_ring_write(&ring,input,target_frames)==target_frames);
    int64_t fractional_frames=0;
    for(uint32_t packet=0;packet<30000;++packet) {
        fractional_frames+=(int64_t)WIDAC_PACKET_FRAMES*source_ppm;
        int32_t adjustment=0;
        if(fractional_frames>=1000000) { adjustment=1; fractional_frames-=1000000; }
        else if(fractional_frames<=-1000000) { adjustment=-1; fractional_frames+=1000000; }
        const uint32_t source_frames=(uint32_t)((int32_t)WIDAC_PACKET_FRAMES+adjustment);
        assert(widac_frame_ring_write(&ring,input,source_frames)==source_frames);
        uint32_t underflow=0;
        assert(widac_frame_ring_read_asrc(&ring,&asrc,output,WIDAC_PACKET_FRAMES,
            target_frames,&underflow)==WIDAC_PACKET_FRAMES);
        assert(underflow==0);
        assert(widac_frame_ring_used(&ring)<WIDAC_FRAME_RING_CAPACITY);
    }
    const uint32_t occupancy=widac_frame_ring_used(&ring);
    assert(occupancy>=target_frames-512u&&occupancy<=target_frames+512u);
    assert(asrc.correction_ppm>=-2000&&asrc.correction_ppm<=2000);
}

static void test_asrc_drift(void) {
    test_asrc_clock_drift(200,720);
    test_asrc_clock_drift(-200,720);
    test_asrc_clock_drift(200,960);
    test_asrc_clock_drift(-200,960);
}

static void test_keep_latest(void) {
    widac_frame_ring_t ring;
    int16_t initial[3500u*2u], consumed[3000u*2u];
    int16_t incoming[3000u*2u], latest[960u*2u];
    widac_frame_ring_init(&ring);
    for(uint32_t i=0;i<3500u;++i) {
        initial[2u*i]=(int16_t)i;
        initial[2u*i+1u]=(int16_t)-(int32_t)i;
    }
    assert(widac_frame_ring_write(&ring,initial,3500u)==3500u);
    assert(widac_frame_ring_read(&ring,consumed,3000u)==3000u);
    assert(memcmp(consumed,initial,3000u*2u*sizeof(int16_t))==0);

    for(uint32_t i=0;i<3000u;++i) {
        incoming[2u*i]=(int16_t)(10000u+i);
        incoming[2u*i+1u]=(int16_t)(-10000-(int32_t)i);
    }
    assert(widac_frame_ring_write(&ring,incoming,3000u)==3000u);
    widac_frame_ring_keep_latest(&ring,960u);
    assert(widac_frame_ring_used(&ring)==960u);
    assert(widac_frame_ring_read(&ring,latest,960u)==960u);
    assert(memcmp(latest,&incoming[(3000u-960u)*2u],960u*2u*sizeof(int16_t))==0);
    assert(widac_frame_ring_used(&ring)==0u);

    widac_frame_ring_keep_latest(&ring,0u);
    assert(widac_frame_ring_used(&ring)==0u);
}

static void test_asrc_stream_start_trims_idle_reserve(void) {
    widac_frame_ring_t ring;
    widac_asrc_t asrc={.primed=true,.phase_q16=12345,.integral_error=37,.correction_ppm=120};
    int16_t input[1920u*2u], output[480u*2u];
    uint32_t underflow=0;
    widac_frame_ring_init(&ring);
    for(uint32_t i=0;i<1920u;++i) {
        input[2u*i]=(int16_t)(i+1u);
        input[2u*i+1u]=(int16_t)-(int32_t)(i+1u);
    }
    assert(widac_frame_ring_write(&ring,input,1920u)==1920u);
    /* Idle retains 40 ms, but active ASRC targets 20 ms. Discard stale backlog. */
    widac_frame_ring_keep_latest(&ring,960u);
    assert(widac_frame_ring_used(&ring)==960u);
    /* A new USB capture session starts at the target, so it needs no catch-up ratio. */
    memset(&asrc,0,sizeof(asrc));
    assert(widac_frame_ring_read_asrc(&ring,&asrc,output,480u,960u,&underflow)==480u);
    assert(underflow==0u&&asrc.correction_ppm==0);
    assert(widac_frame_ring_used(&ring)==480u);
    assert(memcmp(output,&input[960u*2u],480u*2u*sizeof(int16_t))==0);
    assert(widac_frame_ring_write(&ring,&input[1920u*2u-480u*2u],480u)==480u);
    assert(widac_frame_ring_read_asrc(&ring,&asrc,output,480u,960u,&underflow)==480u);
    assert(underflow==0u&&asrc.correction_ppm==0);
}

int main(void) {
    test_wire(); test_jitter(); test_ring(); test_asrc_startup_target_boundaries();
    test_asrc_drift(); test_keep_latest();
    test_asrc_stream_start_trims_idle_reserve();
    puts("WiDAC wire/jitter/frame-ring tests PASS");
    return 0;
}
