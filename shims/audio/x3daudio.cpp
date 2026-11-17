// X3DAudio 1.7 uses cdecl. Marshal the guest's 32-bit pointers to the pinned
// FAudio spatializer; native structs contain 64-bit pointers and cannot alias it.
// Microsoft layouts: learn.microsoft.com/windows/win32/api/x3daudio/
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>
#include "../shim.h"
#include "../../third_party/faudio/F3DAudio.h"

extern "C" uint8_t F3DAudioCheckCalculateParams(const F3DAUDIO_HANDLE,
    const F3DAUDIO_LISTENER*,const F3DAUDIO_EMITTER*,uint32_t,F3DAUDIO_DSP_SETTINGS*);
namespace x3d {
constexpr uint32_t INVALID=0x80070057u;
struct BadInput {};
bool span(uint32_t p,uint64_t size) {
    if(!p || uint64_t(p)+size>(uint64_t(1)<<32))return false;
    for(uint64_t at=p,end=uint64_t(p)+size;at<end;) {
        const auto region=rt::vm_query(uint32_t(at));const uint64_t next=uint64_t(region.base)+region.size;
        if(region.free || !region.committed || next<=at)return false;at=std::min(next,end);
    }
    return true;
}
void need(uint32_t p,uint64_t size) {if(!span(p,size))throw BadInput{};}
float f32(uint32_t bits) {float v;std::memcpy(&v,&bits,4);return v;}
float number(uint32_t p) {const float v=f32(rd32(p));if(!std::isfinite(v))throw BadInput{};return v;}
void put(uint32_t p,float value) {uint32_t bits;std::memcpy(&bits,&value,4);wr32(p,bits);}
F3DAUDIO_VECTOR vector(uint32_t p) {need(p,12);return {number(p),number(p+4),number(p+8)};}
F3DAUDIO_VECTOR add(F3DAUDIO_VECTOR a,F3DAUDIO_VECTOR b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
F3DAUDIO_VECTOR sub(F3DAUDIO_VECTOR a,F3DAUDIO_VECTOR b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
F3DAUDIO_VECTOR scale(F3DAUDIO_VECTOR a,float n){return {a.x*n,a.y*n,a.z*n};}
float length(F3DAUDIO_VECTOR a){return std::sqrt(a.x*a.x+a.y*a.y+a.z*a.z);}
F3DAUDIO_VECTOR cross(F3DAUDIO_VECTOR a,F3DAUDIO_VECTOR b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
void cone(uint32_t p,F3DAUDIO_CONE& native) {
    need(p,32);float values[8];for(unsigned i=0;i<8;++i)values[i]=number(p+i*4);
    static_assert(sizeof(native)==32);std::memcpy(&native,values,32);
}
struct Curve {
    alignas(8) F3DAUDIO_DISTANCE_CURVE native{};
    std::vector<F3DAUDIO_DISTANCE_CURVE_POINT> points;
    F3DAUDIO_DISTANCE_CURVE* read(uint32_t p) {
        if(!p)return nullptr;need(p,8);
        const uint32_t start=rd32(p),count=rd32(p+4);
        if(count<2 || count>4096)throw BadInput{};
        need(start,uint64_t(count)*8);points.resize(count);
        for(uint32_t i=0;i<count;++i)points[i]={number(start+i*8),number(start+i*8+4)};
        native.pPoints=points.data();native.PointCount=count;return &native;
    }
};
void invalid(const char* operation) {
    static std::atomic<unsigned> count{0};
    if(count++<8)rt::log("X3DAudio%s: invalid or non-finite guest arguments; outputs left untouched",operation);
}
uint32_t initialize(const shim::Args& a) {
    if(!span(a[2],20) || !std::isfinite(f32(a[1]))){invalid("Initialize");return INVALID;}
    alignas(4) F3DAUDIO_HANDLE handle{};
    const uint32_t result=F3DAudioInitialize8(a[0],f32(a[1]),handle);
    if(result){invalid("Initialize");return INVALID;}
    std::memcpy(rt::host_ptr(a[2]),handle,20);return 0;
}
uint32_t calculate(const shim::Args& a) {
    try {
        const uint32_t instance=a[0],listener=a[1],emitter=a[2],flags=a[3],settings=a[4];
        need(instance,20);need(listener,52);need(emitter,100);need(settings,48);
        if(flags&~0x0003007Fu)throw BadInput{};
        alignas(4) F3DAUDIO_HANDLE handle{};
        // Revalidate the opaque handle before native code uses speaker count
        // and LF-channel indices from it to index host buffers.
        if(F3DAudioInitialize8(rd32(instance),number(instance+12),handle) ||
           std::memcmp(handle,rt::host_ptr(instance),20))throw BadInput{};
        alignas(8) F3DAUDIO_LISTENER l{};alignas(8) F3DAUDIO_EMITTER e{};
        alignas(4) F3DAUDIO_CONE listener_cone{},emitter_cone{};
        l.OrientFront=vector(listener);l.OrientTop=vector(listener+12);
        l.Position=vector(listener+24);l.Velocity=vector(listener+36);
        if(rd32(listener+48)){cone(rd32(listener+48),listener_cone);l.pCone=&listener_cone;}
        e.OrientFront=vector(emitter+4);e.OrientTop=vector(emitter+16);
        e.Position=vector(emitter+28);e.Velocity=vector(emitter+40);
        if(rd32(emitter)){cone(rd32(emitter),emitter_cone);e.pCone=&emitter_cone;}
        e.InnerRadius=number(emitter+52);e.InnerRadiusAngle=number(emitter+56);
        e.ChannelCount=rd32(emitter+60);e.ChannelRadius=number(emitter+64);
        e.CurveDistanceScaler=number(emitter+92);e.DopplerScaler=number(emitter+96);
        const uint32_t source=rd32(settings+8),destination=rd32(settings+12);
        if(!source || source>64 || !destination || destination>8 || source!=e.ChannelCount)throw BadInput{};
        std::vector<float> azimuths;
        if(const uint32_t p=rd32(emitter+68)) {
            need(p,uint64_t(source)*4);azimuths.resize(source);
            for(uint32_t i=0;i<source;++i)azimuths[i]=number(p+i*4);
            e.pChannelAzimuths=azimuths.data();
        }
        std::array<Curve,5> curves;
        e.pVolumeCurve=curves[0].read(rd32(emitter+72));e.pLFECurve=curves[1].read(rd32(emitter+76));
        e.pLPFDirectCurve=curves[2].read(rd32(emitter+80));e.pLPFReverbCurve=curves[3].read(rd32(emitter+84));
        e.pReverbCurve=curves[4].read(rd32(emitter+88));
        const uint32_t matrix_guest=rd32(settings),delay_guest=rd32(settings+4);
        std::vector<float> matrix,delay;
        alignas(8) F3DAUDIO_DSP_SETTINGS dsp{};
        dsp.SrcChannelCount=source;dsp.DstChannelCount=destination;
        if(flags&F3DAUDIO_CALCULATE_MATRIX) {
            need(matrix_guest,uint64_t(source)*destination*4);matrix.resize(size_t(source)*destination);
            dsp.pMatrixCoefficients=matrix.data();
        }
        if(flags&F3DAUDIO_CALCULATE_DELAY) {
            if(destination!=2 || rd32(instance)!=SPEAKER_STEREO)throw BadInput{};
            need(delay_guest,8);delay.resize(2);dsp.pDelayTimes=delay.data();
        }
        if(!F3DAudioCheckCalculateParams(handle,&l,&e,flags,&dsp))throw BadInput{};
        F3DAudioCalculate(handle,&l,&e,flags&~F3DAUDIO_CALCULATE_DELAY,&dsp);
        if(flags&F3DAUDIO_CALCULATE_DELAY) {
            // Upstream F3DAudio omits delay. Approximate stereo ear arrival
            // differences geometrically (0.3 world-unit ear spacing), in ms.
            const auto right=cross(l.OrientTop,l.OrientFront);
            const float left=length(sub(e.Position,sub(l.Position,scale(right,.15f))));
            const float right_distance=length(sub(e.Position,add(l.Position,scale(right,.15f))));
            const float earliest=std::min(left,right_distance),speed=number(instance+12);
            delay[0]=(left-earliest)/speed*1000.0f;delay[1]=(right_distance-earliest)/speed*1000.0f;
        }
        const float results[]={dsp.LPFDirectCoefficient,dsp.LPFReverbCoefficient,dsp.ReverbLevel,dsp.DopplerFactor,
            dsp.EmitterToListenerAngle,dsp.EmitterToListenerDistance,dsp.EmitterVelocityComponent,dsp.ListenerVelocityComponent};
        for(float value:results)if(!std::isfinite(value))throw BadInput{};
        for(float value:matrix)if(!std::isfinite(value))throw BadInput{};
        for(float value:delay)if(!std::isfinite(value))throw BadInput{};
        for(uint32_t i=0;i<matrix.size();++i)put(matrix_guest+i*4,matrix[i]);
        for(uint32_t i=0;i<delay.size();++i)put(delay_guest+i*4,delay[i]);
        if(flags&F3DAUDIO_CALCULATE_LPF_DIRECT)put(settings+16,dsp.LPFDirectCoefficient);
        if(flags&F3DAUDIO_CALCULATE_LPF_REVERB)put(settings+20,dsp.LPFReverbCoefficient);
        if(flags&F3DAUDIO_CALCULATE_REVERB)put(settings+24,dsp.ReverbLevel);
        if(flags&F3DAUDIO_CALCULATE_DOPPLER) {
            put(settings+28,dsp.DopplerFactor);put(settings+40,dsp.EmitterVelocityComponent);put(settings+44,dsp.ListenerVelocityComponent);
        }
        if(flags&F3DAUDIO_CALCULATE_EMITTER_ANGLE)put(settings+32,dsp.EmitterToListenerAngle);
        put(settings+36,dsp.EmitterToListenerDistance);
        return 0;
    }catch(const BadInput&){invalid("Calculate");return 0;}
}
} // namespace x3d

CDECL(x3daudio1_7,X3DAudioInitialize){return x3d::initialize(a);}
CDECL(x3daudio1_7,X3DAudioCalculate){return x3d::calculate(a);}
