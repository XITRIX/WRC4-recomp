#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace vfs::device_path {
// Host devoptab paths are not Windows drives or POSIX absolute paths. Only the
// verified SD filesystem is writable; reject ambiguous/unsupported spellings.
inline std::string canonical_sdmc(std::string_view input) {
    const auto colon=input.find(':');
    if(colon==std::string_view::npos || colon!=4 || input.size()<6)return {};
    auto lower=[](char c){return c>='A'&&c<='Z'?char(c-'A'+'a'):c;};
    if(lower(input[0])!='s'||lower(input[1])!='d'||lower(input[2])!='m'||lower(input[3])!='c'
       || (input[5]!='/' && input[5]!='\\'))return {};
    std::vector<std::string> parts;
    std::string part;
    auto append=[&] {
        if(part.empty()||part=="."){part.clear();return true;}
        if(part==".."){if(parts.empty())return false;parts.pop_back();part.clear();return true;}
        // FAT aliases trailing dots/spaces. Fail closed rather than treating
        // their spelling as a different, writable neighbour of the install.
        if(part.back()=='.'||part.back()==' ')return false;
        parts.push_back(part);part.clear();return true;
    };
    for(size_t i=6;i<=input.size();++i) {
        const char c=i==input.size()?'/':input[i];
        if(c=='/'||c=='\\'){if(!append())return {};continue;}
        // Current private roots/Win32 profile paths are ASCII. A complete SD
        // Unicode case fold is unavailable, so never grant writes using one.
        if(static_cast<unsigned char>(c)<32||static_cast<unsigned char>(c)>=127||c==':')return {};
        part+=lower(c);
    }
    std::string result="sdmc:/";
    for(size_t i=0;i<parts.size();++i){if(i)result+='/';result+=parts[i];}
    return result;
}
inline bool inside(std::string_view path,std::string_view root) {
    if(root.empty())return false;
    if(path==root)return true;
    if(path.size()<=root.size()||path.substr(0,root.size())!=root)return false;
    return root.back()=='/'||path[root.size()]=='/';
}
}
