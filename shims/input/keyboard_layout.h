#pragma once
// The virtual Windows desktop currently exposes one en-US QWERTY layout.
// PC set-1 codes include E0/E1 prefixes for MapVirtualKey's extended modes.
// No dead-key, AltGr, IME or Alt+numpad state machine is advertised here.
#include <cstdint>

namespace shim::keyboard_layout {
constexpr uint32_t kUsLayout=0x04090409;
struct Key {uint16_t vk,scan;char16_t plain,shift;};
inline constexpr Key keys[]={
 {0x1B,0x01,27,27},{'1',0x02,u'1',u'!'},{'2',0x03,u'2',u'@'},{'3',0x04,u'3',u'#'},
 {'4',0x05,u'4',u'$'},{'5',0x06,u'5',u'%'},{'6',0x07,u'6',u'^'},{'7',0x08,u'7',u'&'},
 {'8',0x09,u'8',u'*'},{'9',0x0A,u'9',u'('},{'0',0x0B,u'0',u')'},
 {0xBD,0x0C,u'-',u'_'},{0xBB,0x0D,u'=',u'+'},{0x08,0x0E,8,8},{0x09,0x0F,9,9},
 {'Q',0x10,u'q',u'Q'},{'W',0x11,u'w',u'W'},{'E',0x12,u'e',u'E'},{'R',0x13,u'r',u'R'},
 {'T',0x14,u't',u'T'},{'Y',0x15,u'y',u'Y'},{'U',0x16,u'u',u'U'},{'I',0x17,u'i',u'I'},
 {'O',0x18,u'o',u'O'},{'P',0x19,u'p',u'P'},{0xDB,0x1A,u'[',u'{'},{0xDD,0x1B,u']',u'}'},
 {0x0D,0x1C,13,13},{0xA2,0x1D,0,0},
 {'A',0x1E,u'a',u'A'},{'S',0x1F,u's',u'S'},{'D',0x20,u'd',u'D'},{'F',0x21,u'f',u'F'},
 {'G',0x22,u'g',u'G'},{'H',0x23,u'h',u'H'},{'J',0x24,u'j',u'J'},{'K',0x25,u'k',u'K'},
 {'L',0x26,u'l',u'L'},{0xBA,0x27,u';',u':'},{0xDE,0x28,u'\'',u'"'},{0xC0,0x29,u'`',u'~'},
 {0xA0,0x2A,0,0},{0xDC,0x2B,u'\\',u'|'},{'Z',0x2C,u'z',u'Z'},{'X',0x2D,u'x',u'X'},
 {'C',0x2E,u'c',u'C'},{'V',0x2F,u'v',u'V'},{'B',0x30,u'b',u'B'},{'N',0x31,u'n',u'N'},
 {'M',0x32,u'm',u'M'},{0xBC,0x33,u',',u'<'},{0xBE,0x34,u'.',u'>'},{0xBF,0x35,u'/',u'?'},
 {0xA1,0x36,0,0},{0x6A,0x37,u'*',u'*'},{0xA4,0x38,0,0},{0x20,0x39,u' ',u' '},
 {0x14,0x3A,0,0},{0x70,0x3B,0,0},{0x71,0x3C,0,0},{0x72,0x3D,0,0},
 {0x73,0x3E,0,0},{0x74,0x3F,0,0},{0x75,0x40,0,0},{0x76,0x41,0,0},
 {0x77,0x42,0,0},{0x78,0x43,0,0},{0x79,0x44,0,0},{0x90,0xE045,0,0},{0x91,0x46,0,0},
 {0x67,0x47,u'7',u'7'},{0x68,0x48,u'8',u'8'},{0x69,0x49,u'9',u'9'},{0x6D,0x4A,u'-',u'-'},
 {0x64,0x4B,u'4',u'4'},{0x65,0x4C,u'5',u'5'},{0x66,0x4D,u'6',u'6'},{0x6B,0x4E,u'+',u'+'},
 {0x61,0x4F,u'1',u'1'},{0x62,0x50,u'2',u'2'},{0x63,0x51,u'3',u'3'},
 {0x60,0x52,u'0',u'0'},{0x6E,0x53,u'.',u'.'},{0xE2,0x56,u'\\',u'|'},
 {0x7A,0x57,0,0},{0x7B,0x58,0,0},{0x7C,0x64,0,0},{0x7D,0x65,0,0},
 {0x7E,0x66,0,0},{0x7F,0x67,0,0},{0x80,0x68,0,0},{0x81,0x69,0,0},
 {0x82,0x6A,0,0},{0x83,0x6B,0,0},{0x84,0x6C,0,0},{0x85,0x6D,0,0},
 {0x86,0x6E,0,0},{0x87,0x76,0,0},
 {0x0D,0xE01C,13,13},{0xA3,0xE01D,0,0},{0x6F,0xE035,u'/',u'/'},
 {0x2C,0xE037,0,0},{0xA5,0xE038,0,0},{0x24,0xE047,0,0},{0x26,0xE048,0,0},
 {0x21,0xE049,0,0},{0x25,0xE04B,0,0},{0x27,0xE04D,0,0},{0x23,0xE04F,0,0},
 {0x28,0xE050,0,0},{0x22,0xE051,0,0},{0x2D,0xE052,0,0},{0x2E,0xE053,0,0},
 {0x5B,0xE05B,0,0},{0x5C,0xE05C,0,0},{0x5D,0xE05D,0,0},{0x13,0xE11D,0,0},{0x03,0xE046,3,3},
 {0xAD,0xE020,0,0},{0xAE,0xE02E,0,0},{0xAF,0xE030,0,0},
 {0xB0,0xE019,0,0},{0xB1,0xE010,0,0},{0xB2,0xE024,0,0},{0xB3,0xE022,0,0}
};
inline uint32_t generic(uint32_t vk){if(vk==0xA0||vk==0xA1)return 0x10;if(vk==0xA2||vk==0xA3)return 0x11;if(vk==0xA4||vk==0xA5)return 0x12;return vk;}
inline const Key* key_for_vk(uint32_t vk){if(vk==0x10)vk=0xA0;if(vk==0x11)vk=0xA2;if(vk==0x12)vk=0xA4;for(const auto& key:keys)if(key.vk==vk)return &key;return nullptr;}
inline uint32_t map_virtual_key(uint32_t code,uint32_t type){
    if(type==0||type==4){const auto* k=key_for_vk(code);if(!k)return 0;if(type==0&&code==0x13)return 0x45;return type==4?k->scan:k->scan&255;}
    if(type==1||type==3){
        // Without keyboard toggle state, legacy numpad scan codes identify
        // navigation VKs. VK_NUMPADn still maps to those physical codes above.
        switch(code){case 0x45:return 0x90;case 0x47:return 0x24;case 0x48:return 0x26;case 0x49:return 0x21;
            case 0x4B:return 0x25;case 0x4C:return 0x0C;case 0x4D:return 0x27;case 0x4F:return 0x23;
            case 0x50:return 0x28;case 0x51:return 0x22;case 0x52:return 0x2D;case 0x53:return 0x2E;}
        for(const auto& k:keys)if(k.scan==code)return type==1?generic(k.vk):k.vk;return 0;
    }
    if(type==2){if(code>='A'&&code<='Z')return code;const auto* k=key_for_vk(code);return k?k->plain:0;}
    return 0;
}
// Translation has no mutable state: repeated queries do not consume a key.
// A null state represents no modifiers. Num/Scroll toggle bits are ignored,
// matching ToUnicode; callers choose VK_NUMPADn vs VK_HOME etc themselves.
inline bool unicode(uint32_t vk,uint32_t scan,const uint8_t* state,uint32_t flags,char16_t& out){
    if(vk>255 || (scan&0x8000u) || (flags&~5u))return false;
    auto down=[&](uint32_t key){return state&&(state[key]&0x80);};
    const bool shift=down(0x10)||down(0xA0)||down(0xA1);
    const bool control=down(0x11)||down(0xA2)||down(0xA3);
    const bool alt=down(0x12)||down(0xA4)||down(0xA5);
    if(alt)return false; // No en-US AltGr/Alt+numpad composition is provided.
    if(control){
        if(vk>='A'&&vk<='Z'){out=char16_t(vk-'A'+1);return true;}
        if(vk==0x20){out=32;return true;}
        if(shift&&vk=='2'){out=0;return true;}if(shift&&vk=='6'){out=30;return true;}
        if(shift&&vk==0xBD){out=31;return true;}
        if(vk==0xDB){out=27;return true;}if(vk==0xDC||vk==0xE2){out=28;return true;}
        if(vk==0xDD){out=29;return true;}if(vk==0x08){out=127;return true;}
        if(vk==0x0D){out=10;return true;}if(vk==0x1B){out=27;return true;}
        if(vk==0x03){out=3;return true;}return false;
    }
    const auto* key=key_for_vk(vk);if(!key||!key->plain)return false;
    const bool caps=state&&(state[0x14]&1);
    out=(vk>='A'&&vk<='Z')?(shift!=caps?key->shift:key->plain):(shift?key->shift:key->plain);return true;
}
}
