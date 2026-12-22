// SPDX-License-Identifier: MPL-2.0
#include "gfx/deko/shader_limits.h"
#include "coffee_rectangles.inc"
#include <cassert>
#include <cstdio>
#include <vector>

int main() {
    using namespace gfxdk::shader_limits;
    unsigned count=0;
    for (const auto& module:rect_programs::slots) {
        const auto info=inspect(module.data,module.size,true);
        if(info.error) std::fprintf(stderr,"%u: %s\n",count,info.error);
        assert(!info.error && !info.vertex);
        assert(inspect(module.data,module.size).error);
        std::vector<uint8_t> record(module.data,module.data+module.size);
        record[24]=0;
        assert(inspect(record.data(),record.size(),true).error);
        record[24]=2;
        record[256]^=1;
        assert(inspect(record.data(),record.size(),true).error);
        ++count;
    }
    assert(count==32);
}
