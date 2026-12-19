#pragma once
#include <cstdint>

union X86Xmm {
    float f[4];
    uint32_t u[4];
    int32_t i[4];
    uint64_t q[2];
};

struct alignas(64) X86Context {
    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;
    uint32_t cf, zf, sf, of, pf;  // only live across tail calls, functions keep flags in locals
    uint32_t df;
    uint32_t xflags;  // AC and ID, kept so feature probes see them toggle
    uint32_t fs_base;
    uint32_t top;  // x87 stack top
    uint16_t fcw, fsw;
    uint32_t mxcsr;
    double st[8];
    uint64_t mm[8];
    X86Xmm xmm[8];
    // runtime owned
    uint32_t thread_handle;
    uint32_t last_icall;
    void* host;  // runtime per-context execution state (ExecState); null on a snapshot context
    // savestate ABI (fits in the tail padding: size stays 0x180)
    uint32_t pc;         // guest safepoint resume VA while parked, 0 otherwise
    uint32_t last_ret;   // return address consumed by the most recent guest ret/Return
    uint32_t resume_pc;  // one-shot entry dispatch target consumed by generated code
};

static_assert(sizeof(X86Context) == 0x180, "X86Context size is part of the snapshot ABI");
static_assert(__builtin_offsetof(X86Context, host) == 0x158, "X86Context host offset is part of the snapshot ABI");
static_assert(__builtin_offsetof(X86Context, pc) == 0x160, "X86Context pc offset is part of the snapshot ABI");
static_assert(__builtin_offsetof(X86Context, last_ret) == 0x164, "X86Context last_ret offset is part of the snapshot ABI");
static_assert(__builtin_offsetof(X86Context, resume_pc) == 0x168, "X86Context resume_pc offset is part of the snapshot ABI");

using X86Func = void(X86Context& __restrict ctx, uint8_t* base);

struct X86FuncMapping {
    uint32_t guest;
    X86Func* host;
};

// exact resume-point -> owning generated function entry (and its generated body); sorted by point, zero terminated
struct X86ResumeMapping {
    uint32_t point;
    uint32_t function;
    X86Func* body;
};

// produced by the recompiler, exported by the game code DLL
extern "C" const X86FuncMapping X86FuncMappings[];
extern "C" const X86ResumeMapping X86FuncRanges[];
extern "C" const uint32_t X86Continuations[];  // zero terminated
extern "C" const uint32_t X86CodeBase, X86CodeEnd, X86ImageBase, X86ImageEnd, X86EntryPoint, X86KernelThunk;
extern "C" const uint32_t X86BuildStamp;
