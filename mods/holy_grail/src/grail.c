/* SPDX-License-Identifier: AGPL-3.0-only
 * Time Lapse Overdrive. TLP Auto C port, see NOTICE.md.
 * No allocation, system calls, camera addresses, timers, or polling loops.
 */
#include "grail.h"
#include "meter.h"
#define CAP 242  /* 480 seconds at the two second minimum, with headroom */
#define BYTES 12288
#define WAIT_MS 500
#define MISSING_METER_LIMIT 2
typedef struct {
    uint8_t choice[8];
    int phase, error, mode, base_ms, night_ms, goal, max_i, pad, guard, shutter_cap;
    int count, si, ii, av, interval, limited, n, ns, nh;
    int params, min_av, max_av, last_adjusted;
    int missed_meters, consecutive_misses;
    uint32_t due, stamp, prev, now, ticket, hist[256], time[CAP];
    double scene[CAP], err[CAP], rates[CAP], hi[5];
    double night, low, high, ramp, target, rate, direction, protection, lum;
    double day_ref, night_ref, offset, high_ref;
} Run;
typedef char state_size_fits[(sizeof(Run)+16<=BYTES)?1:-1];
#ifdef PRISM
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define MENU (__smod_bss)
/* The menu owns bytes 0..7. Align the private state independently. */
#define S (*(Run *)(((uintptr_t)(MENU+15)) & ~(uintptr_t)7))
#else
static uint8_t menu_storage[8];
static Run state;
#define MENU menu_storage
#define S state
#endif
static const int iso_value[]={100,125,160,200,250,320,400,500,640,800,1000,1250,1600,2000,2500,3200,4000,5000,6400,8000,10000,12800,16000,20000,25600};
static const int usec[]={
    125,156,200,250,313,400,500,625,800,1000,1250,1563,2000,2500,3125,
    4000,5000,6250,8000,10000,12500,16667,20000,25000,33333,40000,50000,66667,
    76923,100000,125000,166667,200000,250000,333333,400000,500000,600000,
    800000,1000000,1300000,1600000,2000000,2500000,3200000,4000000,5000000,
    6000000,8000000,10000000,13000000,15000000,20000000,25000000,30000000};
static const int shutter_caps[]={1000000,2000000,4000000,8000000,15000000,30000000};
#define SLAST ((int)(sizeof(usec)/sizeof(usec[0]))-1)
int hg_state_bytes(void){ return sizeof(Run)+16; }
int hg_iso(int index){ return (index<0 || index>24)?0:iso_value[index]; }
int hg_us(int index){ return (index<0 || index>SLAST)?0:usec[index]; }
static double clamp(double x,double low,double high){ return x<low?low:x>high?high:x; }
static double absd(double x){ return x<0?-x:x; }
static double ev(int s,int i,int av){ return (39+av-s-i)/3.0; }
static double actual(void){ return ev(S.si,S.ii,S.av); }
static int fault(int code){ S.error=code; S.phase=FAULT; return -code; }
int hg_fail(void){
    if(S.phase==OFF||S.phase==DONE||S.phase==FAULT) return 0;
    return fault(IO_ERROR);
}
void hg_off(int on){ (void)on; S.phase=OFF; }
void hg_on(int on){
    (void)on;
    static const int base[]={2,3,4,5,8,10}, night[]={8,10,15,20,30,45};
    static const int goal[]={60,120,300,600,900,1800};
    static const int delay_ms[]={0,2000,10000};
    enum {
#ifdef PRISM
        last_choices=6
#else
        last_choices=4
#endif
    };
    static const uint8_t sizes[]={6,6,6,6,6,5,5,last_choices};
    uint32_t ticket=S.ticket;
    unsigned char *p=(unsigned char*)&S;
    for(unsigned j=0;j<sizeof(Run);j++) p[j]=0;
    S.ticket=ticket;
    for(unsigned j=0;j<8;j++){
        if(MENU[j]>=sizes[j]){fault(BAD_MENU);return;}
        S.choice[j]=MENU[j];
    }
    /* Preserve the original indices in both expanded SMNU rows. */
    S.mode=MENU[0]%2; S.due=delay_ms[MENU[0]/2];
    S.base_ms=1000*base[MENU[1]];
    S.night_ms=1000*night[MENU[2]]; S.goal=goal[MENU[3]];
    S.max_i=9+3*MENU[4]; S.night=-.5*MENU[5];
    S.guard=MENU[6]!=0;
    S.params=S.guard?MENU[6]-1:SI;
    S.min_av=9; S.max_av=21; /* f/2.8 to f/11 for aperture presets */
#ifdef PRISM
    S.pad=1000;
    S.shutter_cap=shutter_caps[MENU[7]];
#else
    S.pad=(1+MENU[7])*500;
    S.shutter_cap=shutter_caps[5];
#endif
    if((S.mode && S.night_ms<S.base_ms) || S.pad>=S.base_ms){fault(BAD_MENU);return;}
    S.phase=ARMED;
}
void hg_cfg_changed(int reason){
    (void)reason;
    if(S.phase==READY||S.phase==PENDING){
        for(int j=0;j<8;j++) if(MENU[j]!=S.choice[j]){fault(CHANGED_SETUP);return;}
    } else if(S.phase==ARMED) hg_on(1);
}
int hg_setup(int mode,int day,int night,int frames,int iso,int shade,int clip,int last_option){
    int a[8]={mode,day,night,frames,iso,shade,clip,last_option};
    if(S.phase==PENDING||S.phase==READY) return fault(CHANGED_SETUP);
    for(int j=0;j<8;j++){
        if(a[j]<0||a[j]>255) return fault(BAD_MENU);
        MENU[j]=(uint8_t)a[j];
    }
    hg_on(1);
    return S.phase==ARMED?1:-S.error;
}
int hg_start_delay(int seconds){
    if(S.phase==READY||S.phase==PENDING) return fault(CHANGED_SETUP);
    if(S.phase!=ARMED) return 0;
    if(seconds<0||seconds>=360000) return fault(BAD_MENU);
    S.due=(uint32_t)seconds*1000;
    return 1;
}
int hg_frame_count(int count){
    if(S.phase==READY||S.phase==PENDING) return fault(CHANGED_SETUP);
    if(S.phase!=ARMED) return 0;
    if(count<1||count>9999) return fault(BAD_MENU);
    S.goal=count;
    return 1;
}
int hg_shutter_limit(int option){
    if(S.phase==READY||S.phase==PENDING) return fault(CHANGED_SETUP);
    if(S.phase!=ARMED) return 0;
    if(option<0||option>=(int)(sizeof(shutter_caps)/sizeof(shutter_caps[0]))) return fault(BAD_MENU);
    S.shutter_cap=shutter_caps[option];
    return 1;
}
int hg_ramp_params(int mode,int min_av,int max_av){
    if(S.phase==READY||S.phase==PENDING) return fault(CHANGED_SETUP);
    if(S.phase!=ARMED) return 0;
    if(mode<SI||mode>SAI_BALANCED||min_av<0||max_av>30||min_av>max_av)
        return fault(BAD_MENU);
    S.params=mode;
    S.min_av=min_av;
    S.max_av=max_av;
    return 1;
}
static int interval_for(double ramp){
    if(!S.mode) return S.base_ms;
    double part=clamp((8-ramp)/10,0,1);
    return (int)(.5+S.base_ms+part*(S.night_ms-S.base_ms));
}
static int slowest(int period){
    int idx=SLAST;
    int limit=(period-S.pad)*1000;
    if(S.shutter_cap<limit) limit=S.shutter_cap;
    while(idx && usec[idx]>limit) --idx;
    return idx;
}
int hg_check_time(uint32_t t){
    if(S.phase!=READY&&S.phase!=PENDING) return 0;
    if(t<S.now) return fault(BAD_TIME);
    S.now=t;
    if(S.phase==READY&&t>S.due&&t-S.due>WAIT_MS) return fault(OVERDUE);
    if(S.phase==PENDING&&t-S.stamp>(uint32_t)(S.interval+WAIT_MS))
        return fault(CAPTURE_TIMEOUT);
    return 1;
}
int hg_begin(int si,int ii,int av){
    if(S.phase!=ARMED) return 0;
    if(!hg_us(si)||ii<0||ii>S.max_i||av<0||av>30) return fault(BAD_CAMERA);
    if(S.params<SAI) S.min_av=S.max_av=av;
    if(av<S.min_av||av>S.max_av) return fault(BAD_CAMERA);
    S.si=si; S.ii=ii; S.av=av;
    S.ramp=S.target=actual(); S.interval=interval_for(S.ramp);
    S.low=ev(slowest(S.interval),S.max_i,S.min_av); S.high=ev(0,0,S.max_av);
    if(si>slowest(S.interval)) return fault(UNSAFE_FIRST);
    S.phase=READY;
    return 1;
}
/* A single outstanding command. The caller has applied/read back the plan.
 * Never catch up with a burst when the camera or card falls behind. */
int hg_claim(uint32_t t,int si,int ii,int av,int manual){
    if(S.phase!=READY) return 0;
    int status=hg_check_time(t);
    if(status!=1) return status;
    if(t<S.due) return 0;
    if(!manual||si!=S.si||ii!=S.ii||av!=S.av) return fault(BAD_READBACK);
    if(S.ticket==INT32_MAX) return fault(IO_ERROR);
    S.stamp=t; S.phase=PENDING;
    return ++S.ticket;
}
static int completion(uint32_t ticket){
    if(S.phase!=PENDING) return 0;
    if(ticket==S.ticket) return 1;
    if(ticket&&ticket<S.ticket) return 0;
    return fault(WRONG_FRAME);
}
int hg_capture_failed(uint32_t ticket){
    int status=completion(ticket);
    return status==1?fault(IO_ERROR):status;
}
static double mean(const double *v,int n){
    double s=0; for(int j=0;j<n;j++) s+=v[j]; return s/n;
}
static double ref_ev(double x){
    return S.night_ref+(S.day_ref-S.night_ref)*clamp((x+2)/12,0,1);
}
/* VIEW tvInsideArray trims chronological ends of the slope array, not sorted values.
 * History retains 480 s. Once the scene window shrinks, old samples stay discarded. */
static double slope(uint32_t t,double scene,int window,double dt){
    int k=0;
    while(k<S.n && t-S.time[k]>=480000) k++;
    if(k){
        for(int j=k;j<S.n;j++){
            S.time[j-k]=S.time[j]; S.err[j-k]=S.err[j]; S.rates[j-k]=S.rates[j];
            S.scene[j-k]=S.scene[j];
        }
        S.n-=k;
        if(S.ns>S.n) S.ns=S.n;
    }
    S.time[S.n]=t; S.scene[S.n]=scene; S.n++; S.ns++;
    while(S.ns>1 && t-S.time[S.n-S.ns]>=(uint32_t)window*1000) S.ns--;
    int edges=S.ns-1;
    if(edges<1)return 0;
    double trim_raw=dt>0?(window/dt)*.2:1;
    int trim=(int)trim_raw+(trim_raw>(int)trim_raw);
    if(2*trim>=edges){ trim=edges/2-2; if(trim<1)trim=0; }
    double sum=0;
    for(int j=S.n-edges+trim;j<S.n-trim;j++)
        sum+=(S.scene[j]-S.scene[j-1])*(1000.0/(S.time[j]-S.time[j-1]));
    return sum/(edges-2*trim);
}
static void protect(double b254,double b255,int up,int first){
    int last=up?3:5;
    if(S.nh<last) S.nh++;
    if(S.nh>last) S.nh=last;
    for(int j=S.nh-1;j>0;j--) S.hi[j]=S.hi[j-1];
    S.hi[0]=b255+b254/2;
    double a[5];
    for(int j=0;j<S.nh;j++){
        int k=j; while(k>0 && a[k-1]>S.hi[j]){a[k]=a[k-1];k--;}
        a[k]=S.hi[j];
    }
    double hi=S.nh>2?mean(a+1,S.nh-2):mean(a,S.nh);
    if(first) S.high_ref=hi>2?hi:2;
    double step=0;
    if(hi>S.high_ref*2 && b255>S.high_ref && S.protection<1) step=.333;
    else if(hi<S.high_ref/2 && S.protection>.3) step=-.333;
    S.protection=(int)((S.protection+step)*1000+.5)/1000.0;
    S.offset-=step; S.ramp+=step;
}
/* Direct port of VIEW calculate_TLPAuto. Inputs are continuous ramp EV and
 * the image luminance. Bins use the VIEW sum=256 convention. */
static void control(double lum,double b254,double b255){
    double x=S.ramp;
    int up=S.direction>0, seconds=up?300:480;
    int first=S.n==0;
    double dt=first?0:(S.stamp-S.prev)/1000.0;
    if(first){
        double r=clamp((10-x)/12,0,1);
        S.night_ref=lum*r+S.night*(1-r); S.day_ref=lum*(1-r);
        S.offset=lum-ref_ev(x);
    }
    S.lum=lum;
    double d=slope(S.stamp,x+lum,seconds,dt)*seconds;
    S.target=clamp(x+(lum-(ref_ev(x)+S.offset)),S.low,S.high);
    double e=S.target-x;
    S.err[S.n-1]=e;
    double velocity=(e*(up?.9:1.1)+mean(S.err,S.n)*(up?.4:.6)+d*(up?.6:.4))*(3600.0/seconds);
    S.rates[S.n-1]=velocity; S.direction=mean(S.rates,S.n);
    if(absd(velocity)<.4) velocity=0;
    velocity=clamp(velocity,-30,30);
    if((velocity>3 && S.direction<-.5)||(velocity< -3 && S.direction>.5)) velocity=0;
    S.rate=velocity; S.ramp+=velocity/3600*dt;
    if(S.guard) protect(b254,b255,up,first);
    S.prev=S.stamp;
}
/* Adapted from Timelapse+ VIEW v1.8.48 camera.setEv. Move one third of
 * a stop per step. Balanced modes skip the last control when possible,
 * including across frames. If only one is available, clear and retry. */
enum Adjustment { NONE, SH, AP, IS };
static int adjust(int darker,int lim){
    int last=S.last_adjusted, moved=NONE;
    if(darker){
        if(S.si<lim && last!=SH){ S.si++; moved=SH; }
        else if(S.av>S.min_av && last!=AP){ S.av--; moved=AP; }
        else if(S.ii<S.max_i && last!=IS){ S.ii++; moved=IS; }
    }else{
        if(S.ii>0 && last!=IS){ S.ii--; moved=IS; }
        else if(S.av<S.max_av && last!=AP){ S.av++; moved=AP; }
        else if(S.si>0 && last!=SH){ S.si--; moved=SH; }
    }
    if(S.params==SI_BALANCED||S.params==SAI_BALANCED) S.last_adjusted=moved;
    /* If the last control was skipped, retry once with that skip cleared. */
    return moved!=NONE || last!=NONE;
}
static void plan_next(void){
    int lim=slowest(S.interval);
    S.low=ev(lim,S.max_i,S.min_av);
    S.limited=S.ramp<S.low || S.ramp>S.high;
    if(S.si>lim){
        if(S.params==SI) S.ii=(int)clamp(S.ii+S.si-lim,0,S.max_i);
        S.si=lim;
    }
    while(S.ramp<actual()-.25 && adjust(1,lim)) {}
    while(S.ramp>actual()+.25 && adjust(0,lim)) {}
}
static int advance_frame(void){
    S.count++;
    if(S.count==S.goal){S.phase=DONE;return 1;}
    /* Set the next start on the just-exposed frame's interval, then
       constrain the next exposure with its own interval. */
    S.due=S.stamp+S.interval;
    S.interval=interval_for(S.ramp);
    plan_next();
    S.phase=READY; return 1;
}
int hg_observe(uint32_t ticket,double lum,double b254,double b255){
    int status=completion(ticket);
    if(status!=1) return status;
    if(!(lum>=-8 && lum<=7 && b254>=0 && b255>=0 && b254+b255<=256.000001))
        return fault(BAD_METER);
    control(lum,b254,b255);
    S.consecutive_misses=0;
    return advance_frame();
}
int hg_hold_meter(uint32_t ticket){
    int status=completion(ticket);
    if(status!=1) return status;
    S.missed_meters++;
    if(++S.consecutive_misses>MISSING_METER_LIMIT){
        S.count++;
        return fault(METER_UNAVAILABLE);
    }
    S.rate=0;
    return advance_frame();
}
uint32_t *hg_bins(void){return S.hist;}
int hg_meter(uint32_t ticket){
    int status=completion(ticket);
    if(status!=1) return status;
    uint32_t total=0,peak=0,sum=0,n=0;
    for(int j=0;j<256;j++){
        uint32_t h=S.hist[j];
        if(h>100000000u-total) return fault(BAD_METER);
        total+=h; if(h>peak)peak=h;
    }
    if(!total)return fault(BAD_METER);
    double lum=0;
    for(unsigned j=0;j<256;j++){
        uint32_t h=S.hist[j]; sum+=h;
        if(sum<total/2 || !h) continue;
        lum+=pixel_ev(j)*h; n+=h;
    }
    /* Match jpeg-lum's integer histogram compression; protect small previews. */
    double denom=(peak/16)?(double)(peak/16):1.0;
    double a=0,b=0,c=0;
    for(int j=0;j<256;j++){
        double v=(uint32_t)(S.hist[j]*16.0/denom);
        c+=v; if(j==254)a=v; if(j==255)b=v;
    }
    if(!n||!c)return fault(BAD_METER);
    return hg_observe(ticket,lum/n,a/(c/256),b/(c/256));
}
double hg_get(int f){
    switch(f){
    case PHASE:return S.phase; case ERROR_CODE:return S.error;
    case COUNT:return S.count; case GOAL:return S.goal;
    case SHUTTER:return S.si; case ISO:return S.ii; case APERTURE3:return S.av;
    case DUE:return S.due; case INTERVAL:return S.interval;
    case RAMP:return S.ramp; case ACTUAL:return actual(); case TARGET:return S.target;
    case RATE:return S.rate; case PROTECT:return S.protection; case LUMINANCE:return S.lum;
    case MIN_EV:return S.low; case MAX_EV:return S.high; case LIMITED:return S.limited;
    case GAP:return S.pad; case HISTORY:return S.n; case OFFSET:return S.offset;
    case WAIT_LIMIT:return WAIT_MS;
    case SHUTTER_CAP_US:return S.shutter_cap; case SKIPPED_METERS:return S.missed_meters;
    case TREND:return S.direction>.5?1:S.direction<-.5?-1:0;
    default:return -1;
    }
}
