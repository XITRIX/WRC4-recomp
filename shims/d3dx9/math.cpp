// Portable D3DX9 mathematics. D3DX uses row vectors and row-major matrices.
// Public contracts: Microsoft Direct3D 9 Math Functions documentation.
// All inputs are copied before writing outputs so the documented in-place forms
// work, and guest float values are decoded from x86 stdcall stack slots.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "../shim.h"

using namespace shim;

namespace {
using V3 = std::array<float, 3>;
using V4 = std::array<float, 4>;
using M4 = std::array<float, 16>;

template <class T> T load(uint32_t p) { T value{}; if (p) std::memcpy(value.data(), rt::host_ptr(p), sizeof value); return value; }
template <class T> uint32_t store(uint32_t p, const T& value) { if (p) std::memcpy(rt::host_ptr(p), value.data(), sizeof value); return p; }
float scalar(uint32_t bits) { float value; std::memcpy(&value, &bits, 4); return value; }
M4 identity() { M4 m{}; m[0] = m[5] = m[10] = m[15] = 1; return m; }
M4 multiply(const M4& a, const M4& b) {
    M4 r{};
    for (unsigned i=0;i<4;i++) for (unsigned j=0;j<4;j++)
        for (unsigned k=0;k<4;k++) r[4*i+j] += a[4*i+k]*b[4*k+j];
    return r;
}
M4 transpose(const M4& a) { M4 r{}; for(unsigned i=0;i<4;i++)for(unsigned j=0;j<4;j++)r[4*i+j]=a[4*j+i];return r; }
M4 translation(const V3& v) { M4 m=identity(); for(unsigned i=0;i<3;i++)m[12+i]=v[i];return m; }
M4 scale(const V3& v) { M4 m{}; m[0]=v[0];m[5]=v[1];m[10]=v[2];m[15]=1;return m; }
V3 negate(const V3& v) { return {-v[0],-v[1],-v[2]}; }
float dot3(const V3& a,const V3& b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
V3 sub(const V3& a,const V3& b) { return {a[0]-b[0],a[1]-b[1],a[2]-b[2]}; }
V3 cross(const V3& a,const V3& b) { return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]}; }
V3 normalize3(const V3& v) { const float n=std::sqrt(dot3(v,v));return n?V3{v[0]/n,v[1]/n,v[2]/n}:V3{}; }
V4 transform(const V4& v,const M4& m) { V4 r{};for(unsigned j=0;j<4;j++)for(unsigned k=0;k<4;k++)r[j]+=v[k]*m[4*k+j];return r; }
V3 transform3(const V3& v,const M4& m,bool coordinate) {
#if defined(__clang__)
#pragma clang fp contract(off)
#endif
    // Preserve the public D3DX SSE kernels' single-precision grouping. In
    // particular, normals never evaluate the translation row (even if it has
    // NaN/Inf), and coordinates add translation to the Z product first.
    V4 h{};
    const unsigned lanes=coordinate?4:3;
    for(unsigned j=0;j<lanes;++j) {
        const float xy=v[1]*m[4+j]+v[0]*m[j];
        const float z=v[2]*m[8+j];
        h[j]=xy+(coordinate?z+m[12+j]:z);
    }
    if(!coordinate)return {h[0],h[1],h[2]};
    // The original SSE routine refines RCPPS once. The lifter implements its
    // estimate as 1/w; keep its explicit rounded refinement, including the
    // non-finite/zero-w behavior, rather than silently replacing it with x/w.
    const float reciprocal=1.0f/h[3];
    const float product=reciprocal*h[3];
    const float correction=product*reciprocal;
    const float refined=(reciprocal+reciprocal)-correction;
    return {h[0]*refined,h[1]*refined,h[2]*refined};
}
uint32_t transform3_or_original(X86* c,const Args& a,bool coordinate) {
    static const bool enabled=[] {
        const char* value=std::getenv("WRC4_D3DX_MATH");
        return !value||value[0]!='0';
    }();
    if(enabled&&a[0]&&a[1]&&a[2])
        return store(a[0],transform3(load<V3>(a[1]),load<M4>(a[2]),coordinate));
    // Resolve the raw public export: resolving the overridden import here
    // would recurse. The original DLL remains responsible for fallback cases.
    uint32_t module=rt::guest_module_handle("d3dx9_43.dll");
    if(!module)module=rt::guest_module_handle("d3dx9_42.dll");
    const char* name=coordinate?"D3DXVec3TransformCoord":"D3DXVec3TransformNormal";
    const uint32_t original=module?rt::guest_module_export(module,name,0):0;
    return original?rt::invoke(c,original,{a[0],a[1],a[2]},true):0;
}
V4 quaternion_multiply(const V4& a,const V4& b) {
    // D3DXQuaternionMultiply(out,q1,q2) returns q2*q1.
    return {b[3]*a[0]+b[0]*a[3]+b[1]*a[2]-b[2]*a[1],
            b[3]*a[1]-b[0]*a[2]+b[1]*a[3]+b[2]*a[0],
            b[3]*a[2]+b[0]*a[1]-b[1]*a[0]+b[2]*a[3],
            b[3]*a[3]-b[0]*a[0]-b[1]*a[1]-b[2]*a[2]};
}
V4 quaternion_slerp(const V4& a,V4 b,float t) {
    float d=0;for(unsigned i=0;i<4;i++)d+=a[i]*b[i];
    if(d<0){d=-d;for(float& x:b)x=-x;}
    float x=1-t,y=t;
    if(1-d>0.001f){const float theta=std::acos(std::clamp(d,-1.0f,1.0f)),s=std::sin(theta);x=std::sin((1-t)*theta)/s;y=std::sin(t*theta)/s;}
    V4 r{};for(unsigned i=0;i<4;i++)r[i]=x*a[i]+y*b[i];return r;
}
V4 quaternion_ypr(float yaw,float pitch,float roll) {
    const V4 y{0,std::sin(yaw/2),0,std::cos(yaw/2)},p{std::sin(pitch/2),0,0,std::cos(pitch/2)},r{0,0,std::sin(roll/2),std::cos(roll/2)};
    return quaternion_multiply(quaternion_multiply(r,p),y);
}
M4 rotation_quaternion(const V4& q) {
    const float x=q[0],y=q[1],z=q[2],w=q[3];
    return {1-2*(y*y+z*z),2*(x*y+z*w),2*(x*z-y*w),0,
            2*(x*y-z*w),1-2*(x*x+z*z),2*(y*z+x*w),0,
            2*(x*z+y*w),2*(y*z-x*w),1-2*(x*x+y*y),0,
            0,0,0,1};
}
V4 quaternion_matrix(const M4& m) {
    V4 q{};const float trace=m[0]+m[5]+m[10];
    if(trace>0){const float s=2*std::sqrt(trace+1);q={(m[6]-m[9])/s,(m[8]-m[2])/s,(m[1]-m[4])/s,s/4};}
    else{
        unsigned i=0;if(m[5]>m[0])i=1;if(m[10]>m[4*i+i])i=2;
        const unsigned j=(i+1)%3,k=(i+2)%3;
        const float s=2*std::sqrt(1+m[4*i+i]-m[4*j+j]-m[4*k+k]);
        q[i]=s/4;q[j]=(m[4*i+j]+m[4*j+i])/s;q[k]=(m[4*i+k]+m[4*k+i])/s;q[3]=(m[4*j+k]-m[4*k+j])/s;
    }
    return q;
}
M4 rotation_axis(const V3& axis,float angle) {
    const auto v=normalize3(axis);const float x=v[0],y=v[1],z=v[2],s=std::sin(angle),c=std::cos(angle),d=1-c;
    return {c+x*x*d,x*y*d+z*s,x*z*d-y*s,0,
            x*y*d-z*s,c+y*y*d,y*z*d+x*s,0,
            x*z*d+y*s,y*z*d-x*s,c+z*z*d,0,0,0,0,1};
}
// Pivoted elimination uses double intermediates without changing guest float
// storage. A singular matrix leaves both output and optional determinant alone.
bool inverse(const M4& input,M4* output,float& determinant) {
    double a[4][8]{};for(unsigned i=0;i<4;i++)for(unsigned j=0;j<4;j++){a[i][j]=input[4*i+j];a[i][j+4]=i==j;}
    double det=1;
    for(unsigned col=0;col<4;col++){
        unsigned pivot=col;for(unsigned row=col+1;row<4;row++)if(std::fabs(a[row][col])>std::fabs(a[pivot][col]))pivot=row;
        if(a[pivot][col]==0){determinant=0;return false;}
        if(pivot!=col){for(unsigned j=0;j<8;j++)std::swap(a[pivot][j],a[col][j]);det=-det;}
        const double p=a[col][col];det*=p;for(double& x:a[col])x/=p;
        for(unsigned row=0;row<4;row++)if(row!=col){const double f=a[row][col];for(unsigned j=0;j<8;j++)a[row][j]-=f*a[col][j];}
    }
    determinant=float(det);if(output)for(unsigned i=0;i<4;i++)for(unsigned j=0;j<4;j++)(*output)[4*i+j]=float(a[i][j+4]);return true;
}
}

STDCALL(d3dx9_42,D3DXMatrixIdentity,1) { return store(a[0],identity()); }
STDCALL(d3dx9_42,D3DXMatrixMultiply,3) { if(!a[1]||!a[2])return 0;return store(a[0],multiply(load<M4>(a[1]),load<M4>(a[2]))); }
STDCALL(d3dx9_42,D3DXMatrixTranspose,2) { if(!a[1])return 0;return store(a[0],transpose(load<M4>(a[1]))); }
STDCALL(d3dx9_42,D3DXMatrixInverse,3) { if(!a[0]||!a[2])return 0;M4 r{};float d;if(!inverse(load<M4>(a[2]),&r,d))return 0;if(a[1])wrf32(a[1],d);return store(a[0],r); }
STDCALL(d3dx9_42,D3DXMatrixDeterminant,1) { float d=0;if(a[0])inverse(load<M4>(a[0]),nullptr,d);fpush(c,d);return 0; }
STDCALL(d3dx9_42,D3DXMatrixScaling,4) { return store(a[0],scale({scalar(a[1]),scalar(a[2]),scalar(a[3])})); }
STDCALL(d3dx9_42,D3DXMatrixTranslation,4) { return store(a[0],translation({scalar(a[1]),scalar(a[2]),scalar(a[3])})); }
STDCALL(d3dx9_42,D3DXMatrixRotationX,2) { return store(a[0],rotation_axis({1,0,0},scalar(a[1]))); }
STDCALL(d3dx9_42,D3DXMatrixRotationY,2) { return store(a[0],rotation_axis({0,1,0},scalar(a[1]))); }
STDCALL(d3dx9_42,D3DXMatrixRotationZ,2) { return store(a[0],rotation_axis({0,0,1},scalar(a[1]))); }
STDCALL(d3dx9_42,D3DXMatrixRotationAxis,3) { if(!a[1])return 0;return store(a[0],rotation_axis(load<V3>(a[1]),scalar(a[2]))); }
STDCALL(d3dx9_42,D3DXMatrixRotationQuaternion,2) { if(!a[1])return 0;return store(a[0],rotation_quaternion(load<V4>(a[1]))); }
STDCALL(d3dx9_42,D3DXMatrixRotationYawPitchRoll,4) { return store(a[0],rotation_quaternion(quaternion_ypr(scalar(a[1]),scalar(a[2]),scalar(a[3])))); }
STDCALL(d3dx9_42,D3DXMatrixTransformation,7) {
    const auto sc=load<V3>(a[1]),rc=load<V3>(a[4]),tr=load<V3>(a[6]);
    const M4 sr=a[2]?rotation_quaternion(load<V4>(a[2])):identity(),s=a[3]?scale(load<V3>(a[3])):identity(),r=a[5]?rotation_quaternion(load<V4>(a[5])):identity();
    M4 m=translation(negate(sc));
    for(const M4& part:{transpose(sr),s,sr,translation(sc),translation(negate(rc)),r,translation(rc),translation(tr)})m=multiply(m,part);
    return store(a[0],m);
}
STDCALL(d3dx9_42,D3DXMatrixOrthoOffCenterLH,7) {
    const float l=scalar(a[1]),r=scalar(a[2]),b=scalar(a[3]),t=scalar(a[4]),zn=scalar(a[5]),zf=scalar(a[6]);
    M4 m{};m[0]=2/(r-l);m[5]=2/(t-b);m[10]=1/(zf-zn);m[12]=(l+r)/(l-r);m[13]=(t+b)/(b-t);m[14]=zn/(zn-zf);m[15]=1;return store(a[0],m);
}
STDCALL(d3dx9_42,D3DXMatrixPerspectiveOffCenterLH,7) {
    const float l=scalar(a[1]),r=scalar(a[2]),b=scalar(a[3]),t=scalar(a[4]),zn=scalar(a[5]),zf=scalar(a[6]);
    M4 m{};m[0]=2*zn/(r-l);m[5]=2*zn/(t-b);m[8]=(l+r)/(l-r);m[9]=(t+b)/(b-t);m[10]=zf/(zf-zn);m[11]=1;m[14]=zn*zf/(zn-zf);return store(a[0],m);
}
STDCALL(d3dx9_42,D3DXQuaternionMultiply,3) { if(!a[1]||!a[2])return 0;return store(a[0],quaternion_multiply(load<V4>(a[1]),load<V4>(a[2]))); }
STDCALL(d3dx9_42,D3DXQuaternionSlerp,4) { if(!a[1]||!a[2])return 0;return store(a[0],quaternion_slerp(load<V4>(a[1]),load<V4>(a[2]),scalar(a[3]))); }
STDCALL(d3dx9_42,D3DXQuaternionSquad,6) { if(!a[1]||!a[2]||!a[3]||!a[4])return 0;const float t=scalar(a[5]);return store(a[0],quaternion_slerp(quaternion_slerp(load<V4>(a[1]),load<V4>(a[4]),t),quaternion_slerp(load<V4>(a[2]),load<V4>(a[3]),t),2*t*(1-t))); }
STDCALL(d3dx9_42,D3DXQuaternionRotationMatrix,2) { if(!a[1])return 0;return store(a[0],quaternion_matrix(load<M4>(a[1]))); }
STDCALL(d3dx9_42,D3DXQuaternionRotationYawPitchRoll,4) { return store(a[0],quaternion_ypr(scalar(a[1]),scalar(a[2]),scalar(a[3]))); }
STDCALL(d3dx9_42,D3DXQuaternionNormalize,2) { if(!a[1])return 0;V4 v=load<V4>(a[1]);float n=0;for(float x:v)n+=x*x;n=std::sqrt(n);for(float& x:v)x/=n;return store(a[0],v); }
STDCALL(d3dx9_42,D3DXVec4Transform,3) { if(!a[1]||!a[2])return 0;return store(a[0],transform(load<V4>(a[1]),load<M4>(a[2]))); }
STDCALL(d3dx9_42,D3DXVec3TransformCoord,3) { return transform3_or_original(c,a,true); }
STDCALL(d3dx9_42,D3DXVec3TransformNormal,3) { return transform3_or_original(c,a,false); }
// The foreground race profile proves these named public calls are hot through
// Engine's ordinary D3DX imports. Opt in only these operations; resource/effect
// APIs and raw original exports retain their existing dispatch and behavior.
static const bool g_vector_math_overrides=[] {
    register_guest_export_override("d3dx9_43.dll","D3DXVec3TransformCoord",imp_d3dx9_42_D3DXVec3TransformCoord);
    register_guest_export_override("d3dx9_43.dll","D3DXVec3TransformNormal",imp_d3dx9_42_D3DXVec3TransformNormal);
    return true;
}();
STDCALL(d3dx9_42,D3DXPlaneTransform,3) { if(!a[1]||!a[2])return 0;return store(a[0],transform(load<V4>(a[1]),load<M4>(a[2]))); }
STDCALL(d3dx9_42,D3DXPlaneNormalize,2) { if(!a[1])return 0;auto p=load<V4>(a[1]);const float n=std::sqrt(p[0]*p[0]+p[1]*p[1]+p[2]*p[2]);for(float& x:p)x=n?x/n:0;return store(a[0],p); }
STDCALL(d3dx9_42,D3DXPlaneFromPointNormal,3) { if(!a[1]||!a[2])return 0;const auto p=load<V3>(a[1]),n=load<V3>(a[2]);return store(a[0],V4{n[0],n[1],n[2],-dot3(p,n)}); }
STDCALL(d3dx9_42,D3DXPlaneFromPoints,4) { if(!a[1]||!a[2]||!a[3])return 0;const auto p=load<V3>(a[1]);const auto n=normalize3(cross(sub(load<V3>(a[2]),p),sub(load<V3>(a[3]),p)));return store(a[0],V4{n[0],n[1],n[2],-dot3(p,n)}); }
STDCALL(d3dx9_42,D3DXPlaneIntersectLine,4) { if(!a[1]||!a[2]||!a[3])return 0;const auto p=load<V4>(a[1]);const auto v=load<V3>(a[2]),delta=sub(load<V3>(a[3]),v);const V3 n{p[0],p[1],p[2]};const float d=dot3(n,delta);if(d==0)return 0;const float t=-(dot3(n,v)+p[3])/d;return store(a[0],V3{v[0]+t*delta[0],v[1]+t*delta[1],v[2]+t*delta[2]}); }
