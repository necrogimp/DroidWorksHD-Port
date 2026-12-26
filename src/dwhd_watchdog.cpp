#include "dwhd_watchdog.h"
#include <atomic>
#include <stdio.h>
#include <string.h>

namespace DWHD {

static HANDLE               g_wdThread = nullptr;
static HANDLE               g_mainThread = nullptr;
static std::atomic<bool>    g_wdExit{false};
static std::atomic<DWORD>   g_lastBeatMs{0};
static std::atomic<const char*> g_lastPhase{"init"};
static std::atomic<uint32_t> g_cntFlip{0};
static std::atomic<uint32_t> g_cntPrim{0};
static std::atomic<uint32_t> g_cntTick{0};
static std::atomic<uint32_t> g_cnt3D{0};
static DWORD                g_lastBeatLocalMs = 0;
static const char*          g_prevPhaseLocal = "init";

static void FormatAddrModule(uintptr_t addr, char* out, size_t outSz) {
    HMODULE hMod = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)addr, &hMod) && hMod) {
        char path[MAX_PATH] = {0};
        if (GetModuleFileNameA(hMod, path, MAX_PATH)) {
            const char* base = strrchr(path, '\\');
            base = base ? base + 1 : path;
            uintptr_t off = addr - (uintptr_t)hMod;
            _snprintf_s(out, outSz, _TRUNCATE, "%s+0x%06lX (0x%08lX)", base, (unsigned long)off, (unsigned long)addr);
            return;
        }
    }
    _snprintf_s(out, outSz, _TRUNCATE, "0x%08lX", (unsigned long)addr);
}

static void DumpMainThreadSnapshot(DWORD stallMs) {
    if (!g_mainThread) return;

    const char* phase = g_lastPhase.load();
    DWHD_Log("!!! [WATCHDOG] FREEZE DETECTED: %lu ms without heartbeat! lastPhase='%s' (flips=%u prim=%u ticks=%u 3d=%u)",
             (unsigned long)stallMs, phase ? phase : "?",
             g_cntFlip.load(), g_cntPrim.load(), g_cntTick.load(), g_cnt3D.load());

    if (SuspendThread(g_mainThread) == (DWORD)-1) {
        DWHD_Log("    [WATCHDOG] SuspendThread failed (err=%lu)", GetLastError());
        return;
    }

    CONTEXT ctx = {};
    ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    bool gotCtx = (GetThreadContext(g_mainThread, &ctx) != 0);

    // Copy stack memory safely while suspended so we hold suspension for < 0.1 ms
    uintptr_t eip = ctx.Eip;
    uintptr_t esp = ctx.Esp;
    uintptr_t ebp = ctx.Ebp;
    uintptr_t ebpChain[12] = {};
    int ebpCount = 0;
    uintptr_t rawStack[24] = {};
    int rawCount = 0;

    if (gotCtx) {
        __try {
            uintptr_t curEbp = ebp;
            for (int i = 0; i < 12; ++i) {
                if (curEbp < esp || curEbp > esp + 0x40000 || (curEbp & 3) != 0) break;
                uintptr_t nextEbp = *(uintptr_t*)(curEbp);
                uintptr_t retAddr = *(uintptr_t*)(curEbp + 4);
                if (retAddr == 0) break;
                ebpChain[ebpCount++] = retAddr;
                if (nextEbp <= curEbp) break;
                curEbp = nextEbp;
            }
            for (int i = 0; i < 24; ++i) {
                uintptr_t v = *(uintptr_t*)(esp + i * 4);
                rawStack[rawCount++] = v;
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {
        }
    }

    ResumeThread(g_mainThread);

    if (gotCtx) {
        char eipStr[128];
        FormatAddrModule(eip, eipStr, sizeof(eipStr));
        DWHD_Log("    EIP=%s", eipStr);
        DWHD_Log("    EAX=%08lX EBX=%08lX ECX=%08lX EDX=%08lX ESI=%08lX EDI=%08lX EBP=%08lX ESP=%08lX",
                 ctx.Eax, ctx.Ebx, ctx.Ecx, ctx.Edx, ctx.Esi, ctx.Edi, ctx.Ebp, ctx.Esp);
        if (ebpCount > 0) {
            DWHD_Log("    EBP Backtrace (%d frames):", ebpCount);
            for (int i = 0; i < ebpCount; ++i) {
                char s[128];
                FormatAddrModule(ebpChain[i], s, sizeof(s));
                DWHD_Log("      #%02d %s", i, s);
            }
        }
        // Also log any code-looking return addresses on stack (catches FPO functions without EBP frames!)
        int logged = 0;
        for (int i = 0; i < rawCount && logged < 10; ++i) {
            uintptr_t v = rawStack[i];
            if (v >= 0x00401000 && v < 0x7FFF0000) {
                HMODULE hMod = nullptr;
                if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       (LPCSTR)v, &hMod) && hMod) {
                    char s[128];
                    FormatAddrModule(v, s, sizeof(s));
                    DWHD_Log("      [ESP+%02X] %s", i * 4, s);
                    logged++;
                }
            }
        }
    }
}

static DWORD WINAPI WatchdogThreadProc(LPVOID) {
    DWORD lastAliveLog = GetTickCount();
    DWORD lastFreezeDump = 0;

    while (!g_wdExit.load()) {
        Sleep(500);
        if (g_wdExit.load()) break;

        DWORD now = GetTickCount();
        DWORD beat = g_lastBeatMs.load();
        if (beat == 0) continue;

        DWORD sinceBeat = now - beat;
        if (sinceBeat >= 2000) {
            if (now - lastFreezeDump >= 3000) {
                lastFreezeDump = now;
                DumpMainThreadSnapshot(sinceBeat);
            }
        } else if (now - lastAliveLog >= 5000) {
            lastAliveLog = now;
            DWHD_Log("[WD ALIVE] flips=%u prim=%u ticks=%u 3d=%u lastPhase='%s'",
                     g_cntFlip.load(), g_cntPrim.load(), g_cntTick.load(), g_cnt3D.load(),
                     g_lastPhase.load() ? g_lastPhase.load() : "?");
        }
    }
    return 0;
}

void Watchdog_Start() {
    if (g_wdThread) return;
    g_mainThread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                              FALSE, GetCurrentThreadId());
    g_lastBeatMs.store(GetTickCount());
    g_lastBeatLocalMs = GetTickCount();
    g_wdExit.store(false);
    g_wdThread = CreateThread(nullptr, 0, WatchdogThreadProc, nullptr, 0, nullptr);
    DWHD_Log("Freeze Watchdog started (mainTID=%lu)", (unsigned long)GetCurrentThreadId());
}

void Watchdog_Stop() {
    g_wdExit.store(true);
    // Avoid blocking WaitForSingleObject under DllMain
}

void Watchdog_Beat(const char* phase) {
    DWORD now = GetTickCount();
    if (g_lastBeatLocalMs != 0) {
        DWORD dt = now - g_lastBeatLocalMs;
        if (dt >= 350 && dt < 600000) {
            DWHD_Log("[WD HITCH] %lu ms gap (%s -> %s)",
                     (unsigned long)dt, g_prevPhaseLocal ? g_prevPhaseLocal : "?", phase ? phase : "?");
        }
    }
    g_lastBeatLocalMs = now;
    g_prevPhaseLocal = phase;
    g_lastPhase.store(phase);
    g_lastBeatMs.store(now);
}

void Watchdog_CountFlip()       { g_cntFlip.fetch_add(1); }
void Watchdog_CountPrimaryBlt() { g_cntPrim.fetch_add(1); }
void Watchdog_CountTick()       { g_cntTick.fetch_add(1); }
void Watchdog_Count3DPass()     { g_cnt3D.fetch_add(1); }

} // namespace DWHD
