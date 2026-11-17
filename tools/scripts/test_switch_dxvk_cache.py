#!/usr/bin/env python3
"""Test the actual patched DXVK cache reader using synthetic data, without a GPU."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'build/src/dxvk-switch'


def method(code, name):
    start = code.index('  bool DxvkShaderCache::' + name + '(')
    end = code.index('{', start) + 1
    depth = 1
    while depth:
        depth += (code[end] == '{') - (code[end] == '}')
        end += 1
    return code[start:end]


class SwitchDxvkCache(unittest.TestCase):
    def test_torn_synthetic_cache_rejects_unbounded_allocation(self):
        if not (SOURCE / 'src/dxvk/dxvk_shader_cache.cpp').is_file():
            self.skipTest('Prepare DXVK sources first, or pass --source-dir; no SDK or captured game cache is needed')
        if not shutil.which('c++'):
            self.skipTest('Host C++ compiler is unavailable')
        code = (SOURCE / 'src/dxvk/dxvk_shader_cache.cpp').read_text()
        harness = r'''#include <array>
#include <optional>
#include <string>
#include <queue>
#include <type_traits>
#include <unordered_map>
#include <vector>
#include "src/util/thread.h"
#include "src/util/util_env.h"
#include "src/util/util_file.h"
#include "src/dxvk/dxvk_shader_ir.h"
#define private public
#include "src/dxvk/dxvk_shader_cache.h"
#undef private
#include <cassert>
#include <iostream>
namespace dxvk {
''' + method(code, 'readShaderXfbInfo') + '\n' + method(code, 'readShaderLutKey') + r'''
}
using Cache = dxvk::DxvkShaderCache;
using namespace dxvk::util;
int main(int argc, char** argv) {
  {
    File output(argv[1], FileFlags(FileFlag::AllowWrite, FileFlag::Truncate));
    assert(output.append(4, "DXVK"));
    assert(output.size() == 4);
    assert(Cache::writeString(output, "synthetic-host-regression"));
    Cache::LutKey key{};
    auto writeKey = [&](uint32_t count) {
      return Cache::writeString(output, "synthetic-shader")
          && Cache::write(output, key.createInfo.options)
          && Cache::write(output, key.createInfo.flatShadingInputs)
          && Cache::write(output, key.createInfo.rasterizedStream)
          && Cache::write(output, count);
    };
    assert(writeKey(0));
    Cache::LutEntry entry{};
    assert(Cache::write(output, entry));
    // A torn cache tail must reject this count before resizing xfbEntries.
    assert(writeKey(UINT32_MAX));
    assert(output.flush());
  }
  File file(argv[1], FileFlag::AllowRead);
  size_t offset = 0;
  Cache::LutHeader header;
  assert(Cache::readBytes(file, header.magic.data(), offset, 4));
  assert(Cache::readString(file, offset, header.versionString));
  Cache::LutKey good;
  Cache::LutEntry entry;
  assert(Cache::readShaderLutKey(file, offset, good));
  assert(Cache::read(file, offset, entry));
  assert(good.name == "synthetic-shader");
  Cache::LutKey torn;
  assert(!Cache::readShaderLutKey(file, offset, torn));
  assert(torn.createInfo.xfbEntries.empty());
  size_t overflow = SIZE_MAX - 1;
  char bytes[8];
  assert(!Cache::readBytes(file, bytes, overflow, 8));
  assert(overflow == SIZE_MAX - 1);
  std::cout << "Synthetic valid/torn cache and overflow checks passed\n";
}
'''
        with tempfile.TemporaryDirectory(prefix='wrc4-cache-') as directory:
            work = Path(directory)
            (work / 'test.cpp').write_text(harness)
            includes = [SOURCE, SOURCE / 'include/native/windows', SOURCE / 'include/native/directx',
                        SOURCE / 'include/vulkan/include', SOURCE / 'include/spirv/include',
                        SOURCE / 'subprojects/dxbc-spirv']
            command = ['c++', '-std=c++20', '-fms-extensions', '-fsanitize=address,undefined', '-g']
            command += ['-I' + str(include) for include in includes]
            command += [str(work / 'test.cpp'), str(SOURCE / 'src/util/util_file.cpp'), '-o', str(work / 'test')]
            subprocess.run(command, check=True)
            subprocess.run([str(work / 'test'), str(work / 'synthetic.lut')], check=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument('--source-dir', type=Path, default=SOURCE)
    args, remaining = parser.parse_known_args()
    SOURCE = args.source_dir
    unittest.main(argv=[sys.argv[0], *remaining])
