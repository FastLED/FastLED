#pragma once

// IWYU pragma: private

// Take the primitive types from the compiler so the aliases match newlib's
// <stdint.h> on riscv-none-elf (int32_t is `long`) and the vendor header's own
// global u8/u16/u32 typedefs.
namespace fl {
typedef __INT16_TYPE__ i16;
typedef __UINT16_TYPE__ u16;
typedef __INT32_TYPE__ i32;
typedef __UINT32_TYPE__ u32;
typedef __INT64_TYPE__ i64;
typedef __UINT64_TYPE__ u64;
typedef __SIZE_TYPE__ size;
typedef __UINTPTR_TYPE__ uptr;
typedef __INTPTR_TYPE__ iptr;
typedef __PTRDIFF_TYPE__ ptrdiff;
}  // namespace fl
