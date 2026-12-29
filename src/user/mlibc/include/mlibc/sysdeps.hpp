#pragma once

#include <mlibc/sysdep-signatures.hpp>

namespace mlibc {

// These hooks are required by mlibc. Users of them must link the Sodium
// implementations; the bootstrap archive deliberately provides no dummy hooks.
struct SodiumSysdeps : Exit, Isatty, FutexWait, FutexWake, Open, Read, Write, Seek, Close,
                       ClockGet, LibcLog, LibcPanic, AnonAllocate, AnonFree,
                       VmMap, VmUnmap, TpSet {};

template<typename Tag>
using Sysdeps = SysdepOf<SodiumSysdeps, Tag>;

struct SysdepTraits {
    static constexpr bool usesRtNetlink = false;
};

} // namespace mlibc
