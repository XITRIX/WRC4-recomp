#pragma once
#include <string>
namespace switch_platform {
bool prompt_text(const std::string& title,const std::string& message,const std::string& initial,
                 unsigned minimum,unsigned maximum,std::string& result);
}
