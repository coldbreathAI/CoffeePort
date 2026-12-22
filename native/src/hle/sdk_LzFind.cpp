// SPDX-License-Identifier: MPL-2.0
// Compile the upstream single-threaded codec as a separate translation unit.
#define Z7_ST
#include "lzma_sdk/CpuArch.h"
#if defined(MY_CPU_ARM64)
#define FORCE_LZFIND_SATUR_SUB_128
#else
// Portable host tests use the scalar matcher, without probing host CPU features.
#undef MY_CPU_X86_OR_AMD64
#endif
#include "lzma_sdk/LzFind.c"
