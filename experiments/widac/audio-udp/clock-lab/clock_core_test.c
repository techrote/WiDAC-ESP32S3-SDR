/* All-sample independent interpolation and bounded lifecycle/queue-policy checks. */
#include "widac_clock_candidate.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <inttypes.h>

static uint64_t checked;
static double worst;
static void test_pcm(int v2,unsigned fixture,uint32_t target,uint32_t available,uint32_t phase) {
    widac_frame_ring_t r; widac_asrc_t a={0}; int16_t in[8192],out[960];
    widac_frame_ring_init(&r);
    /* Exercise wrap of both monotonic uint32 indices, not just physical slots. */
    uint32_t start=UINT32_MAX-200;
    atomic_store(&r.write_frame,start); atomic_store(&r.read_frame,start);
    for(unsigned i=0;i<available;++i) {
        double t=6.283185307179586*i/48000;
        int16_t x;
        switch(fixture) {
            case 0:x=(int16_t)(12000*sin(997*t)+5000*sin(16001*t));break;
            case 1:x=i==16?32767:i==17?-32768:0;break;
            case 2:x=(int16_t)((int)(i%256)-128)*255;break;
            case 3:x=(i&1)?INT16_MIN:INT16_MAX;break;
            default:x=(int16_t)((0.5+0.5*sin(5*t))*(6000*sin(220*t)+5000*sin(440*t)+4000*sin(880*t)));break;
        }
        in[2*i]=x;in[2*i+1]=x==INT16_MIN?INT16_MAX:(int16_t)-x;
    }
    assert(widac_frame_ring_write(&r,in,available)==available);
    a.primed=true;a.phase_q16=phase;
    if(v2)a.phase_sub_q16=32123;
    double at=(double)a.phase_q16/65536.0+(double)a.phase_sub_q16/4294967296.0;
    uint32_t uf=0;
    uint32_t delivered=v2?widac_frame_ring_read_asrc_v2(&r,&a,out,480,target,&uf):
        widac_frame_ring_read_asrc(&r,&a,out,480,target,&uf);
    assert(delivered==480 && uf==0);
    /* Derive actual fixed-point step independently from reported correction. */
    double q=v2?4294967296.0:65536.0;
    double step=1.0+trunc(q*a.correction_ppm/1000000.0)/q;
    for(unsigned i=0;i<480;++i) {
        unsigned n=(unsigned)floor(at);double f=at-n;
        assert(n+1<available);
        for(unsigned c=0;c<2;++c) {
            double ref=(1-f)*in[2*n+c]+f*in[2*(n+1)+c];
            double err=fabs(out[2*i+c]-ref);if(err>worst)worst=err;
            assert(err<2.001);++checked;
        }
        at+=step;
    }
    assert(atomic_load(&r.read_frame)==start+(uint32_t)floor(at));
}
static void test_lifecycle(void) {
    widac_frame_ring_t r; int16_t old[480]={0},fresh[480]={0},out[480];
    fresh[0]=1234; uint32_t epoch=UINT32_MAX;
    widac_frame_ring_init(&r);
    assert(widac_frame_ring_write(&r,old,240)==240);
    widac_clock_ring_epoch(&r,&epoch,0);assert(widac_frame_ring_used(&r)==0);
    assert(widac_frame_ring_write(&r,fresh,240)==240);
    /* A second observer of the same generation must not erase fresh PCM. */
    widac_clock_ring_epoch(&r,&epoch,0);assert(widac_frame_ring_used(&r)==240);
    assert(widac_frame_ring_read(&r,out,240)==240 && out[0]==1234);
    widac_clock_ring_epoch(&r,&epoch,1);assert(widac_frame_ring_used(&r)==0);
    /* All queue/ring combinations, including saturation boundaries. */
    for(unsigned q=0;q<=16;++q)for(unsigned used=0;used<=4096;++used) {
        unsigned b=widac_clock_playout_budget(true,q,used,1200);
        assert(b<=2);if(b==2)assert(used+480<=4096 && q>=8);
        if(b==0)assert(used>=1440 && q<=4);
        assert(widac_clock_playout_budget(false,q,used,1200)==1);
    }
    widac_asrc_t a={0};uint32_t uf=0;int16_t block[960];
    assert(widac_frame_ring_read_asrc_v2(&r,&a,block,480,1200,&uf)==0 && uf==480 && !a.primed);
    for(unsigned i=0;i<5;++i)assert(widac_frame_ring_write(&r,fresh,240)==240);
    uf=0;assert(widac_frame_ring_read_asrc_v2(&r,&a,block,480,1200,&uf)==480 && uf==0);
    /* Interruption must remain a counted hard failure, not successful concealment. */
    uf=0;widac_frame_ring_discard_queued(&r);
    assert(widac_frame_ring_read_asrc_v2(&r,&a,block,480,1200,&uf)==0 && uf==480 && a.primed);
}
int main(void) {
    for(int v=0;v<2;++v)for(unsigned f=0;f<5;++f)for(unsigned phase=0;phase<65536;phase+=21845) {
        test_pcm(v,f,1200,720,phase);test_pcm(v,f,1200,1200,phase);test_pcm(v,f,1200,2000,phase);
    }
    test_lifecycle();
    printf("{\"all_sample_reference_checks\":%" PRIu64 ",\"max_error_lsb\":%.9f,\"epoch_and_budget\":\"PASS\"}\n",checked,worst);
    return 0;
}
