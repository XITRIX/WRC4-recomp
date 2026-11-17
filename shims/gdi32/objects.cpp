// Logical objects and classic colors for the guest's 96-DPI Win32 desktop.
// These descriptors do not claim that GDI painting or native font rendering ran.
#include <algorithm>
#include <array>
#include <cstring>
#include <cmath>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#if defined(__APPLE__)
#include <CoreText/CoreText.h>
#endif
#include "../shim.h"
#include "../../platform/platform.h"
using namespace shim;
namespace gdi {
constexpr uint32_t rgb(unsigned r,unsigned g,unsigned b){return r|(g<<8)|(b<<16);}
constexpr std::array<uint32_t,31> colors={
    rgb(212,208,200),rgb(58,110,165),rgb(10,36,106),rgb(128,128,128),
    rgb(212,208,200),rgb(255,255,255),0,0,0,rgb(255,255,255),
    rgb(212,208,200),rgb(212,208,200),rgb(128,128,128),rgb(10,36,106),
    rgb(255,255,255),rgb(212,208,200),rgb(128,128,128),rgb(128,128,128),0,
    rgb(212,208,200),rgb(255,255,255),rgb(64,64,64),rgb(227,227,227),0,
    rgb(255,255,225),0,rgb(0,0,255),rgb(166,202,240),rgb(192,192,192),
    rgb(10,36,106),rgb(212,208,200)};
bool color_index(uint32_t index){return index<colors.size() && index!=25;}
enum class Type:uint32_t {Pen=1,Brush=2,DC=3,Palette=5,Font=6,Bitmap=7,MemoryDC=10};
struct Object {
    Type type=Type::Brush;bool permanent=false;uint32_t selected=0;
    uint32_t style=0,color=0,hatch=0,width=1;
    std::array<uint8_t,28> font{};std::u16string face;
    uint32_t bitmap_width=1,bitmap_height=1,bitmap_stride=2;uint16_t planes=1,bpp=1;
    std::vector<uint8_t> pixels;std::vector<uint32_t> palette;
};
struct DC {
    bool memory=false,owned=false;
    uint32_t pen=0,brush=0,font=0,bitmap=0,palette=0;
    uint32_t brush_color=0xFFFFFF,pen_color=0;
};
std::mutex mutex;
std::map<uint32_t,Object> objects;
std::map<uint32_t,DC> contexts;
std::map<uint32_t,uint32_t> stocks,system_brushes;
uint32_t next_handle=0x71010000;
uint32_t error(uint32_t value,uint32_t result=0){set_last_error(value);return result;}
uint32_t create(Object object) {
    if(next_handle>=0x7FFE0000)throw std::bad_alloc();
    const uint32_t handle=next_handle;next_handle+=4;objects.emplace(handle,std::move(object));return handle;
}
bool span(uint32_t pointer,uint64_t bytes) {
    if(!pointer || uint64_t(pointer)+bytes>(uint64_t(1)<<32))return false;
    for(uint64_t at=pointer,end=uint64_t(pointer)+bytes;at<end;) {
        const auto region=rt::vm_query(uint32_t(at));const uint64_t next=uint64_t(region.base)+region.size;
        if(region.free || !region.committed || next<=at)return false;at=std::min(next,end);
    }
    return true;
}
template<class Function>uint32_t api(Function function){try{return function();}catch(const std::bad_alloc&){return error(ERROR_NOT_ENOUGH_MEMORY);}}
uint32_t solid(uint32_t color,bool permanent=false) {
    Object object;object.type=Type::Brush;object.color=color;object.permanent=permanent;return create(std::move(object));
}
uint32_t system_brush(uint32_t index) {
    if(!color_index(index))return error(ERROR_INVALID_PARAMETER);
    std::lock_guard lock(mutex);
    if(const auto found=system_brushes.find(index);found!=system_brushes.end())return found->second;
    const uint32_t handle=solid(colors[index],true);if(!handle)return 0;
    try{system_brushes.emplace(index,handle);}catch(...){objects.erase(handle);throw;}return handle;
}
} // namespace gdi
STDCALL(user32,GetSysColor,1){return gdi::color_index(a[0])?gdi::colors[a[0]]:0;}
STDCALL(user32,GetSysColorBrush,1){return gdi::api([&]{return gdi::system_brush(a[0]);});}
STDCALL(gdi32,CreateSolidBrush,1){return gdi::api([&]{std::lock_guard lock(gdi::mutex);return gdi::solid(a[0]);});}

namespace gdi {
constexpr std::array<char16_t,32> cp1252={0x20AC,0x81,0x201A,0x192,0x201E,0x2026,0x2020,0x2021,
    0x2C6,0x2030,0x160,0x2039,0x152,0x8D,0x17D,0x8F,0x90,0x2018,0x2019,0x201C,0x201D,
    0x2022,0x2013,0x2014,0x2DC,0x2122,0x161,0x203A,0x153,0x9D,0x17E,0x178};
char16_t decode(uint8_t c){return c>=0x80&&c<0xA0?cp1252[c-0x80]:char16_t(c);}
uint8_t encode(char16_t c) {
    if(c<0x80 || (c>=0xA0&&c<=0xFF))return uint8_t(c);
    const auto found=std::find(cp1252.begin(),cp1252.end(),c);
    return found==cp1252.end()?'?':uint8_t(0x80+size_t(found-cp1252.begin()));
}
void font_long(Object& object,uint32_t offset,int32_t value){std::memcpy(object.font.data()+offset,&value,4);}
uint32_t stock(uint32_t index) {
    if(const auto found=stocks.find(index);found!=stocks.end())return found->second;
    Object object;object.permanent=true;
    if(index<=5 || index==18) {
        object.type=Type::Brush;
        const uint32_t values[]={0xFFFFFF,0xC0C0C0,0x808080,0x404040,0,0};
        object.color=index==18?0xFFFFFF:values[index];object.style=index==5?1:0;
    }else if(index==6 || index==7 || index==8 || index==19) {
        object.type=Type::Pen;object.color=index==6?0xFFFFFF:0;object.style=index==8?5:0;
    }else if((index>=10&&index<=14)||index==16||index==17) {
        object.type=Type::Font;font_long(object,16,400);object.font[23]=0;
        switch(index) {
            case 10:object.face=u"Terminal";font_long(object,0,-16);font_long(object,4,8);object.font[23]=255;object.font[27]=0x31;break;
            case 11:object.face=u"Courier New";font_long(object,0,-16);object.font[27]=0x31;break;
            case 12:object.face=u"MS Sans Serif";font_long(object,0,-11);object.font[27]=0x22;break;
            case 13:case 14:object.face=u"System";font_long(object,0,16);object.font[27]=0x22;break;
            case 16:object.face=u"Fixedsys";font_long(object,0,-16);font_long(object,4,8);object.font[27]=0x31;break;
            case 17:object.face=u"Tahoma";font_long(object,0,-11);object.font[27]=0x22;break;
        }
    }else if(index==15) {
        object.type=Type::Palette;
        object.palette={0,rgb(128,0,0),rgb(0,128,0),rgb(128,128,0),rgb(0,0,128),rgb(128,0,128),rgb(0,128,128),rgb(192,192,192),
            rgb(192,220,192),rgb(166,202,240),rgb(255,251,240),rgb(160,160,164),rgb(128,128,128),rgb(255,0,0),rgb(0,255,0),
            rgb(255,255,0),rgb(0,0,255),rgb(255,0,255),rgb(0,255,255),rgb(255,255,255)};
    }else if(index==0x100) {
        object.type=Type::Bitmap;object.pixels.resize(2); // Default 1x1 monochrome memory-DC bitmap.
    }else return error(ERROR_INVALID_PARAMETER);
    const uint32_t handle=create(std::move(object));if(!handle)return 0;
    try{stocks.emplace(index,handle);}catch(...){objects.erase(handle);throw;}return handle;
}
DC defaults(bool memory,bool owned) {
    DC dc;dc.memory=memory;dc.owned=owned;dc.pen=stock(7);dc.brush=stock(0);dc.font=stock(13);dc.palette=stock(15);
    if(memory)dc.bitmap=stock(0x100);return dc;
}
void refs(const DC& dc,int amount) {
    for(uint32_t handle:{dc.pen,dc.brush,dc.font,dc.bitmap,dc.palette})if(handle) {
        auto& object=objects.at(handle);if(amount>0)++object.selected;else --object.selected;
    }
}
DC* context(uint32_t handle) {
    if(const auto found=contexts.find(handle);found!=contexts.end())return &found->second;
    if(handle!=0x00010101)return nullptr;
    const auto found=contexts.emplace(handle,defaults(false,false)).first;refs(found->second,1);return &found->second;
}
bool is_dc(uint32_t handle) {
    std::lock_guard lock(mutex);return handle==0x00010101 || contexts.count(handle)!=0;
}
uint32_t compatible(uint32_t source) {
    std::lock_guard lock(mutex);
    if(source && !context(source))return error(ERROR_INVALID_HANDLE);
    if(next_handle>=0x7FFE0000)return error(ERROR_NOT_ENOUGH_MEMORY);
    const auto values=defaults(true,true);
    if(next_handle>=0x7FFE0000)return error(ERROR_NOT_ENOUGH_MEMORY);
    const uint32_t handle=next_handle;next_handle+=4;
    contexts.emplace(handle,values);refs(values,1);return handle;
}
uint32_t delete_dc(uint32_t handle) {
    std::lock_guard lock(mutex);const auto found=contexts.find(handle);
    if(found==contexts.end() || !found->second.owned)return error(ERROR_INVALID_HANDLE);
    refs(found->second,-1);contexts.erase(found);return 1;
}
uint32_t delete_object(uint32_t handle) {
    std::lock_guard lock(mutex);const auto found=objects.find(handle);
    if(found==objects.end())return error(ERROR_INVALID_HANDLE);
    if(found->second.permanent)return 1;
    if(found->second.selected)return error(170); // ERROR_BUSY: still selected in a logical DC.
    objects.erase(found);return 1;
}
uint32_t select(uint32_t dc_handle,uint32_t handle) {
    std::lock_guard lock(mutex);auto dc=context(dc_handle);const auto found=objects.find(handle);
    if(!dc || found==objects.end())return error(ERROR_INVALID_HANDLE);
    auto& object=found->second;uint32_t* slot=nullptr;
    switch(object.type) {
        case Type::Brush:slot=&dc->brush;break;
        case Type::Pen:slot=&dc->pen;break;
        case Type::Font:slot=&dc->font;break;
        case Type::Bitmap:
            if(!dc->memory)return error(ERROR_INVALID_PARAMETER);
            if(!object.permanent && object.selected && dc->bitmap!=handle)return error(170);
            slot=&dc->bitmap;break;
        default:return error(ERROR_NOT_SUPPORTED);
    }
    const uint32_t old=*slot;if(old==handle)return old;
    if(old)--objects.at(old).selected;++object.selected;*slot=handle;return old;
}
uint32_t current(uint32_t dc_handle,uint32_t type) {
    std::lock_guard lock(mutex);const auto dc=context(dc_handle);if(!dc)return error(ERROR_INVALID_HANDLE);
    switch(Type(type)) {
        case Type::Brush:return dc->brush;case Type::Pen:return dc->pen;case Type::Font:return dc->font;
        case Type::Bitmap:return dc->bitmap;case Type::Palette:return dc->palette;default:return error(ERROR_NOT_SUPPORTED);
    }
}
std::u16string face_name(uint32_t pointer,bool wide) {
    std::u16string result;if(!pointer)return result;
    for(uint32_t i=0;i<31;++i) {
        const uint64_t at=uint64_t(pointer)+uint64_t(i)*(wide?2:1);
        if(at>0xFFFFFFFFu || !span(uint32_t(at),wide?2:1))throw uint32_t(ERROR_INVALID_PARAMETER);
        const char16_t ch=wide?char16_t(rd16(uint32_t(at))):decode(rd8(uint32_t(at)));
        if(!ch)break;result+=ch;
    }
    return result;
}
uint32_t font_indirect(uint32_t pointer,bool wide) {
    if(!span(pointer,wide?92:60))return error(ERROR_INVALID_PARAMETER);
    Object object;object.type=Type::Font;std::memcpy(object.font.data(),rt::host_ptr(pointer),28);
    try{object.face=face_name(pointer+28,wide);}catch(uint32_t code){return error(code);}
    std::lock_guard lock(mutex);return create(std::move(object));
}
uint32_t font_direct(const Args& a,bool wide) {
    Object object;object.type=Type::Font;
    for(uint32_t i=0;i<5;++i)font_long(object,i*4,int32_t(a[int(i)]));
    for(uint32_t i=0;i<8;++i)object.font[20+i]=uint8_t(a[int(5+i)]);
    try{object.face=face_name(a[13],wide);}catch(uint32_t code){return error(code);}
    std::lock_guard lock(mutex);return create(std::move(object));
}
uint32_t brush_indirect(uint32_t pointer) {
    if(!span(pointer,12))return error(ERROR_INVALID_PARAMETER);
    Object object;object.type=Type::Brush;object.style=rd32(pointer);object.color=rd32(pointer+4);object.hatch=rd32(pointer+8);
    if(object.style>2)return error(ERROR_NOT_SUPPORTED);
    if(object.style==2 && object.hatch>5)return error(ERROR_INVALID_PARAMETER);
    std::lock_guard lock(mutex);return create(std::move(object));
}
uint32_t pen(uint32_t style,int32_t width,uint32_t color) {
    if(style>6 || width<0)return error(ERROR_INVALID_PARAMETER);
    Object object;object.type=Type::Pen;object.style=style;object.width=uint32_t(width);object.color=color;
    std::lock_guard lock(mutex);return create(std::move(object));
}
std::vector<uint8_t> description(const Object& object,bool wide) {
    std::vector<uint8_t> data;
    auto put=[&](size_t offset,auto value){std::memcpy(data.data()+offset,&value,sizeof(value));};
    switch(object.type) {
        case Type::Brush:data.resize(12);put(0,object.style);put(4,object.color);put(8,object.hatch);break;
        case Type::Pen:data.resize(16);put(0,object.style);put(4,object.width);put(12,object.color);break;
        case Type::Font:
            data.resize(wide?92:60);std::memcpy(data.data(),object.font.data(),28);
            for(uint32_t i=0;i<object.face.size() && i<31;++i) {
                if(wide)put(28+i*2,uint16_t(object.face[i]));else data[28+i]=encode(object.face[i]);
            }
            break;
        case Type::Bitmap:data.resize(24);put(4,object.bitmap_width);put(8,object.bitmap_height);put(12,object.bitmap_stride);put(16,object.planes);put(18,object.bpp);break;
        case Type::Palette:data.resize(2);put(0,uint16_t(object.palette.size()));break;
        default:break;
    }
    return data;
}
uint32_t get_object(uint32_t handle,int32_t capacity,uint32_t output,bool wide) {
    std::lock_guard lock(mutex);const auto found=objects.find(handle);if(found==objects.end())return error(ERROR_INVALID_HANDLE);
    const auto data=description(found->second,wide);if(data.empty())return error(ERROR_NOT_SUPPORTED);
    if(!output)return uint32_t(data.size());
    if(capacity<0 || uint32_t(capacity)<data.size())return error(ERROR_INSUFFICIENT_BUFFER);
    if(!span(output,data.size()))return error(ERROR_INVALID_PARAMETER);
    std::memcpy(rt::host_ptr(output),data.data(),data.size());return uint32_t(data.size());
}
uint32_t object_type(uint32_t handle) {
    std::lock_guard lock(mutex);
    if(auto dc=context(handle))return uint32_t(dc->memory?Type::MemoryDC:Type::DC);
    const auto found=objects.find(handle);return found==objects.end()?error(ERROR_INVALID_HANDLE):uint32_t(found->second.type);
}
uint32_t dc_color(uint32_t handle,uint32_t color,bool brush,bool set) {
    std::lock_guard lock(mutex);auto dc=context(handle);if(!dc)return error(ERROR_INVALID_HANDLE,0xFFFFFFFF);
    uint32_t& value=brush?dc->brush_color:dc->pen_color;const uint32_t old=value;if(set)value=color;return old;
}
uint32_t text_charset(uint32_t handle,uint32_t signature,uint32_t flags) {
    if(flags || (signature && !span(signature,24)))return error(ERROR_INVALID_PARAMETER,1);
    std::lock_guard lock(mutex);const auto dc=context(handle);
    if(!dc)return error(ERROR_INVALID_HANDLE,1);
    const auto font=objects.find(dc->font);
    if(font==objects.end() || font->second.type!=Type::Font)return error(ERROR_INVALID_HANDLE,1);
    // Logical font descriptors have no TrueType glyph coverage to advertise.
    // GetTextCharsetInfo specifies a zero signature for non-TrueType fonts:
    // https://learn.microsoft.com/windows/win32/api/wingdi/nf-wingdi-gettextcharsetinfo
    if(signature)std::memset(rt::host_ptr(signature),0,24);
    const uint32_t charset=font->second.font[23];
    return charset==1?0:charset; // DEFAULT_CHARSET resolves to the virtual ANSI locale.
}
uint32_t text_metrics(uint32_t handle,uint32_t output,bool wide) {
    if(!span(output,wide?60:56))return error(ERROR_INVALID_PARAMETER);
    std::lock_guard lock(mutex);const auto dc=context(handle);
    if(!dc)return error(ERROR_INVALID_HANDLE);
    const auto found=objects.find(dc->font);if(found==objects.end())return error(ERROR_INVALID_HANDLE);
#if defined(__APPLE__)
    const auto& object=found->second;
    auto integer=[&](unsigned at){int32_t value;std::memcpy(&value,object.font.data()+at,4);return value;};
    const int32_t requested=integer(0),requested_width=integer(4);
    double size=requested?std::abs(double(requested)):12;
    if(size>16384)return error(ERROR_INVALID_PARAMETER);
    CTFontRef font=nullptr;
    if(object.face.empty() || object.face==u"System" || object.face==u"MS Sans Serif" || object.face==u"Tahoma")
        font=CTFontCreateUIFontForLanguage(kCTFontUIFontSystem,size,nullptr);
    else if(object.face==u"Terminal" || object.face==u"Fixedsys" || object.face==u"Courier New")
        font=CTFontCreateUIFontForLanguage(kCTFontUIFontUserFixedPitch,size,nullptr);
    else {
        const auto name=CFStringCreateWithCharacters(nullptr,reinterpret_cast<const UniChar*>(object.face.data()),object.face.size());
        if(name){font=CTFontCreateWithName(name,size,nullptr);CFRelease(name);}
    }
    if(!font)return error(ERROR_NOT_SUPPORTED);
    CTFontSymbolicTraits traits=0;if(integer(16)>=700)traits|=kCTFontBoldTrait;if(object.font[20])traits|=kCTFontItalicTrait;
    if(traits){const auto styled=CTFontCreateCopyWithSymbolicTraits(font,size,nullptr,traits,kCTFontBoldTrait|kCTFontItalicTrait);if(styled){CFRelease(font);font=styled;}}
    if(requested>0) {
        const double cell=CTFontGetAscent(font)+CTFontGetDescent(font);
        if(cell>0){size*=requested/cell;const auto scaled=CTFontCreateCopyWithAttributes(font,size,nullptr,nullptr);if(scaled){CFRelease(font);font=scaled;}}
    }
    const int ascent=int(std::ceil(CTFontGetAscent(font))),descent=int(std::ceil(CTFontGetDescent(font)));
    const char16_t letters[]=u"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    CGGlyph glyphs[52]{};CGSize advances[52]{};
    CTFontGetGlyphsForCharacters(font,reinterpret_cast<const UniChar*>(letters),glyphs,52);CTFontGetAdvancesForGlyphs(font,kCTFontOrientationHorizontal,glyphs,advances,52);
    double average=0;for(const auto& advance:advances)average+=advance.width;average/=52;
    const double scale=requested_width && average>0?std::abs(double(requested_width))/average:1;
    std::memset(rt::host_ptr(output),0,wide?60:56);
    wr32(output,ascent+descent);wr32(output+4,ascent);wr32(output+8,descent);
    wr32(output+12,std::max(0,ascent+descent-int(std::round(size))));
    wr32(output+16,uint32_t(std::ceil(CTFontGetLeading(font))));
    wr32(output+20,uint32_t(std::max(1.0,std::round(average*scale))));
    wr32(output+24,uint32_t(std::max(1.0,std::ceil(CTFontGetBoundingBox(font).size.width*scale))));
    wr32(output+28,integer(16)?integer(16):400);wr32(output+36,96);wr32(output+40,96);
    const unsigned chars=wide?2:1;
    for(unsigned i=0;i<4;++i){const uint16_t ch=uint16_t(i==0?32:i==1?255:i==2?'?':' ');if(wide)wr16(output+44+i*chars,ch);else wr8(output+44+i,ch);}
    const uint32_t tail=output+44+4*chars;
    wr8(tail,object.font[20]);wr8(tail+1,object.font[21]);wr8(tail+2,object.font[22]);
    wr8(tail+3,uint8_t((object.font[27]&0xF0)|6|((CTFontGetSymbolicTraits(font)&kCTFontMonoSpaceTrait)?0:1)));
    wr8(tail+4,object.font[23]==1?0:object.font[23]);CFRelease(font);return 1;
#else
    // A font-measurement backend is required before reporting font metrics.
    return error(ERROR_NOT_SUPPORTED);
#endif
}
uint32_t enum_families(X86* cpu,uint32_t handle,uint32_t family,uint32_t callback,uint32_t parameter,bool wide) {
    if(!is_dc(handle))return error(ERROR_INVALID_HANDLE);
    if(!callback || !rt::lookup(callback))return error(ERROR_INVALID_PARAMETER);
#if defined(__APPLE__)
    std::u16string filter;
    try{if(family)filter=face_name(family,wide);}catch(uint32_t code){return error(code);}
    const auto names=CTFontManagerCopyAvailableFontFamilyNames();if(!names)return error(ERROR_NOT_SUPPORTED);
    const uint32_t dc=compatible(handle),buffer=rt::heap_alloc(384,true);
    if(!dc || !buffer){if(dc)delete_dc(dc);if(buffer)rt::heap_free(buffer);CFRelease(names);return error(ERROR_NOT_ENOUGH_MEMORY);}
    uint32_t result=0;
    for(CFIndex i=0;i<CFArrayGetCount(names);++i) {
        const auto name=static_cast<CFStringRef>(CFArrayGetValueAtIndex(names,i));
        const CFIndex length=CFStringGetLength(name);if(length<=0 || length>255)continue;
        Object font;font.type=Type::Font;font.face.resize(size_t(length));
        CFStringGetCharacters(name,CFRangeMake(0,length),reinterpret_cast<UniChar*>(font.face.data()));
        if(!filter.empty()) {
            auto fold=[](std::u16string value){for(auto& ch:value)if(ch>=u'A'&&ch<=u'Z')ch=char16_t(ch+32);return value;};
            if(fold(font.face)!=fold(filter))continue;
        }
        font_long(font,0,-12);font_long(font,16,400);font.font[23]=0;
        uint32_t descriptor;{std::lock_guard lock(mutex);descriptor=create(font);}
        const uint32_t old=select(dc,descriptor);
        std::memset(rt::host_ptr(buffer),0,384);
        const uint32_t lfsize=wide?92:60,fullsize=wide?128:64;
        get_object(descriptor,int32_t(lfsize),buffer,wide);
        // ENUMLOGFONT: the measured host family is also the regular face's
        // full name; enumeration exposes only families, one callback per family.
        for(unsigned j=0;j<font.face.size() && j<63;++j) {
            if(wide)wr16(buffer+lfsize+j*2,font.face[j]);else wr8(buffer+lfsize+j,encode(font.face[j]));
        }
        const std::u16string style=u"Regular";for(unsigned j=0;j<style.size();++j) {
            if(wide)wr16(buffer+lfsize+fullsize+j*2,style[j]);else wr8(buffer+lfsize+fullsize+j,uint8_t(style[j]));
        }
        const bool measured=text_metrics(dc,buffer+284,wide)!=0;
        select(dc,old);delete_object(descriptor);
        if(!measured)continue;
        wr32(buffer+284+(wide?60:56),0x40); // NTM_REGULAR.
        const auto font_name=CFStringCreateWithCharacters(nullptr,reinterpret_cast<const UniChar*>(font.face.data()),font.face.size());
        const auto native=font_name?CTFontCreateWithName(font_name,12,nullptr):nullptr;
        if(native){wr32(buffer+284+(wide?64:60),CTFontGetUnitsPerEm(native));CFRelease(native);}if(font_name)CFRelease(font_name);
        wr32(buffer+284+(wide?68:64),rd32(buffer+284));
        wr32(buffer+284+(wide?72:68),rd32(buffer+284+20));
        result=rt::invoke(cpu,callback,{buffer,buffer+284,4,parameter},true);
        if(!result)break;
    }
    rt::heap_free(buffer);delete_dc(dc);CFRelease(names);return result;
#else
    return error(ERROR_NOT_SUPPORTED);
#endif
}
uint32_t display_dc(uint32_t driver,uint32_t device,uint32_t output,uint32_t mode,bool wide) {
    if(output || mode)return error(ERROR_NOT_SUPPORTED);
    try {
        auto name=face_name(driver,wide);for(auto& ch:name)if(ch>=u'a'&&ch<=u'z')ch=char16_t(ch-32);
        if(!name.empty() && name!=u"DISPLAY")return error(ERROR_NOT_SUPPORTED);
        if(device){auto chosen=face_name(device,wide);if(chosen!=u"\\\\.\\DISPLAY1")return error(ERROR_NOT_SUPPORTED);}
    }catch(uint32_t code){return error(code);}
    std::lock_guard lock(mutex);if(next_handle>=0x7FFE0000)return error(ERROR_NOT_ENOUGH_MEMORY);
    const auto dc=defaults(false,true);if(next_handle>=0x7FFE0000)return error(ERROR_NOT_ENOUGH_MEMORY);
    const uint32_t handle=next_handle;next_handle+=4;contexts.emplace(handle,dc);refs(dc,1);return handle;
}
uint32_t metrics(uint32_t index) {
    int width=0,height=0;platform::display_size(&width,&height);
    switch(index) {
        case 0:case 16:case 78:return uint32_t(width);
        case 1:case 79:return uint32_t(height);
        case 2:case 3:case 9:case 10:case 20:case 21:return 17;
        case 4:case 15:return 19;
        case 5:case 6:case 83:case 84:return 1;
        case 7:case 8:return 3;
        case 11:case 12:case 13:case 14:return 32;
        case 17:return uint32_t(std::max(height-19,0));
        case 19:case 75:case 80:case 81:return 1;
        case 28:case 34:return 112;
        case 29:case 35:return 27;
        case 30:case 31:case 54:case 55:return 18;
        case 32:case 33:case 36:case 37:case 68:case 69:return 4;
        case 38:case 39:return 75;
        case 43:return 3;
        case 45:case 46:return 2;
        case 47:case 57:return 160;
        case 48:case 58:return 24;
        case 49:case 50:case 51:return 16;
        case 52:case 53:return 15;
        case 59:case 61:return uint32_t(width+8);
        case 60:case 62:return uint32_t(height+8);
        case 71:case 72:return 13;
        default:return 0; // Absent pen/IME/touch/remote capabilities and unknown indices.
    }
}
} // namespace gdi
STDCALL(gdi32,GetStockObject,1){return gdi::api([&]{std::lock_guard lock(gdi::mutex);if(a[0]>=20)return gdi::error(ERROR_INVALID_PARAMETER);return gdi::stock(a[0]);});}
STDCALL(gdi32,DeleteObject,1){return gdi::api([&]{return gdi::delete_object(a[0]);});}
STDCALL(gdi32,SelectObject,2){return gdi::api([&]{return gdi::select(a[0],a[1]);});}
STDCALL(gdi32,GetObjectA,3){return gdi::api([&]{return gdi::get_object(a[0],int32_t(a[1]),a[2],false);});}
STDCALL(gdi32,GetObjectW,3){return gdi::api([&]{return gdi::get_object(a[0],int32_t(a[1]),a[2],true);});}
STDCALL(gdi32,GetObjectType,1){return gdi::api([&]{return gdi::object_type(a[0]);});}
STDCALL(gdi32,GetCurrentObject,2){return gdi::api([&]{return gdi::current(a[0],a[1]);});}
STDCALL(gdi32,CreateBrushIndirect,1){return gdi::api([&]{return gdi::brush_indirect(a[0]);});}
STDCALL(gdi32,CreateHatchBrush,2){return gdi::api([&]{gdi::Object object;object.type=gdi::Type::Brush;object.style=2;object.color=a[1];object.hatch=a[0];if(a[0]>5)return gdi::error(ERROR_INVALID_PARAMETER);std::lock_guard lock(gdi::mutex);return gdi::create(std::move(object));});}
STDCALL(gdi32,CreatePen,3){return gdi::api([&]{return gdi::pen(a[0],int32_t(a[1]),a[2]);});}
STDCALL(gdi32,CreatePenIndirect,1){return gdi::api([&]{if(!gdi::span(a[0],16))return gdi::error(ERROR_INVALID_PARAMETER);return gdi::pen(rd32(a[0]),int32_t(rd32(a[0]+4)),rd32(a[0]+12));});}
STDCALL(gdi32,CreateFontIndirectA,1){return gdi::api([&]{return gdi::font_indirect(a[0],false);});}
STDCALL(gdi32,CreateFontIndirectW,1){return gdi::api([&]{return gdi::font_indirect(a[0],true);});}
STDCALL(gdi32,CreateFontA,14){return gdi::api([&]{return gdi::font_direct(a,false);});}
STDCALL(gdi32,CreateFontW,14){return gdi::api([&]{return gdi::font_direct(a,true);});}
STDCALL(gdi32,CreateCompatibleDC,1){return gdi::api([&]{return gdi::compatible(a[0]);});}
STDCALL(gdi32,DeleteDC,1){return gdi::api([&]{return gdi::delete_dc(a[0]);});}
STDCALL(gdi32,CreateDCA,4){return gdi::api([&]{return gdi::display_dc(a[0],a[1],a[2],a[3],false);});}
STDCALL(gdi32,CreateDCW,4){return gdi::api([&]{return gdi::display_dc(a[0],a[1],a[2],a[3],true);});}
STDCALL(gdi32,GetDCBrushColor,1){return gdi::api([&]{return gdi::dc_color(a[0],0,true,false);});}
STDCALL(gdi32,SetDCBrushColor,2){return gdi::api([&]{return gdi::dc_color(a[0],a[1],true,true);});}
STDCALL(gdi32,GetDCPenColor,1){return gdi::api([&]{return gdi::dc_color(a[0],0,false,false);});}
STDCALL(gdi32,SetDCPenColor,2){return gdi::api([&]{return gdi::dc_color(a[0],a[1],false,true);});}
STDCALL(gdi32,GetTextCharsetInfo,3){return gdi::api([&]{return gdi::text_charset(a[0],a[1],a[2]);});}
STDCALL(gdi32,GetTextCharset,1){return gdi::api([&]{return gdi::text_charset(a[0],0,0);});}
STDCALL(gdi32,GetTextMetricsA,2){return gdi::api([&]{return gdi::text_metrics(a[0],a[1],false);});}
STDCALL(gdi32,GetTextMetricsW,2){return gdi::api([&]{return gdi::text_metrics(a[0],a[1],true);});}
STDCALL(gdi32,EnumFontFamiliesA,4){return gdi::api([&]{return gdi::enum_families(c,a[0],a[1],a[2],a[3],false);});}
STDCALL(gdi32,EnumFontFamiliesW,4){return gdi::api([&]{return gdi::enum_families(c,a[0],a[1],a[2],a[3],true);});}
STDCALL(user32,GetSystemMetrics,1){return gdi::metrics(a[0]);}
