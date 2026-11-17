// D3DX compatibility tests execute the real guest stdcall wrappers.
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>
#include "../../shims/shim.h"

uint8_t* recomp_mem;
namespace shim {
bool g_trace=false;
static auto& functions(){static std::map<std::string,recomp_fn> f;return f;}
void register_shim(const char*,const char* name,uint16_t,recomp_fn fn){functions()[name]=fn;}
void trace_call(const char*,uint32_t,const Args&,uint32_t){}
}
namespace {
using V3=std::array<float,3>;using V4=std::array<float,4>;using M4=std::array<float,16>;
constexpr uint32_t OUT=0x1000,A=0x2000,B=0x3000,C=0x4000,D=0x5000,E=0x6000,F=0x7000;
constexpr float PI=3.14159265358979323846f;
uint32_t bits(float f){uint32_t b;std::memcpy(&b,&f,4);return b;}
template<class T>void put(uint32_t p,const T& v){std::memcpy(rt::host_ptr(p),v.data(),sizeof v);}
template<class T>T get(uint32_t p){T v;std::memcpy(v.data(),rt::host_ptr(p),sizeof v);return v;}
bool close(float a,float b,float eps=2e-4f){return std::fabs(a-b)<=eps*std::max({1.0f,std::fabs(a),std::fabs(b)});}
template<class T>void same(const T& a,const T& b,float eps=2e-4f){for(unsigned i=0;i<a.size();i++)if(!close(a[i],b[i],eps)){std::fprintf(stderr,"lane%u got%g expected%g\n",i,a[i],b[i]);std::abort();}}
M4 identity(){M4 m{};m[0]=m[5]=m[10]=m[15]=1;return m;}
M4 ref_mul(const M4& a,const M4& b){M4 r{};for(unsigned i=0;i<4;i++)for(unsigned j=0;j<4;j++){double v=0;for(unsigned k=0;k<4;k++)v+=double(a[4*i+k])*b[4*k+j];r[4*i+j]=float(v);}return r;}
uint32_t call(const char* name,std::initializer_list<uint32_t> args,X86* state=nullptr){
    X86 local{};X86* c=state?state:&local;c->esp=0xf000;wr32(c->esp,0xdeadbeef);
    unsigned i=0;for(uint32_t v:args)wr32(c->esp+4+4*i++,v);
    auto it=shim::functions().find(name);assert(it!=shim::functions().end());it->second(c);
    assert(c->esp==0xf004+4*args.size());return c->eax;
}
V3 point(const V3& p,const M4& m){put(A,p);put(B,m);assert(call("D3DXVec3TransformCoord",{OUT,A,B})==OUT);return get<V3>(OUT);}
M4 rotation(const V4& q){put(A,q);call("D3DXMatrixRotationQuaternion",{OUT,A});return get<M4>(OUT);}
uint32_t seed=0xF7200191;float rnd(){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return float(int32_t(seed))/2147483648.0f;}
V4 normalized(V4 q){float n=0;for(float x:q)n+=x*x;n=std::sqrt(n);for(float& x:q)x/=n;return q;}
void matrices(){
    assert(call("D3DXMatrixIdentity",{OUT})==OUT);same(get<M4>(OUT),identity());
    assert(call("D3DXMatrixTransformation",{OUT,0,0,0,0,0,0})==OUT);same(get<M4>(OUT),identity());
    call("D3DXMatrixScaling",{OUT,bits(2),bits(3),bits(4)});const M4 scale=get<M4>(OUT);
    call("D3DXMatrixTranslation",{OUT,bits(5),bits(6),bits(7)});const M4 tr=get<M4>(OUT);
    put(A,scale);put(B,tr);assert(call("D3DXMatrixMultiply",{A,A,B})==A);same(get<M4>(A),ref_mul(scale,tr));
    same(point({1,2,3},get<M4>(A)),V3{7,12,19});
    put(A,scale);put(B,tr);assert(call("D3DXMatrixMultiply",{B,A,B})==B);same(get<M4>(B),ref_mul(scale,tr));
    M4 m=ref_mul(scale,tr);put(A,m);call("D3DXMatrixTranspose",{A,A});M4 mt{};for(unsigned i=0;i<4;i++)for(unsigned j=0;j<4;j++)mt[4*i+j]=m[4*j+i];same(get<M4>(A),mt);
    const char* names[]={"D3DXMatrixRotationX","D3DXMatrixRotationY","D3DXMatrixRotationZ"};
    const V3 axes[]={{1,0,0},{0,1,0},{0,0,1}};
    for(unsigned i=0;i<3;i++){
        call(names[i],{OUT,bits(PI/2)});M4 r=get<M4>(OUT);put(A,axes[i]);call("D3DXMatrixRotationAxis",{OUT,A,bits(PI/2)});same(get<M4>(OUT),r);
        if(i==0)same(point({0,1,0},r),V3{0,0,1});if(i==1)same(point({1,0,0},r),V3{0,0,-1});if(i==2)same(point({1,0,0},r),V3{0,1,0});
    }
    for(unsigned n=0;n<500;n++){
        const V4 q=normalized({rnd(),rnd(),rnd(),rnd()});M4 r=rotation(q);
        const V3 s{0.2f+std::fabs(rnd())*4,0.2f+std::fabs(rnd())*4,0.2f+std::fabs(rnd())*4};
        for(unsigned i=0;i<3;i++)for(unsigned j=0;j<4;j++)r[4*i+j]*=s[i];
        r[12]=rnd()*20;r[13]=rnd()*20;r[14]=rnd()*20;
        put(A,r);X86 state{};state.ftop=3;call("D3DXMatrixDeterminant",{A},&state);
        assert(state.ftop==2);assert(close(float(state.st[state.ftop]),s[0]*s[1]*s[2],4e-4f));
        assert(call("D3DXMatrixInverse",{A,C,A})==A);const M4 inv=get<M4>(A);
        same(ref_mul(r,inv),identity(),1e-3f);same(ref_mul(inv,r),identity(),1e-3f);assert(close(rdf32(C),s[0]*s[1]*s[2],4e-4f));
    }
    M4 singular{};put(A,singular);put(OUT,scale);wrf32(C,123);
    assert(!call("D3DXMatrixInverse",{OUT,C,A}));same(get<M4>(OUT),scale);assert(rdf32(C)==123);
    put(A,V3{1,2,3});put(B,V3{2,3,4});put(C,V3{4,5,6});put(D,V4{0,0,std::sin(PI/4),std::cos(PI/4)});put(E,V3{7,8,9});
    call("D3DXMatrixTransformation",{OUT,A,0,B,C,D,E});same(point({2,4,6},get<M4>(OUT)),V3{8,12,24});
    // A rotated scaling frame swaps the X/Y scale axes (independent geometric check).
    put(A,V4{0,0,std::sin(PI/4),std::cos(PI/4)});put(B,V3{2,3,4});
    call("D3DXMatrixTransformation",{OUT,0,A,B,0,0,0});same(point({1,2,3},get<M4>(OUT)),V3{3,4,12});
    call("D3DXMatrixOrthoOffCenterLH",{OUT,bits(-2),bits(6),bits(-3),bits(5),bits(2),bits(10)});m=get<M4>(OUT);
    same(point({-2,-3,2},m),V3{-1,-1,0});same(point({6,5,10},m),V3{1,1,1});
    call("D3DXMatrixPerspectiveOffCenterLH",{OUT,bits(-2),bits(6),bits(-3),bits(5),bits(2),bits(10)});m=get<M4>(OUT);
    same(point({-2,-3,2},m),V3{-1,-1,0});same(point({6,5,2},m),V3{1,1,0});assert(close(point({0,0,10},m)[2],1));
}
void quaternions(){
    const V4 one{0,0,0,1},z{0,0,std::sin(PI/4),std::cos(PI/4)};put(A,one);put(B,z);
    call("D3DXQuaternionSlerp",{OUT,A,B,bits(.5f)});same(get<V4>(OUT),V4{0,0,std::sin(PI/8),std::cos(PI/8)});
    call("D3DXQuaternionSlerp",{OUT,A,B,bits(0)});same(get<V4>(OUT),one);call("D3DXQuaternionSlerp",{OUT,A,B,bits(1)});same(get<V4>(OUT),z);
    put(B,V4{0,0,0,-1});call("D3DXQuaternionSlerp",{OUT,A,B,bits(.5f)});same(get<V4>(OUT),one);
    put(A,one);put(B,one);put(C,z);put(D,z);call("D3DXQuaternionSquad",{OUT,A,B,C,D,bits(0)});same(get<V4>(OUT),one);call("D3DXQuaternionSquad",{OUT,A,B,C,D,bits(1)});same(get<V4>(OUT),z);
    for(unsigned n=0;n<500;n++){
        V4 q1=normalized({rnd(),rnd(),rnd(),rnd()}),q2=normalized({rnd(),rnd(),rnd(),rnd()});
        const M4 m1=rotation(q1),m2=rotation(q2);
        put(A,q1);put(B,q2);call("D3DXQuaternionMultiply",{A,A,B});const M4 result=rotation(get<V4>(A));same(result,ref_mul(m1,m2),5e-4f);
        put(A,m1);call("D3DXQuaternionRotationMatrix",{OUT,A});const auto back=get<V4>(OUT);float d=0;for(unsigned i=0;i<4;i++)d+=q1[i]*back[i];assert(close(std::fabs(d),1));
        const float yaw=rnd()*3,pitch=rnd()*3,roll=rnd()*3;
        call("D3DXMatrixRotationZ",{OUT,bits(roll)});M4 expected=get<M4>(OUT);call("D3DXMatrixRotationX",{OUT,bits(pitch)});expected=ref_mul(expected,get<M4>(OUT));call("D3DXMatrixRotationY",{OUT,bits(yaw)});expected=ref_mul(expected,get<M4>(OUT));
        call("D3DXQuaternionRotationYawPitchRoll",{OUT,bits(yaw),bits(pitch),bits(roll)});same(rotation(get<V4>(OUT)),expected,5e-4f);
    }
    for(const V4& q:{V4{1,0,0,0},V4{0,1,0,0},V4{0,0,1,0}}){const M4 m=rotation(q);put(A,m);call("D3DXQuaternionRotationMatrix",{OUT,A});same(rotation(get<V4>(OUT)),m);}
    put(A,V4{0,2,0,2});call("D3DXQuaternionNormalize",{A,A});same(get<V4>(A),V4{0,std::sqrt(.5f),0,std::sqrt(.5f)});
}
void planes_vectors(){
    put(A,V3{0,0,2});put(B,V3{1,0,2});put(C,V3{0,1,2});call("D3DXPlaneFromPoints",{OUT,A,B,C});same(get<V4>(OUT),V4{0,0,1,-2});
    put(A,V3{2,0,0});put(B,V3{2,0,0});call("D3DXPlaneFromPointNormal",{OUT,A,B});same(get<V4>(OUT),V4{2,0,0,-4});
    put(A,V4{2,0,0,-4});call("D3DXPlaneNormalize",{A,A});same(get<V4>(A),V4{1,0,0,-2});
    put(A,V4{0,0,0,5});call("D3DXPlaneNormalize",{OUT,A});same(get<V4>(OUT),V4{});
    put(A,V4{0,0,1,-2});put(B,V3{1,2,0});put(C,V3{1,2,4});call("D3DXPlaneIntersectLine",{OUT,A,B,C});same(get<V3>(OUT),V3{1,2,2});
    put(C,V3{4,5,0});put(OUT,V3{11,22,33});assert(!call("D3DXPlaneIntersectLine",{OUT,A,B,C}));same(get<V3>(OUT),V3{11,22,33});
    M4 m=identity();m[0]=2;m[5]=3;m[10]=4;m[12]=5;m[13]=6;m[14]=7;
    put(A,V4{1,2,3,2});put(B,m);call("D3DXVec4Transform",{A,A,B});same(get<V4>(A),V4{12,18,26,2});
    put(A,V3{1,2,3});call("D3DXVec3TransformNormal",{A,A,B});same(get<V3>(A),V3{2,6,12});
    put(A,m);call("D3DXMatrixInverse",{OUT,0,A});M4 inv=get<M4>(OUT),it{};for(unsigned i=0;i<4;i++)for(unsigned j=0;j<4;j++)it[4*i+j]=inv[4*j+i];
    put(A,V4{0,0,1,-2});put(B,it);call("D3DXPlaneTransform",{A,A,B});auto p=get<V4>(A);
    for(const V3& input:{V3{1,2,2},V3{3,4,2},V3{0,0,2}}){const V3 v=point(input,m);assert(close(p[0]*v[0]+p[1]*v[1]+p[2]*v[2]+p[3],0));}
}
}
int main(){std::vector<uint8_t> memory(1<<20);recomp_mem=memory.data();matrices();quaternions();planes_vectors();std::puts("D3DX math passed: stdcall/float/x87 ABI, in-place aliases, 500 inverses, 500 quaternion composition/roundtrips, projections, transformation centers, planes/vectors");}
