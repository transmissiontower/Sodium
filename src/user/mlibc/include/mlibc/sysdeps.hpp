#pragma once

#include <mlibc/sysdep-signatures.hpp>

namespace mlibc {

// Mandatory hooks without a Sodium implementation remain unresolved at link time.
struct SodiumSysdeps : Exit, GetPid, Yield, Read, Write, LibcLog, LibcPanic,
                       Isatty, FutexWait, FutexWake, Open, Seek, Close, ClockGet,
                       AnonAllocate, AnonFree, VmMap, VmUnmap, TpSet {};

template<typename Tag>
using Sysdeps = SysdepOf<SodiumSysdeps, Tag>;

struct SysdepTraits {
    static constexpr bool usesRtNetlink = false;
};

} // namespace mlibc
