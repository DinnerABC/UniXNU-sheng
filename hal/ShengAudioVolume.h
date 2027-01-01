/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef SHENG_AUDIO_VOLUME_H
#define SHENG_AUDIO_VOLUME_H
#include <math.h>
#include <stdint.h>
/* Xiaomi ODM music speaker curve, normalized from positive indices 1..150.
 * Preserve the existing HAL maximum 0 dB; the stock last point is -0.3 dB.
 * Zero scalar remains exact mute, independent of this finite reporting floor. */
static const float sheng_volume_index[]={1,5,10,20,30,40,50,60,70,80,90,100,110,120,130,140,150};
static const float sheng_volume_db[]={-72,-65,-60,-49,-39,-33.5f,-29,-25.4f,-22.3f,-19.2f,-16,-12.8f,-10.3f,-7.8f,-5.3f,-2.8f,0};
#define SHENG_VOLUME_MIN_DB (-72.0f)
static inline float sheng_volume_to_db(float v) {
    if(!isfinite(v)||v<=0)return SHENG_VOLUME_MIN_DB;
    if(v>=1)return 0;
    float x=1+149*v;
    for(unsigned i=1;i<sizeof(sheng_volume_index)/sizeof(float);i++)
        if(x<=sheng_volume_index[i])return sheng_volume_db[i-1]+(sheng_volume_db[i]-sheng_volume_db[i-1])*(x-sheng_volume_index[i-1])/(sheng_volume_index[i]-sheng_volume_index[i-1]);
    return 0;
}
static inline float sheng_volume_to_scalar(float db) {
    if(!isfinite(db)||db<=SHENG_VOLUME_MIN_DB)return 0;
    if(db>=0)return 1;
    for(unsigned i=1;i<sizeof(sheng_volume_db)/sizeof(float);i++)
        if(db<=sheng_volume_db[i])return (sheng_volume_index[i-1]+(sheng_volume_index[i]-sheng_volume_index[i-1])*(db-sheng_volume_db[i-1])/(sheng_volume_db[i]-sheng_volume_db[i-1])-1)/149;
    return 1;
}
static inline uint32_t sheng_audio_hash(uint32_t x) {x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;return x^(x>>16);}
/* TPDF dither before the 16-bit shared ring conversion. Silence stays exact zero;
 * no mutable PRNG shared between CoreAudio's independent IO contexts. */
static inline int16_t sheng_audio_quantize(float mixed,uint32_t seed,int dither) {
    if(!isfinite(mixed))return 0;
    float scaled=mixed*32767.0f;
    if(dither)scaled+=((float)(sheng_audio_hash(seed)&65535)-(float)(sheng_audio_hash(seed^0xa3c59ac3u)&65535))/65536.0f;
    if(scaled>=32767)return 32767;
    if(scaled<=-32768)return -32768;
    return (int16_t)(scaled>=0?scaled+0.5f:scaled-0.5f);
}
#endif
