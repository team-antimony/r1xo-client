/* tersafe_bypass.c (3.19 only) --- runtime unpack + signature patch.
 *
 * Launches the *real packed* codoMP_client_shipRetail.exe instead of a pre-unpacked image: the
 * launcher no longer runs patch_mem_319 (fixed VAs do not exist in a packed exe), so we defeat the
 * Tencent protection module (dwTencentInit = sub_642620) from inside the live process, after the
 * packer has decompressed .text, located by signature instead of absolute address.
 *
 * Gate: the launcher sets R1MOD_RUNTIME_UNPACK_319=1 (r1xo.ini runtime_unpack_319=1) and injects
 * us at the entry-point hold, before the game's code runs. install() then inline-hooks two kernel32
 * exports *in kernel32's own code* (not the game's IAT, which the packer rebuilds during unpack):
 *
 *   GetModuleHandleA("TerSafe.dll") -> NULL   (force the LoadLibrary path, never the "already loaded"
 *                                              branch), reproducing the first static patch's effect:
 *                                              the protection-object pointer (dword_82E1584) stays NULL.
 *   LoadLibraryA("TerSafe.dll")     -> NULL   and, at this exact instant (fired from inside
 *                                              dwTencentInit, so .text is fully unpacked), signature-
 *                                              scan the caller for the second static patch site and
 *                                              apply it: the "object is NULL" branch (jz 0x64285A, the
 *                                              no-protection error/telemetry branch) is redirected past
 *                                              the NULL-deref virtual call, continuing the function.
 *
 * The two static patches this reproduces at runtime (re-derived from our unpacked image, base
 * 0x400000), for reference:
 *   0x642752  push "TerSafe.dll"  -> jmp 0x642785   (object ptr left NULL)   == GetModuleHandleA/LoadLibraryA NULL
 *   0x64278E  jz 0x64285A         -> jmp 0x6427D7+nop (skip the vcall and the error branch) == the signature patch below
 *
 * The signature (unique in .text of the 1649370 image, and build-agnostic -- no absolute addresses,
 * import slots or string pointers):
 *   A3 ?? ?? ?? ??   mov  dword_XXXX, eax      (store the object pointer)
 *   85 C0            test eax, eax
 *   0F 84 ?? ?? ?? ? jz   rel32                <-- patch this 6-byte insn
 *   B8 01 00 00 00   mov  eax, 1
 * The jz is at match+7. The landing is the instruction right after the virtual call: the first
 * FF D2 (call edx) following the jz, +2 (0x6427D5 -> 0x6427D7 in our image). Computing the landing
 * from FF D2 rather than a fixed offset keeps it correct if the span shifts on another sub-build. */

#include "../std_include.h"
#include "components.h"

/* kernel32 export prologue we steal: mov edi,edi; push ebp; mov ebp,esp -- the hotpatch prologue,
 * five bytes, no relative operands, so it replays verbatim from a trampoline. We refuse to hook an
 * export that does not start with it (a corrupt hook is worse than no bypass; the static route stays). */
static const unsigned char PROLOGUE5[5] = {0x8B, 0xFF, 0x55, 0x8B, 0xEC};

static void *g_loadlib_tramp;   /* -> original LoadLibraryA body (prologue + jmp orig+5) */
static void *g_getmod_tramp;    /* -> original GetModuleHandleA body */
static volatile LONG g_patched; /* 1 once the signature patch has actually been applied */
static volatile LONG g_loadlib_hits;

/* 1 when s names TerSafe.dll (case-insensitive, by base name). */
static int is_tersafe(const char *s)
{
    const char *base;
    if (!s)
        return 0;
    base = strrchr(s, '\\');
    base = base ? base + 1 : s;
    {
        const char *fwd = strrchr(base, '/');
        if (fwd)
            base = fwd + 1;
    }
    return _stricmp(base, "TerSafe.dll") == 0;
}

/* The committed, executable memory region that contains addr, as [base, base+size), or 0/0. The packed
 * exe runs its unpacked code from a VirtualAlloc'd region (not the PE's .text), so we locate the patch
 * site by the region the LoadLibraryA caller actually lives in, not by any module's section table. */
static void exec_region_of(uintptr_t addr, uintptr_t *lo, uintptr_t *hi)
{
    MEMORY_BASIC_INFORMATION mbi;
    *lo = *hi = 0;
    if (!VirtualQuery((const void *)addr, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
        !(mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        return;
    *lo = (uintptr_t)mbi.BaseAddress;
    *hi = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
}

/* match the 18-byte PATCH #2 mask at p (wildcards at the two rel32/address fields). */
static int mask_at(const unsigned char *p)
{
    return p[0] == 0xA3 && p[5] == 0x85 && p[6] == 0xC0 && p[7] == 0x0F && p[8] == 0x84 &&
           p[13] == 0xB8 && p[14] == 0x01 && p[15] == 0x00 && p[16] == 0x00 && p[17] == 0x00;
}

/* Apply the signature patch. ret_addr is the LoadLibraryA return site inside dwTencentInit, so the
 * jz is a short forward scan away. Patches at most once. */
static void tersafe_apply_patch(uintptr_t ret_addr)
{
    uintptr_t clo, chi, scan, sstart, send, jz, v, vend, land;
    unsigned char *mp = NULL;
    DWORD old;
    int rel;

    LONG hit = InterlockedIncrement(&g_loadlib_hits);
    if (hit <= 10)
        log_debug("tersafe", "LoadLibraryA hit #%ld from 0x%08x\n", (long)hit, (unsigned)ret_addr);

    if (InterlockedCompareExchange(&g_patched, 1, 0) != 0)
        return; /* already patched or in progress */

    exec_region_of(ret_addr, &clo, &chi);
    if (!clo) {
        log_warn("tersafe", "LoadLibraryA caller 0x%08x is in no committed executable region; not patched\n",
                 (unsigned)ret_addr);
        InterlockedExchange(&g_patched, 0);
        return;
    }

    /* the match sits ~0x1b past the return site; scan a bounded window, clamped to the region */
    sstart = ret_addr > clo + 0x40 ? ret_addr - 0x40 : clo;
    send = ret_addr + 0x400 < chi ? ret_addr + 0x400 : chi;
    __try {
        for (scan = sstart; scan + 18 <= send; scan++)
            if (mask_at((const unsigned char *)scan)) {
                mp = (unsigned char *)scan;
                break;
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        mp = NULL;
    }
    if (!mp) {
        if (hit <= 10 && log_is_verbose()) {
            /* dump the bytes around the return site so an unexpected layout can be read from the log */
            uintptr_t dstart = ret_addr >= clo + 0x10 ? ret_addr - 0x10 : clo;
            const unsigned char *d = (const unsigned char *)dstart;
            int i;
            char hex[3 * 0x50 + 1];
            size_t n = 0;
            hex[0] = 0;
            __try {
                for (i = 0; i < 0x50 && dstart + (uintptr_t)i < chi; i++)
                    n += _snprintf(hex + n, sizeof hex - n, "%02x ", d[i]);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
            log_debug("tersafe", "protection check signature not found near 0x%08x (region 0x%08x..0x%08x); not patched\n",
                      (unsigned)ret_addr, (unsigned)clo, (unsigned)chi);
            log_debug("tersafe", "bytes at 0x%08x: %s\n", (unsigned)dstart, hex);
        }
        InterlockedExchange(&g_patched, 0);
        return;
    }

    jz = scan + 7; /* 0F 84 rel32 */
    if (((const unsigned char *)jz)[0] != 0x0F || ((const unsigned char *)jz)[1] != 0x84) {
        log_warn("tersafe", "jz not at the expected offset of 0x%08x; not patched\n", (unsigned)jz);
        InterlockedExchange(&g_patched, 0);
        return;
    }

    /* land just past the virtual call: first FF D2 (call edx) after the jz, +2 */
    vend = jz + 6 + 0x120 < chi ? jz + 6 + 0x120 : chi;
    v = 0;
    __try {
        for (scan = jz + 6; scan + 2 <= vend; scan++)
            if (((const unsigned char *)scan)[0] == 0xFF && ((const unsigned char *)scan)[1] == 0xD2) {
                v = scan;
                break;
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        v = 0;
    }
    if (!v) {
        log_warn("tersafe", "virtual call (FF D2) not found after the jz at 0x%08x; not patched\n", (unsigned)jz);
        InterlockedExchange(&g_patched, 0);
        return;
    }
    land = v + 2;
    rel = (int)(land - (jz + 5));

    if (!VirtualProtect((void *)jz, 6, PAGE_EXECUTE_READWRITE, &old)) {
        log_error("tersafe", "VirtualProtect at 0x%08x failed (error %lu); not patched\n", (unsigned)jz,
                  GetLastError());
        InterlockedExchange(&g_patched, 0);
        return;
    }
    ((unsigned char *)jz)[0] = 0xE9;
    *(int *)(jz + 1) = rel;
    ((unsigned char *)jz)[5] = 0x90;
    VirtualProtect((void *)jz, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)jz, 6);
    log_ok("tersafe", "protection check skipped (jz 0x%08x -> jmp 0x%08x); TerSafe/ACE not initialised\n",
           (unsigned)jz, (unsigned)land);
}

static void __cdecl set_mod_not_found(void)
{
    SetLastError(ERROR_MOD_NOT_FOUND);
}

/* --- the two hook stubs. Both exports are __stdcall(1 arg): the matched path cleans the arg (ret 4),
 * the pass-through jmps to the trampoline with the original stack intact (the real body does its own
 * ret 4). On a match we are free with eax/ecx/edx -- an API entry assumes nothing in the volatiles. */

static __declspec(naked) void loadlib_stub(void)
{
    __asm {
        mov eax, [esp + 4]          /* lpLibFileName */
        push eax
        call is_tersafe
        add esp, 4
        test eax, eax
        jz passthrough
        push dword ptr [esp]        /* the return address = inside dwTencentInit */
        call tersafe_apply_patch
        add esp, 4
        call set_mod_not_found
        xor eax, eax                /* LoadLibraryA -> NULL (object pointer stays NULL) */
        ret 4
    passthrough:
        jmp dword ptr [g_loadlib_tramp]
    }
}

static __declspec(naked) void getmod_stub(void)
{
    __asm {
        mov eax, [esp + 4]          /* lpModuleName */
        push eax
        call is_tersafe
        add esp, 4
        test eax, eax
        jz passthrough
        call set_mod_not_found
        xor eax, eax                /* GetModuleHandleA -> NULL (not loaded) */
        ret 4
    passthrough:
        jmp dword ptr [g_getmod_tramp]
    }
}

static int is_hotpatch_pad(const unsigned char *pad)
{
    unsigned char b = pad[0];
    if (b != 0x90 && b != 0xCC)
        return 0;
    return pad[1] == b && pad[2] == b && pad[3] == b && pad[4] == b;
}

/* Overwrite the 5-byte hotpatch prologue of a kernel32 export with a jmp to stub.
 * Prefers the p-5 hotpatch pad + atomic 2-byte EB F9 over `8B FF` (mov edi, edi), so *tramp = p + 2
 * with zero trampoline allocation and zero torn 5-byte writes on live kernel32 code. */
static int hook_export(const char *dll, const char *fn, void *stub, void **tramp)
{
    HMODULE k = GetModuleHandleA(dll);
    unsigned char *p = k ? (unsigned char *)GetProcAddress(k, fn) : NULL;
    unsigned char *tr;
    DWORD old, tr_old;
    if (!p) {
        log_warn("tersafe", "%s!%s not found; not hooked\n", dll, fn);
        return 0;
    }
    if (memcmp(p, PROLOGUE5, sizeof PROLOGUE5) != 0) {
        log_warn("tersafe", "%s!%s prologue is %02x %02x %02x %02x %02x, not the hotpatch prologue; not hooked\n",
                 dll, fn, p[0], p[1], p[2], p[3], p[4]);
        return 0;
    }
    if (is_hotpatch_pad(p - 5)) {
        if (!VirtualProtect(p - 5, 7, PAGE_EXECUTE_READWRITE, &old)) {
            log_error("tersafe", "VirtualProtect on %s pad failed (error %lu); not hooked\n", fn, GetLastError());
            return 0;
        }
        *tramp = p + 2; /* skip `mov edi, edi` directly into `push ebp; mov ebp, esp` */
        p[-5] = 0xE9;
        *(int *)(p - 4) = (int)((uintptr_t)stub - (uintptr_t)p);
        InterlockedExchange16((volatile SHORT *)p, (SHORT)0xF9EB); /* jmp short -7 -> p - 5 */
        VirtualProtect(p - 5, 7, old, &old);
        FlushInstructionCache(GetCurrentProcess(), p - 5, 7);
        return 1;
    }
    tr = (unsigned char *)VirtualAlloc(NULL, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tr) {
        log_error("tersafe", "trampoline alloc for %s failed (error %lu); not hooked\n", fn, GetLastError());
        return 0;
    }
    memcpy(tr, p, 5);                                        /* stolen prologue */
    tr[5] = 0xE9;                                            /* jmp to the rest of the export (p+5) */
    *(int *)(tr + 6) = (int)((uintptr_t)(p + 5) - ((uintptr_t)(tr + 6) + 4));
    VirtualProtect(tr, 16, PAGE_EXECUTE_READ, &tr_old);
    FlushInstructionCache(GetCurrentProcess(), tr, 16);
    *tramp = tr;

    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) {
        log_error("tersafe", "VirtualProtect on %s failed (error %lu); not hooked\n", fn, GetLastError());
        VirtualFree(tr, 0, MEM_RELEASE);
        *tramp = NULL;
        return 0;
    }
    p[0] = 0xE9;
    *(int *)(p + 1) = (int)((uintptr_t)stub - ((uintptr_t)p + 5));
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return 1;
}

/* Install the kernel32 A-hooks. Returns the number installed (both are needed: GetModuleHandleA
 * forces the LoadLibrary path, LoadLibraryA skips it and applies the signature patch). Called from
 * DllMain for the runtime-unpack path, before the game's entry point runs. */
int tersafe_bypass_install_319(void)
{
    int n = 0;
    n += hook_export("kernel32.dll", "GetModuleHandleA", (void *)getmod_stub, &g_getmod_tramp);
    n += hook_export("kernel32.dll", "LoadLibraryA", (void *)loadlib_stub, &g_loadlib_tramp);
    if (n == 2)
        log_info("tersafe", "runtime unpack bypass armed (packed 3.19 client)\n");
    else
        log_warn("tersafe", "only %d of 2 kernel32 hooks installed; the packed client may not boot\n", n);
    return n;
}
