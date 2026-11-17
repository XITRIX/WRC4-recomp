#pragma once
#include <string>
namespace vfs {
// Canonical containment identity, not necessarily the spelling to open. POSIX
// resolves real links; the verified link-free SD device uses mount semantics.
std::string canonical_host_path(const std::string& path);
bool host_path_inside(const std::string& path,const std::string& root);
}
