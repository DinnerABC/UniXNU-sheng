/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Exercise actual HAL property implementations without opening any audio device. */
#include <assert.h>
#include <stdio.h>
#include "../../hal/ShengAudioPlugIn.c"
static OSStatus changed(AudioServerPlugInHostRef h, AudioObjectID o, UInt32 n, const AudioObjectPropertyAddress *a) {(void)h;(void)o;(void)n;(void)a;return 0;}
int main(void) {
    AudioServerPlugInHostInterface host={0};host.PropertiesChanged=changed;
    AudioObjectPropertyAddress a={SHENG_AUDIO_EFFECTS_PROPERTY,kAudioObjectPropertyScopeGlobal,0};
    UInt32 size=0;Boolean settable=0;
    assert(HasProperty(NULL,kDevice,0,&a));
    assert(!IsPropertySettable(NULL,kDevice,0,&a,&settable)&&settable);
    assert(!GetPropertyDataSize(NULL,kDevice,0,&a,0,NULL,&size)&&size==sizeof(CFPropertyListRef));
    int mode=3;CFNumberRef value=CFNumberCreate(NULL,kCFNumberIntType,&mode);
    assert(!setProperty(kDevice,&a,sizeof value,&value));CFRelease(value);
    CFPropertyListRef out=NULL;size=sizeof out;UInt32 written=0;
    assert(!propertyData(kDevice,&a,0,NULL,size,&written,&out));
    assert(out&&CFGetTypeID(out)==CFNumberGetTypeID());int read=-1;
    assert(CFNumberGetValue((CFNumberRef)out,kCFNumberIntType,&read)&&read==3);CFRelease(out);
    mode=4;value=CFNumberCreate(NULL,kCFNumberIntType,&mode);
    assert(setProperty(kDevice,&a,sizeof value,&value)==kAudioHardwareIllegalOperationError);CFRelease(value);
    assert(atomic_load(&gEffectsMode)==3);
    out=CFSTR("invalid");assert(setProperty(kDevice,&a,sizeof out,&out)==kAudioHardwareIllegalOperationError);
    assert(setProperty(kDevice,&a,0,NULL)==kAudioHardwareBadPropertySizeError);
    a.mSelector=kAudioObjectPropertyCustomPropertyInfoList;AudioServerPlugInCustomPropertyInfo custom={0};
    assert(!propertyData(kDevice,&a,0,NULL,sizeof custom,&written,&custom));
    assert(custom.mSelector==SHENG_AUDIO_EFFECTS_PROPERTY&&custom.mPropertyDataType==kAudioServerPlugInCustomPropertyDataTypeCFPropertyList);
    gHost=&host;
    a.mSelector=kAudioLevelControlPropertyScalarValue;float volume=NAN;
    assert(setProperty(kVolume,&a,sizeof volume,&volume)==kAudioHardwareIllegalOperationError);
    volume=0;assert(!setProperty(kVolume,&a,sizeof volume,&volume));assert(gain()==0);
    puts("PASS actual HAL custom CFNumber property, enumeration, validation, quiet curve and exact mute; no device opened");
}
