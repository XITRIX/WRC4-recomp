// Guest32 MSXML DOMDocument/Element/Node ABI backed by a real XML DOM.
// Verified launcher calls: Document slots 63/65/45 (async/loadXML/root), Node
// slots 13/16 (firstChild/nextSibling), Element slot44 (getAttribute), plus
// IUnknown ownership. Unimplemented methods report E_NOTIMPL with their exact
// Win32 stack sizes. No parser validation or game settings are bypassed.
#include "msxml.h"
#include "../shim.h"
#include "../oleaut32/automation.h"
#include "../../third_party/pugixml/src/pugixml.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
namespace shim {
namespace {
constexpr uint32_t OK=0,FALSE_RESULT=1,NOT_IMPL=0x80004001,NO_INTERFACE=0x80004002,
    POINTER=0x80004003,FAIL=0x80004005,INVALID=0x80070057,OUT_OF_MEMORY=0x8007000E,
    CLASS_NOT_REGISTERED=0x80040154,NO_AGGREGATION=0x80040110;
using Guid=std::array<uint8_t,16>;
constexpr Guid guid(uint32_t first,uint16_t second,uint16_t third,std::array<uint8_t,8> tail) {
    return {uint8_t(first),uint8_t(first>>8),uint8_t(first>>16),uint8_t(first>>24),
        uint8_t(second),uint8_t(second>>8),uint8_t(third),uint8_t(third>>8),tail[0],tail[1],tail[2],tail[3],tail[4],tail[5],tail[6],tail[7]};
}
constexpr auto tail=std::array<uint8_t,8>{0xB2,0x0E,0,0xC0,0x4F,0x98,0x3E,0x60};
constexpr Guid DOM_CLASS=guid(0x2933BF90,0x7B36,0x11D2,tail),DOM_DOCUMENT=guid(0x2933BF81,0x7B36,0x11D2,tail),
    DOM_NODE=guid(0x2933BF80,0x7B36,0x11D2,tail),DOM_ELEMENT=guid(0x2933BF86,0x7B36,0x11D2,tail),
    UNKNOWN=guid(0,0,0,{0xC0,0,0,0,0,0,0,0x46}),DISPATCH=guid(0x20400,0,0,{0xC0,0,0,0,0,0,0,0x46});
bool span(uint32_t pointer,uint64_t bytes) {
    if(!pointer || uint64_t(pointer)+bytes>(uint64_t(1)<<32))return false;
    for(uint64_t at=pointer,end=uint64_t(pointer)+bytes;at<end;) {
        const auto region=rt::vm_query(uint32_t(at));const uint64_t next=uint64_t(region.base)+region.size;
        if(region.free || !region.committed || next<=at)return false;at=std::min(next,end);
    }
    return true;
}
Guid read_guid(uint32_t pointer){Guid result{};std::memcpy(result.data(),rt::host_ptr(pointer),16);return result;}
bool wide_name(uint32_t pointer,std::string& result) {
    if(!pointer)return false;
    for(uint32_t i=0;i<32768;++i) {
        const uint64_t at=uint64_t(pointer)+i*2;
        if(at>0xFFFFFFFF || !span(uint32_t(at),2))return false;
        if(!rd16(uint32_t(at))){result=from_utf16(pointer,int(i));return !result.empty();}
    }
    return false;
}
uint32_t bstr(const std::string& text) {return automation::allocate_bstr(to_utf16(text));}

struct Storage {pugi::xml_document document;};
enum class DOMKind {Document,Element,Node};
struct Object {
    DOMKind kind;uint32_t address=0,refs=1;std::shared_ptr<Storage> storage;
    pugi::xml_node node;bool asynchronous=true;
};
std::recursive_mutex mutex;
std::map<uint32_t,std::shared_ptr<Object>> objects;
unsigned argc(DOMKind kind,unsigned slot) {
    if(slot==0)return 3;if(slot<3)return 1;
    static constexpr unsigned base[]={2,3,6,9,2,2,5,2,2,2,2,2,2,2,2,7,4,3,3,2,2,3,2,2,2,2,2,2,5,2,2,2,3,3,3,2,2,2,2,6};
    if(slot<43)return base[slot-3];
    static constexpr unsigned document[]={2,2,2,2,3,2,3,3,3,4,3,3,3,8,3,6,2,2,2,2,2,1,3,5,2,2,2,2,2,2,5,5,5};
    static constexpr unsigned element[]={2,3,6,2,3,3,3,3,1};
    if(kind==DOMKind::Document && slot<76)return document[slot-43];
    if(kind==DOMKind::Element && slot<52)return element[slot-43];
    return 0;
}
uint32_t method(DOMKind kind,unsigned slot,const Args& args);
template<DOMKind K,unsigned Slot>void entry(X86* cpu) {
    const Args args{cpu};uint32_t result;
    try {std::lock_guard lock(mutex);result=method(K,Slot,args);}
    catch(const std::bad_alloc&){result=OUT_OF_MEMORY;}
    cpu->eax=result;cpu->esp+=4+4*argc(K,Slot);
}
template<DOMKind K,size_t...I>auto entries(std::index_sequence<I...>){return std::array<recomp_fn,sizeof...(I)>{&entry<K,I>...};}
template<DOMKind K,size_t Count>uint32_t table() {
    static const uint32_t address=[] {
        const auto functions=entries<K>(std::make_index_sequence<Count>{});
        const auto result=rt::heap_alloc(uint32_t(Count*4),false);if(!result)throw std::bad_alloc();
        for(unsigned i=0;i<Count;++i)wr32(result+4*i,rt::alloc_thunk(functions[i]));return result;
    }();return address;
}
uint32_t new_object(DOMKind kind,const std::shared_ptr<Storage>& storage,pugi::xml_node node={}) {
    // A repeated query of the same node preserves COM IUnknown identity.
    if(kind!=DOMKind::Document)for(const auto& [address,object]:objects)
        if(object->kind==kind && object->storage==storage && object->node==node){++object->refs;return address;}
    auto object=std::make_shared<Object>();object->kind=kind;object->storage=storage;object->node=node;
    const uint32_t vtable=kind==DOMKind::Document?table<DOMKind::Document,76>():kind==DOMKind::Element?table<DOMKind::Element,52>():table<DOMKind::Node,43>();
    object->address=rt::heap_alloc(4,false);if(!object->address)throw std::bad_alloc();wr32(object->address,vtable);
    objects.emplace(object->address,object);return object->address;
}
uint32_t return_node(const std::shared_ptr<Object>& object,pugi::xml_node node,uint32_t output) {
    if(!span(output,4))return POINTER;wr32(output,0);if(!node)return FALSE_RESULT;
    wr32(output,new_object(node.type()==pugi::node_element?DOMKind::Element:DOMKind::Node,object->storage,node));return OK;
}
uint32_t query(const std::shared_ptr<Object>& object,uint32_t iid,uint32_t output) {
    if(!span(output,4))return POINTER;wr32(output,0);if(!span(iid,16))return POINTER;
    const auto wanted=read_guid(iid);
    if(wanted!=UNKNOWN && wanted!=DISPATCH && wanted!=DOM_NODE &&
       !(object->kind==DOMKind::Document && wanted==DOM_DOCUMENT) && !(object->kind==DOMKind::Element && wanted==DOM_ELEMENT))return NO_INTERFACE;
    ++object->refs;wr32(output,object->address);return OK;
}
uint32_t load_xml(const std::shared_ptr<Object>& object,uint32_t xml,uint32_t output) {
    if(!span(output,2))return POINTER;wr16(output,0);
    auto storage=std::make_shared<Storage>();object->storage=storage;object->node={};
    if(!xml)return FALSE_RESULT;
    if(xml<4 || !span(xml-4,4))return INVALID;
    const uint32_t bytes=rd32(xml-4);
    if((bytes&1) || bytes>(16u<<20) || !span(xml,uint64_t(bytes)+2))return INVALID;
    // Reject malformed UTF-16 and characters XML 1.0 cannot represent. The
    // BSTR length, rather than a NUL scan, defines the complete XML input.
    for(uint32_t i=0;i<bytes/2;++i) {
        const uint16_t ch=rd16(xml+i*2);
        if(ch<0x20 && ch!=9 && ch!=10 && ch!=13)return FALSE_RESULT;
        if(ch==0xFFFE || ch==0xFFFF || (ch>=0xDC00 && ch<=0xDFFF))return FALSE_RESULT;
        if(ch>=0xD800 && ch<=0xDBFF) {
            if(++i>=bytes/2)return FALSE_RESULT;
            const uint16_t low=rd16(xml+i*2);if(low<0xDC00 || low>0xDFFF)return FALSE_RESULT;
        }
    }
    // The supported loadXML path never opens URLs, external DTDs or files.
    // DTD validation/entity resolution are outside this bounded DOM subset.
    const auto text=from_utf16(xml,int(bytes/2));
    if(text.find("<!DOCTYPE")!=std::string::npos)return FALSE_RESULT;
    const auto result=storage->document.load_buffer(rt::host_ptr(xml),bytes,
        pugi::parse_default|pugi::parse_comments|pugi::parse_pi|pugi::parse_declaration,pugi::encoding_utf16_le);
    if(!result){storage->document.reset();return FALSE_RESULT;}
    unsigned roots=0;for(const auto node:storage->document.children())if(node.type()==pugi::node_element)++roots;
    if(roots!=1){storage->document.reset();return FALSE_RESULT;}
    wr16(output,0xFFFF);return OK;
}
uint32_t method(DOMKind kind,unsigned slot,const Args& args) {
    const auto found=objects.find(args[0]);if(found==objects.end() || found->second->kind!=kind)return POINTER;
    const auto object=found->second;
    if(slot==0)return query(object,args[1],args[2]);
    if(slot==1)return ++object->refs;
    if(slot==2){const uint32_t count=--object->refs;if(!count){objects.erase(found);rt::heap_free(object->address);}return count;}
    if(slot==3){if(!span(args[1],4))return POINTER;wr32(args[1],0);return OK;}
    if(slot==4)return 0x8002000B; // DISP_E_BADINDEX: no type library.
    if(slot==5)return 0x80020006; // DISP_E_UNKNOWNNAME.
    if(slot==6)return 0x80020003; // DISP_E_MEMBERNOTFOUND.
    const auto node=kind==DOMKind::Document?pugi::xml_node(object->storage->document):object->node;
    if(slot==13)return return_node(object,node.first_child(),args[1]);
    if(slot==16)return return_node(object,node.next_sibling(),args[1]);
    if(kind==DOMKind::Document) {
        if(slot==45)return return_node(object,object->storage->document.document_element(),args[1]);
        if(slot==62){if(!span(args[1],2))return POINTER;wr16(args[1],object->asynchronous?0xFFFF:0);return OK;}
        if(slot==63){object->asynchronous=int16_t(args[1])!=0;return OK;}
        if(slot==65)return load_xml(object,args[1],args[2]);
    }
    if(kind==DOMKind::Element && slot==44) {
        if(!span(args[2],16))return POINTER;std::memset(rt::host_ptr(args[2]),0,16);
        std::string name;if(!wide_name(args[1],name))return INVALID;
        const auto attribute=node.attribute(name.c_str());
        if(!attribute){wr16(args[2],1);return FALSE_RESULT;} // VT_NULL for missing.
        const uint32_t value=bstr(attribute.value());if(!value)return OUT_OF_MEMORY;
        wr16(args[2],8);wr32(args[2]+8,value);return OK; // PE32 VARIANT, VT_BSTR.
    }
    return NOT_IMPL;
}
}
uint32_t msxml_create_instance(uint32_t clsid,uint32_t outer,uint32_t context,uint32_t iid,uint32_t output) {
    if(!span(clsid,16))return POINTER;
    if(read_guid(clsid)!=DOM_CLASS)return CLASS_NOT_REGISTERED;
    if(!span(output,4))return POINTER;wr32(output,0);
    if(outer)return NO_AGGREGATION;if(!(context&1))return CLASS_NOT_REGISTERED;
    if(!span(iid,16))return POINTER;
    const auto wanted=read_guid(iid);
    if(wanted!=UNKNOWN && wanted!=DISPATCH && wanted!=DOM_NODE && wanted!=DOM_DOCUMENT)return NO_INTERFACE;
    try {std::lock_guard lock(mutex);wr32(output,new_object(DOMKind::Document,std::make_shared<Storage>()));return OK;}
    catch(const std::bad_alloc&){return OUT_OF_MEMORY;}
}
}
