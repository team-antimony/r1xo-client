/* r1-mod - injected client extension for CoD Online 3.19.26.22 (build 1649370).
 *
 * DllMain installs early patches (directly on unpacked images, or via
 * LdrRegisterDllNotification as soon as .text decompresses) and starts
 * main_thread, which waits for the engine's commands, then installs and
 * registers every 3.19 component in a fixed order. Addresses are in
 * game/engine_map_319.h and in each component (IDA base 0x400000, rebased from
 * the loaded module). */
#include "component/branding.h"
#include "component/components.h"
#include "component/listen.h"
#include "component/overlay.h"
#include "game/game.h"
#include "std_include.h"

HMODULE g_self;
char g_dir[MAX_PATH];
static int g_redirects, g_scaleform, g_onboarding, g_intro = -1, g_cef = -1,
                                                   g_fsmod, g_menu_scene;
static volatile LONG g_early_319_done;
static PVOID g_unpack_notify_cookie;

/* p .. p+size readable committed memory (asked of the system: a read that
 * faults inside the crash logger would enter it again) */
static int readable(uintptr_t p, size_t size) {
  MEMORY_BASIC_INFORMATION mbi;
  if (p < 0x10000 || !VirtualQuery((const void *)p, &mbi, sizeof mbi) ||
      mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
      !(mbi.Protect &
        (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
         PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
    return 0;
  return p + size <= (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
}

/* the name an object starts with (an asset header's first field), or NULL: a
 * pointer to 3..80 printable chars */
static const char *object_name(uintptr_t p, char *buf, size_t size) {
  const char *s;
  size_t n = 0;
  if (!readable(p, 4))
    return NULL;
  s = *(const char *const *)p;
  if (!readable((uintptr_t)s, 1))
    return NULL;
  while (n < 80 && n < size - 1 && readable((uintptr_t)s + n, 1) &&
         s[n] >= 0x20 && s[n] < 0x7F) {
    buf[n] = s[n];
    n++;
  }
  if (n < 3 || !readable((uintptr_t)s + n, 1) || s[n] != 0)
    return NULL;
  buf[n] = 0;
  return buf;
}

/* codoMP_client_shipRetailBase.dll carries Tencent's protection VM (a .tvm0
 * code-virtualisation section), which raises and catches its own access
 * violations in the course of normal operation. On the packed 3.19 client
 * (runtime unpack) these first-chance faults pass through this vectored handler
 * by the thousands (15k+ in one lobby session, logged at ida 0x7badad54 / in
 * codoMP_client_shipRetailBase.dll) though the process never dies. addr .. addr
 * is inside that module's image. The module loads after we are injected, so the
 * range is resolved lazily and cached. PE header read matches the SizeOfImage
 * walk used below. */
static int in_protection_module(uintptr_t addr) {
  static uintptr_t lo, hi;
  if (!hi) {
    HMODULE m = GetModuleHandleA("codoMP_client_shipRetailBase.dll");
    if (m) {
      const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)m;
      const IMAGE_NT_HEADERS *nt =
          (const IMAGE_NT_HEADERS *)((const unsigned char *)m + dos->e_lfanew);
      lo = (uintptr_t)m;
      hi = (uintptr_t)m + nt->OptionalHeader.SizeOfImage;
    }
  }
  return hi && addr >= lo && addr < hi;
}

/* log fatal exceptions with IDA-relative addresses, then let the process die as
 * usual */
static LONG CALLBACK crash_logger(EXCEPTION_POINTERS *ep) {
  static volatile LONG busy;
  DWORD code = ep->ExceptionRecord->ExceptionCode;
  if (g_fault_expected_tid && g_fault_expected_tid == GetCurrentThreadId())
    return EXCEPTION_CONTINUE_SEARCH; /* a guarded read's own __except takes it
                                       */
  /* the protection VM's own handled first-chance access violations: expected,
   * recoverable, and far too many to log. A genuine fatal crash is still caught
   * by the unhandled-exception filter + minidump (crashdump.c); this only drops
   * the first-chance noise. One line the first time, then silence. */
  if (code == EXCEPTION_ACCESS_VIOLATION &&
      in_protection_module((uintptr_t)ep->ExceptionRecord->ExceptionAddress)) {
    static volatile LONG seen;
    if (InterlockedIncrement(&seen) == 1)
      out(BRAND_LOG_PREFIX "suppressing first-chance access violations inside "
                           "codoMP_client_shipRetailBase.dll "
                           "(protection VM self-handles them; real crashes "
                           "still logged via the minidump filter)\n");
    return EXCEPTION_CONTINUE_SEARCH;
  }
  if (InterlockedCompareExchange(&busy, 1, 0) != 0)
    return EXCEPTION_CONTINUE_SEARCH; /* a fault while logging one */
  /* 0xC0000417: the C runtime's invalid-parameter handler (__invoke_watson)
   * ends the process; 0xC0000409 a stack-buffer fast fail. Neither is a fault
   * of the instruction, so the stack below is what names the caller. */
  if (code == EXCEPTION_ACCESS_VIOLATION ||
      code == EXCEPTION_ILLEGAL_INSTRUCTION ||
      code == EXCEPTION_STACK_OVERFLOW ||
      code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == 0xC0000417 ||
      code == 0xC0000409) {
    out("EXCEPTION 0x%08x at ida 0x%08x (eip 0x%08x) fault addr 0x%08x\n",
        (unsigned)code,
        (unsigned)((uintptr_t)ep->ExceptionRecord->ExceptionAddress - g_delta),
        (unsigned)(uintptr_t)ep->ExceptionRecord->ExceptionAddress,
        (unsigned)(ep->ExceptionRecord->NumberParameters > 1
                       ? ep->ExceptionRecord->ExceptionInformation[1]
                       : 0));
    {
      HMODULE mod = NULL;
      char path[MAX_PATH] = "?";
      if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                 GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                             (LPCSTR)ep->ExceptionRecord->ExceptionAddress,
                             &mod) &&
          mod)
        GetModuleFileNameA(mod, path, sizeof path);
      out("  in %s +0x%x\n",
          strrchr(path, '\\') ? strrchr(path, '\\') + 1 : path,
          mod ? (unsigned)((uintptr_t)ep->ExceptionRecord->ExceptionAddress -
                           (uintptr_t)mod)
              : 0u);
    }
    out("  eax %08x ebx %08x ecx %08x edx %08x esi %08x edi %08x ebp %08x esp "
        "%08x\n",
        (unsigned)ep->ContextRecord->Eax, (unsigned)ep->ContextRecord->Ebx,
        (unsigned)ep->ContextRecord->Ecx, (unsigned)ep->ContextRecord->Edx,
        (unsigned)ep->ContextRecord->Esi, (unsigned)ep->ContextRecord->Edi,
        (unsigned)ep->ContextRecord->Ebp, (unsigned)ep->ContextRecord->Esp);
    {
      /* the exe's code addresses on the stack, nearest first: likely return
       * addresses (the callers) */
      HMODULE exe = GetModuleHandleA(NULL);
      const IMAGE_NT_HEADERS *nt =
          (const IMAGE_NT_HEADERS *)((const unsigned char *)exe +
                                     ((const IMAGE_DOS_HEADER *)exe)->e_lfanew);
      uintptr_t lo = (uintptr_t)exe + nt->OptionalHeader.BaseOfCode;
      uintptr_t hi = lo + nt->OptionalHeader.SizeOfCode;
      const uintptr_t *sp =
          (const uintptr_t *)(uintptr_t)ep->ContextRecord->Esp;
      MEMORY_BASIC_INFORMATION mbi;
      int i, n = 0;
      char line[256];
      size_t len = 0;
      if (VirtualQuery(sp, &mbi, sizeof mbi) && mbi.State == MEM_COMMIT) {
        const uintptr_t *end =
            (const uintptr_t *)((uintptr_t)mbi.BaseAddress + mbi.RegionSize);
        for (i = 0; i < 2048 && sp + i < end && n < 24; i++)
          if (sp[i] >= lo && sp[i] < hi) {
            len += _snprintf(line + len, sizeof line - len, " %06x",
                             (unsigned)(sp[i] - g_delta));
            n++;
          }
      }
      if (n)
        out("  stack (ida):%s\n", line);
    }
    {
      /* the objects registers and the nearest stack words point at, by the name
       * they start with (an asset's header: which model or material a fault was
       * walking) */
      const CONTEXT *c = ep->ContextRecord;
      const DWORD regs[] = {c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi};
      static const char *const reg_names[] = {"eax", "ebx", "ecx",
                                              "edx", "esi", "edi"};
      const uintptr_t *sp = (const uintptr_t *)(uintptr_t)c->Esp;
      char name[96];
      int i, shown = 0;
      for (i = 0; i < 6; i++)
        if (object_name(regs[i], name, sizeof name))
          out("  %s -> \"%s\"\n", reg_names[i], name);
      for (i = 0; i < 64 && shown < 12 && readable((uintptr_t)(sp + i), 4); i++)
        if (object_name(sp[i], name, sizeof name)) {
          out("  [esp+0x%02x] -> \"%s\"\n", 4 * i, name);
          shown++;
        }
    }
  }
  InterlockedExchange(&busy, 0);
  return EXCEPTION_CONTINUE_SEARCH;
}

/* ---- 3.19: every Com_Error to r1xo.log, with its arguments ----
 * 3.19 passes a localisation key ("WIN_FILE_NOT_FOUND") or a number as the
 * format and shows the key's text in the fatal dialog, without the arguments:
 * "can't find file ''" names no file. The detour logs the arguments, then the
 * engine goes on as before. Com_Error 0x4F82E0 starts push ebp / mov ebp, esp /
 * and esp, -8 (6 bytes); those are replaced by a jmp here and run again in the
 * stub before it jumps back to 0x4F82E6. */
static void *g_com_error_resume;

/* a pointer to 1..200 printable characters (or UTF-8 / GBK bytes) and a
 * terminator, copied to buf */
static const char *arg_string(uintptr_t p, char *buf, size_t size) {
  size_t n = 0;
  if (!readable(p, 1))
    return NULL;
  while (n < 200 && n < size - 1 && readable(p + n, 1)) {
    unsigned char c = ((const unsigned char *)p)[n];
    if (!c)
      break;
    if (c < 0x20 && c != '\n' && c != '\t')
      return NULL;
    buf[n++] = (char)c;
  }
  if (!readable(p + n, 1) || ((const unsigned char *)p)[n] != 0)
    return NULL;
  buf[n] = 0;
  return buf;
}

/* Sys_Error 0x77C930 (cdecl (key, ...)): the fatal dialog of start-up errors
 * such as WIN_IIPS_INIT_ERROR, which do not go through Com_Error. Its first 6
 * bytes are the same as Com_Error's. */
#define EA319_SYS_ERROR 0x77C930u
static void *g_sys_error_resume;

/* args[0..]: the caller's arguments; first_fmt: index of the format (Com_Error
 * 1, Sys_Error 0) */
static void error_log(const char *name, const uintptr_t *args, int first_fmt) {
  char fmt[256], s[256], line[1400];
  size_t len = 0;
  int i;
  len += (size_t)_snprintf(line, sizeof line, "%s(", name);
  for (i = 0; i < first_fmt; i++)
    len +=
        (size_t)_snprintf(line + len, sizeof line - len, "%d, ", (int)args[i]);
  len += (size_t)_snprintf(line + len, sizeof line - len, "\"%s\"",
                           arg_string(args[first_fmt], fmt, sizeof fmt) ? fmt
                                                                        : "?");
  for (i = first_fmt + 1; i < first_fmt + 5 && len < sizeof line - 260; i++) {
    if (arg_string(args[i], s, sizeof s))
      len += (size_t)_snprintf(line + len, sizeof line - len, ", \"%s\"", s);
    else
      len += (size_t)_snprintf(line + len, sizeof line - len, ", 0x%x",
                               (unsigned)args[i]);
  }
  out("%s) from ida 0x%06x\n", line, (unsigned)(args[-1] - 5 - g_delta));
  if (first_fmt == 1)
    match_state_dump("Com_Error");
  /* the log is written by a thread every 100 ms; an error may end the process,
   * so it is written out now */
  log_flush();
  if (log_error_test_armed())
    TerminateProcess(
        GetCurrentProcess(),
        0); /* cx_logtest <n> error: the file must already hold every line */
}

static void __stdcall com_error_log(const uintptr_t *args) {
  error_log("Com_Error", args, 1);
}

static void __stdcall sys_error_log(const uintptr_t *args) {
  error_log("Sys_Error", args, 0);
}

/* the replaced push ebp / mov ebp, esp / and esp, -8 run here, then the
 * function goes on past them */
static __declspec(naked) void com_error_stub(void) {
  __asm {
        pushfd
        pushad
        lea eax, [esp + 40] /* the first argument: 32 pushad + 4 pushfd + 4 return address */
        push eax
        call com_error_log
        popad
        popfd
        push ebp
        mov ebp, esp
        and esp, 0FFFFFFF8h
        jmp dword ptr [g_com_error_resume]
  }
}

static __declspec(naked) void sys_error_stub(void) {
  __asm {
        pushfd
        pushad
        lea eax, [esp + 40]
        push eax
        call sys_error_log
        popad
        popfd
        push ebp
        mov ebp, esp
        and esp, 0FFFFFFF8h
        jmp dword ptr [g_sys_error_resume]
  }
}

static int detour_prologue6(unsigned va, void *stub, void **resume) {
  unsigned char *p = (unsigned char *)A(va);
  DWORD old;
  if (memcmp(p, "\x55\x8B\xEC\x83\xE4\xF8", 6) != 0)
    return 0;
  if (!VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old))
    return 0;
  *resume = p + 6;
  p[0] = 0xE9;
  *(int *)(p + 1) = (int)((uintptr_t)stub - ((uintptr_t)p + 5));
  p[5] = 0x90;
  VirtualProtect(p, 6, old, &old);
  FlushInstructionCache(GetCurrentProcess(), p, 6);
  return 1;
}

/* __invoke_watson 0xC3F47A: the CRT's end for an invalid parameter (strcpy_s
 * and the like with a bad argument). It kills the process with 0xC0000417
 * without an exception the crash logger can see, so the chain of callers is
 * logged here first. Its first 5 bytes (mov edi, edi / push esi / push 1) are
 * replayed by the stub. */
#define EA319_INVOKE_WATSON 0xC3F47Au
static void *g_watson_resume;

static void __stdcall watson_log(const uintptr_t *sp) {
  HMODULE exe = GetModuleHandleA(NULL);
  const IMAGE_NT_HEADERS *nt =
      (const IMAGE_NT_HEADERS *)((const unsigned char *)exe +
                                 ((const IMAGE_DOS_HEADER *)exe)->e_lfanew);
  uintptr_t lo = (uintptr_t)exe + nt->OptionalHeader.BaseOfCode;
  uintptr_t hi = lo + nt->OptionalHeader.SizeOfCode;
  char line[400], name[96];
  size_t len;
  int i, n = 0, shown = 0;
  MEMORY_BASIC_INFORMATION mbi;
  out("CRT invalid parameter (__invoke_watson) from ida 0x%06x\n",
      (unsigned)(sp[0] - 5 - g_delta));
  if (VirtualQuery(sp, &mbi, sizeof mbi) && mbi.State == MEM_COMMIT) {
    const uintptr_t *end =
        (const uintptr_t *)((uintptr_t)mbi.BaseAddress + mbi.RegionSize);
    len = (size_t)_snprintf(line, sizeof line, "  stack (ida):");
    for (i = 0; i < 4096 && sp + i < end && n < 28; i++)
      if (sp[i] >= lo && sp[i] < hi) {
        len += (size_t)_snprintf(line + len, sizeof line - len, " %06x",
                                 (unsigned)(sp[i] - g_delta));
        n++;
      }
    out("%s\n", line);
    /* objects the nearest stack words point at, by the name they start with */
    for (i = 0; i < 256 && sp + i < end && shown < 12; i++)
      if (object_name(sp[i], name, sizeof name)) {
        out("  [esp+0x%03x] -> \"%s\"\n", 4 * i, name);
        shown++;
      }
  }
  log_flush(); /* __invoke_watson ends the process next */
}

static __declspec(naked) void watson_stub(void) {
  __asm {
        pushfd
        pushad
        lea eax, [esp + 40]
        push eax
        call watson_log
        popad
        popfd
        mov edi, edi
        push esi
        push 1
        jmp dword ptr [g_watson_resume]
  }
}

static int watson_log_install_319(void) {
  unsigned char *p = (unsigned char *)A(EA319_INVOKE_WATSON);
  DWORD old;
  if (memcmp(p, "\x8B\xFF\x56\x6A\x01", 5) != 0 ||
      !VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old))
    return 0;
  g_watson_resume = p + 5;
  p[0] = 0xE9;
  *(int *)(p + 1) = (int)((uintptr_t)watson_stub - ((uintptr_t)p + 5));
  VirtualProtect(p, 5, old, &old);
  FlushInstructionCache(GetCurrentProcess(), p, 5);
  return 1;
}

/* _atof 0xC3C387: atof(NULL) is a fatal invalid parameter in this CRT. The 3.19
 * client reads its publisher config (configs_s.info, an encrypted file) key by
 * key and, for the 12 "ability_diagram" numbers, converts the result without a
 * null check; with a backend that serves no real config the lookup yields NULL
 * and the game ended itself ~2 s after the lobby login (0xC0000417 from
 * sub_7E9B00 at 0x7EE74D). Returning 0.0 for NULL leaves the rest of the game
 * running on its defaults. Its first 5 bytes (mov edi, edi / push ebp / mov
 * ebp, esp) are replayed by the stub. */
#define EA319_ATOF 0xC3C387u
static void *g_atof_resume;
static volatile LONG g_atof_null_logged;

static void __stdcall atof_null_log(const uintptr_t *ret) {
  if (InterlockedExchange(&g_atof_null_logged, 1) == 0)
    out(BRAND_LOG_PREFIX "atof(NULL) from ida 0x%06x returned 0 (a publisher "
                         "config key the backend does not serve)\n",
        (unsigned)(*ret - g_delta));
}

static __declspec(naked) void atof_guard_stub(void) {
  __asm {
        cmp dword ptr [esp + 4], 0
        jne original
        pushfd
        pushad
        lea eax, [esp + 36] /* the caller's return address: 32 pushad + 4 pushfd */
        push eax
        call atof_null_log
        popad
        popfd
        fldz
        ret
    original:
        mov edi, edi
        push ebp
        mov ebp, esp
        jmp dword ptr [g_atof_resume]
  }
}

static int atof_guard_install_319(void) {
  unsigned char *p = (unsigned char *)A(EA319_ATOF);
  DWORD old;
  if (memcmp(p, "\x8B\xFF\x55\x8B\xEC\x6A\x00", 7) != 0 ||
      !VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old))
    return 0;
  g_atof_resume = p + 5;
  p[0] = 0xE9;
  *(int *)(p + 1) = (int)((uintptr_t)atof_guard_stub - ((uintptr_t)p + 5));
  VirtualProtect(p, 5, old, &old);
  FlushInstructionCache(GetCurrentProcess(), p, 5);
  return 1;
}

/* _atol 0xC3C21E (atoi jumps into it): the same for the integer config values
 * (0x50EB24 reads enable_wild_card_slot_for_specialty_sid with atoi and a NULL
 * key ended the game right after the atof one). */
#define EA319_ATOL 0xC3C21Eu
static void *g_atol_resume;
static volatile LONG g_atol_null_logged;

static void __stdcall atol_null_log(const uintptr_t *ret) {
  if (InterlockedExchange(&g_atol_null_logged, 1) == 0)
    out(BRAND_LOG_PREFIX "atoi/atol(NULL) from ida 0x%06x returned 0 (a "
                         "publisher config key the backend does not serve)\n",
        (unsigned)(*ret - g_delta));
}

static __declspec(naked) void atol_guard_stub(void) {
  __asm {
        cmp dword ptr [esp + 4], 0
        jne original
        pushfd
        pushad
        lea eax, [esp + 36]
        push eax
        call atol_null_log
        popad
        popfd
        xor eax, eax
        ret
    original:
        mov edi, edi
        push ebp
        mov ebp, esp
        jmp dword ptr [g_atol_resume]
  }
}

static int atol_guard_install_319(void) {
  unsigned char *p = (unsigned char *)A(EA319_ATOL);
  DWORD old;
  if (memcmp(p, "\x8B\xFF\x55\x8B\xEC\x6A\x0A", 7) != 0 ||
      !VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old))
    return 0;
  g_atol_resume = p + 5;
  p[0] = 0xE9;
  *(int *)(p + 1) = (int)((uintptr_t)atol_guard_stub - ((uintptr_t)p + 5));
  VirtualProtect(p, 5, old, &old);
  FlushInstructionCache(GetCurrentProcess(), p, 5);
  return 1;
}

/* _strstr 0xC3C990 and _strncpy 0xC3C740: the same config keys also go straight
 * into these (sub_4B6F00 reads tencent_config/url and calls strstr on it;
 * sub_4E4AB0 and sub_4E6130 strncpy config strings). A found config key is
 * untouched; for a missing one strstr finds nothing and strncpy leaves an empty
 * string. Both start with mov ecx, [esp+N] / push edi (5 bytes), which the
 * stubs replay. */
static void *g_strstr_resume, *g_strncpy_resume;

static __declspec(naked) void strstr_guard_stub(void) {
  __asm {
        cmp dword ptr [esp + 4], 0
        jne original
        xor eax, eax
        ret
    original:
        mov ecx, dword ptr [esp + 8]
        push edi
        jmp dword ptr [g_strstr_resume]
  }
}

static __declspec(naked) void strncpy_guard_stub(void) {
  __asm {
        cmp dword ptr [esp + 8], 0
        jne original
        mov eax, dword ptr [esp + 4]
        test eax, eax
        jz done
        cmp dword ptr [esp + 12], 0
        je done
        mov byte ptr [eax], 0
    done:
        ret
    original:
        mov ecx, dword ptr [esp + 12]
        push edi
        jmp dword ptr [g_strncpy_resume]
  }
}

static int crt_guard_install_319(unsigned ea, const char *expect5, void *stub,
                                 void **resume) {
  unsigned char *p = (unsigned char *)A(ea);
  DWORD old;
  if (memcmp(p, expect5, 5) != 0 ||
      !VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old))
    return 0;
  *resume = p + 5;
  p[0] = 0xE9;
  *(int *)(p + 1) = (int)((uintptr_t)stub - ((uintptr_t)p + 5));
  VirtualProtect(p, 5, old, &old);
  FlushInstructionCache(GetCurrentProcess(), p, 5);
  return 1;
}

static int com_error_log_install_319(void) {
  int ok = detour_prologue6(EA319_COM_ERROR, (void *)com_error_stub,
                            &g_com_error_resume);
  if (!crt_guard_install_319(0xC3C990u, "\x8B\x4C\x24\x08\x57",
                             (void *)strstr_guard_stub, &g_strstr_resume))
    out(BRAND_LOG_PREFIX "_strstr 0xc3c990 not recognised, a missing config "
                         "key can end the game\n");
  if (!crt_guard_install_319(0xC3C740u, "\x8B\x4C\x24\x0C\x57",
                             (void *)strncpy_guard_stub, &g_strncpy_resume))
    out(BRAND_LOG_PREFIX "_strncpy 0xc3c740 not recognised, a missing config "
                         "key can end the game\n");
  if (!atol_guard_install_319())
    out(BRAND_LOG_PREFIX "_atol 0x%06x not recognised, a missing integer "
                         "config key can end the game\n",
        EA319_ATOL);
  if (!detour_prologue6(EA319_SYS_ERROR, (void *)sys_error_stub,
                        &g_sys_error_resume))
    out(BRAND_LOG_PREFIX
        "Sys_Error 0x%06x not recognised, its errors are not logged\n",
        EA319_SYS_ERROR);
  if (!atof_guard_install_319())
    out(BRAND_LOG_PREFIX
        "_atof 0x%06x not recognised, a missing config key can end the game\n",
        EA319_ATOF);
  if (!watson_log_install_319())
    out(BRAND_LOG_PREFIX "__invoke_watson 0x%06x not recognised, CRT parameter "
                         "errors are not logged\n",
        EA319_INVOKE_WATSON);
  return ok;
}

/* An unpacked 3.19 exe is recognised at once. A packed 3.19 exe unpacks its
 * code after its modules load, so a DLL injected at the entry point polls until
 * engine_detect() sees the decompressed signatures. */
static int wait_for_build(void) {
  int tries;
  for (tries = 0; tries < 240; tries++) {
    if (g_engine || engine_detect())
      return 1;
    Sleep(250);
  }
  return 0;
}

static void wait_for_commands(int *count_out) {
  int stable = 0, last = -1;
  for (;;) {
    int count = command_engine_count();
    if (count == last && count > 100) {
      if (++stable >= 5)
        break;
    } else {
      stable = 0;
      last = count;
    }
    Sleep(500);
  }
  *count_out = last;
}

/* 3.19.26.22: installs the runtime hooks (frame/endframe overlay, direct
 * connect, onboarding, unlocks, stats, movement, raw input, gamepad, etc.),
 * registers all console commands, and starts the background threads. */
static DWORD run_retail_319(void) {
  int count, frame = 0, endframe = 0, hooks;
  char ini[MAX_PATH];
  wait_for_commands(&count);
  AddVectoredExceptionHandler(1, crash_logger);
  /* r1xo.ini client_overlay=0: no frame hooks (to tell a fault of theirs from one
   * of the game's) */
  r1cfg_ini_path(ini, sizeof ini);
  hooks = r1cfg_int(ini, "overlay319", 1) != 0;
  if (hooks) {
    render_start_overlay();
    frame = render_install_frame_hook();
    endframe = render_install_endframe_hook();
  } else {
    out(BRAND_LOG_PREFIX "overlay319=0, no frame hooks\n");
  }
  if (hooks && !frame)
    out(BRAND_LOG_PREFIX
        "2D frame call not recognised, no version line and no overlay input\n");
  if (hooks && !endframe)
    out(BRAND_LOG_PREFIX
        "end-of-frame call not recognised, the in-game console cannot draw\n");
  if (g_menu_scene)
    ; /* already installed */
  scaleform_report(g_scaleform);
  scaleform_register();
  if (!g_menu_scene)
    g_menu_scene = menu_scene_install_319(); /* not recognised at DllMain: later
                                                ui_mp loads still get it */
  {
    int fx = fxguard_install_319();
    if (fx != 18)
      out(BRAND_LOG_PREFIX "effect guard: %d of 18 spawn calls recognised\n",
          fx);
  }
  menu_scene_report(g_menu_scene);
  menu_scene_register();
  intro_report(g_intro);
  cef_report(g_cef);
  r1xo_qol_report_early();
  r1xo_fsr1_report_early();
  if (g_fsmod != 4)
    g_fsmod = fsmod_install_319(); /* not recognised at DllMain: cx_clientmod
                                      still applies a mod in the lobby */
  fsmod_report(g_fsmod);
  fsmod_register();
  mod_register(); /* cx_mod: GSC mods on the server over rcon (both builds) */
  unlock_startup();
  unlock_register();
  checksum_startup();
  checksum_register();
  checksum_install_319();
  if (!onboarding_install_319())
    out(BRAND_LOG_PREFIX "3.19 onboarding step calls not recognised, the "
                         "first-run screens are not skipped\n");
  if (direct_connect_install())
    out(BRAND_LOG_PREFIX
        "direct connect hooks installed (connect <ip>[:port] on this build)\n");
  else
    out(BRAND_LOG_PREFIX
        "direct connect hooks incomplete, connect unavailable\n");
  direct_connect_register();
  name_register();
  stats_startup();
  stats_register();
  console_register();
  render_register();
  discord_register();
  voice_register();
  movement_register();
  legacy_anims_register();
  turn_speed_register();
  fps_register();
  textcolor_register();
  localize_register(); /* r1xo-english.txt; text_english= in r1xo.ini, cx_loc
                          on / off */
  crashdump_register();
  hudinfo_register();
  cgaz_register();
  collision_register();
  path_register();
  devgui_register();
  zone_register(); /* cx_zone: load a fastfile by name (Atlas test zones, map
                      ports) */
  snapshot319_register(); /* cx_snap: the accepted snapshot and playerState
                             (3.19) */
  fastdl_register();      /* cx_fastdl: HTTP FastDL downloader (3.19) */
  thirdperson_register();
  animclothing_install_319();
  animclothing_register();
  binds_register();
  rawmouse_register();
  gamepad_register();
  pumpstats_register_319(); /* cx_pumpstats: message pump, UI lock and Scaleform
                               key timing */
  chat_register();
  card319_register(); /* cx_card: the killcam playercard sent to the server */
  emoji_register();
  backend_ctl_register(); /* cx_backend: the backend's control channel */
  entlog_register();      /* cx_entlog: entity position diagnostic */
  match_register(); /* cx_match / cx_room / cx_start: the server browser joins
                       through them */
  rcon_register();  /* cx_rcon, cx_devmap, cx_god / cx_noclip / cx_ufo,
                       cx_endgame */
  listen_register(); /* cx_listen, killserver (3.19 in-process listen server) */
  menu_features_register();
  r1xo_qol_register();
  r1xo_fsr1_register();
  ui_inspect_register(); /* cx_uitree / cx_uifind: live GFx tree (3.19) */
  command_register_all();
  movement_start();
  fsmod_start();  /* r1_clientMod: the client mod a server names */
  fastdl_start(); /* r1_allowDownload: HTTP FastDL toggle (3.19) */
  legacy_anims_start();
  hudinfo_start();
  cgaz_start();
  collision_start();
  path_start();
  turn_speed_load_config();
  fps_load_config();
  r1xo_qol_load_config();
  r1xo_fsr1_load_config();
  branding_start();
  CreateThread(NULL, 0, keep_thread_319, NULL, 0, NULL);
  discord_start();
  voice_start();
  steam_bridge_start();
  menu_features_start_319();
  scaleform_start_319();
  listen_start_319();
  CreateThread(NULL, 0, name_thread_319, NULL, 0, NULL);
  CreateThread(NULL, 0, stats_thread, NULL, 0, NULL);
  out(BRAND_NAME
      " ready on %s: %d engine commands, base 0x%08x (type 'help').\n"
      "In-game console%s; the other QA components (connect, playerdata, ...) "
      "are not ported to this build.\n",
      engine_build_label(), count, (unsigned)A(IDA_BASE),
      frame && endframe ? " on `" : " unavailable");
  CreateThread(NULL, 0, console_file_thread, NULL, 0, NULL);
  console_input_thread(NULL);
  return 0;
}

static void register_commands(void) {
  console_register();
  direct_connect_register();
  compat_register();
  trace_register();
  render_register();
  name_register();
  onboarding_register();
  playerdata_register();
  unlock_register();
  checksum_register();
  backend_ctl_register();
  match_register();
  stats_register();
  fps_register();
  rcon_register();
  chat_register();
  textcolor_register();
  localize_register();
  mod_register();
  fsmod_register();
  weapon_anims_register();
#ifdef R1_PRIVATE
  private_register();
#endif
  movement_register();
  operators_register();
  turn_speed_register();
  crashdump_register();
  hudinfo_register();
  thirdperson_register();
  binds_register();
  rawmouse_register();
  scaleform_register();
  command_register_all();
}

/* Early 3.19 patches that must land before Com_Init / FS_InitFilesystem / ui_mp
 * load. On a statically unpacked exe these run straight from DllMain; on the
 * packed retail exe the TerSafe shim loads this DLL from inside the packer's
 * initialisation, and a loader DLL notification triggers them synchronously
 * once the unpacked signatures are visible (before Com_Init, e.g. when
 * IIPS\iips.dll loads), with a fallback in main_thread right after
 * wait_for_build(). */
static void install_early_319(void) {
  if (InterlockedCompareExchange(&g_early_319_done, 1, 0) != 0)
    return;
  g_scaleform = scaleform_install_319();   /* loose codo.gfx / codoingame.gfx /
                                              fonts_ingame.gfx */
  g_menu_scene = menu_scene_install_319(); /* the ui_mp zone list is built
                                              during start-up */
  g_fsmod = fsmod_install_319();           /* before FS_InitFilesystem */
  if (!localize_install_319())
    out(BRAND_LOG_PREFIX "localization lookup call not recognised; falling "
                         "back to connstate re-apply\n");
  if (!localize_playlist_install_319())
    out(BRAND_LOG_PREFIX "playlist parser call not recognised; playlist text "
                         "stays as shipped\n");
  matsort_install_319(); /* converted maps: material sort / missing texture /
                            missing asset */
  texsearch_install_319();
  default_asset_log_install_319();
  g_intro = intro_install(0); /* before the start-up autocinematic test */
  g_cef = cef_install_319();  /* disable_cef=1: before WinMain@0x77F8B8 calls
                                 CEF_Init */
  r1xo_qol_install_early_319(); /* ultrawide fix + Tencent Cross/splash/LoginQ stubs */
  r1xo_fsr1_install_early_319(); /* AMD FSR 1.0 EASU + RCAS D3D9 SM3.0 upscaler */
  fps_install_319();          /* precise hybrid FPS limiter + com_maxfps 0 div-by-zero guard */
  if (!render_install_version_319())
    out(BRAND_LOG_PREFIX "Com_Init version site not recognised; the version "
                         "line falls back to a dvar set\n");
  else
    out(BRAND_LOG_PREFIX "version line: Com_Init composition hooked\n");
  multi_instance_install_319(); /* multi_instance=1: a second client (tests),
                                   before the CRT */
}

typedef VOID(CALLBACK *r1_ldr_notify_fn)(ULONG reason, const void *data,
                                         PVOID ctx);
typedef LONG(NTAPI *r1_ldr_reg_notify_fn)(ULONG flags, r1_ldr_notify_fn fn,
                                          PVOID ctx, PVOID *cookie);
#define R1_LDR_NOTIFY_LOADED 1

static VOID CALLBACK runtime_unpack_dll_notify(ULONG reason, const void *data,
                                               PVOID ctx) {
  (void)data;
  (void)ctx;
  if (reason != R1_LDR_NOTIFY_LOADED || g_early_319_done)
    return;
  if (engine_detect() && g_engine && g_engine->build == BUILD_RETAIL_319)
    install_early_319();
}

static void register_unpack_notify(void) {
  HMODULE ntdll = GetModuleHandleA("ntdll.dll");
  r1_ldr_reg_notify_fn reg = ntdll ? (r1_ldr_reg_notify_fn)GetProcAddress(
                                         ntdll, "LdrRegisterDllNotification")
                                   : NULL;
  if (reg)
    reg(0, runtime_unpack_dll_notify, NULL, &g_unpack_notify_cookie);
}

static DWORD WINAPI main_thread(LPVOID unused) {
  int last;
  (void)unused;
  console_open_log();

  /* the loosefs exe declares a different ImageBase than the IDB, so rebase from
   * IDA_BASE */
  g_delta = (uintptr_t)GetModuleHandleA(NULL) - IDA_BASE;
  if (!wait_for_build()) {
    AllocConsole();
    freopen("CONOUT$", "w", stdout);
    out(BRAND_LOG_PREFIX "this exe is neither QA 3.3.3.3 nor 3.19.26.22 (code "
                         "signatures differ); refusing to hook\n");
    return 1;
  }
  if (g_engine->build == BUILD_RETAIL_319)
    install_early_319(); /* fallback if no DLL loaded between unpack and
                            wait_for_build */
#ifdef R1_PRIVATE
  private_background_early(); /* background=1 (tests): before any window, so
                                 even a start-up error stays hidden */
#endif
  console_open_window();
  console_log_environment();
  crashdump_install();
  if (g_engine->build == BUILD_RETAIL_319) {
    if (!com_error_log_install_319())
      out(BRAND_LOG_PREFIX
          "Com_Error 0x%06x not recognised, errors are not logged\n",
          EA319_COM_ERROR);
    return run_retail_319();
  }

  /* wait for the engine to finish registering its commands */
  wait_for_commands(&last);

  AddVectoredExceptionHandler(1, crash_logger);
  if (!direct_connect_install())
    out(BRAND_LOG_PREFIX "net hook install failed, connect unavailable\n");
  redirects_report(g_redirects);
  scaleform_report(g_scaleform);
  fsmod_report(g_fsmod);
  onboarding_report(g_onboarding);
  intro_report(g_intro);
  unlock_startup();
  stats_startup();
  checksum_startup();
  if (!render_install_frame_hook())
    out(BRAND_LOG_PREFIX "frame hook signature mismatch, the overlay and the "
                         "version line are unavailable\n");
  if (!trace_install())
    out(BRAND_LOG_PREFIX
        "Com_sprintf signature mismatch, cx_trace unavailable\n");
  if (console_install_gamemsg_hooks() != console_gamemsg_site_count())
    out(BRAND_LOG_PREFIX "some game message call sites not recognised, the "
                         "overlay console misses their text\n");
  render_start_overlay();
  if (!render_install_endframe_hook())
    out(BRAND_LOG_PREFIX "end-of-frame call not recognised, the in-game "
                         "console and browser cannot draw\n");
  register_commands();
  movement_start();
  hudinfo_start();
  weapon_anims_start();
  fsmod_start();
  out(BRAND_NAME " ready: %d engine commands, base 0x%08x (type 'help')\n",
      last, (unsigned)A(IDA_BASE));
  branding_start();
  CreateThread(NULL, 0, console_file_thread, NULL, 0, NULL);
  CreateThread(NULL, 0, onboarding_thread, NULL, 0, NULL);
  CreateThread(NULL, 0, name_thread, NULL, 0, NULL);
  CreateThread(NULL, 0, playerdata_thread, NULL, 0, NULL);
  CreateThread(NULL, 0, stats_thread, NULL, 0, NULL);
  fps_load_config();
  turn_speed_load_config();
  CreateThread(NULL, 0, timescale_guard, NULL, 0, NULL);
  console_input_thread(NULL);
  return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
  (void)reserved;
  if (reason == DLL_PROCESS_ATTACH) {
    g_self = (HMODULE)inst;
    DisableThreadLibraryCalls(inst);
    /* only memory patches here (no loader calls beyond
     * GetModuleHandle/GetProcAddress of loaded modules) */
    g_delta = (uintptr_t)GetModuleHandleA(NULL) - IDA_BASE;
    /* runtime unpack: on the packed retail 3.19 exe, version.dll loads us
     * before the packer's entry point runs, so .text is still compressed here
     * (engine_detect fails). Gate on the launcher's env var and arm the
     * in-process kernel32 hooks + DLL-load notification for early 3.19 patches.
     */
    {
      char ru[8] = {0};
      if (GetEnvironmentVariableA("R1MOD_RUNTIME_UNPACK_319", ru, sizeof ru) &&
          ru[0] == '1') {
        tersafe_bypass_install_319();
        register_unpack_notify();
      }
    }
    if (engine_detect() && g_engine->build == BUILD_QA_3333) {
      g_redirects = redirects_install();
      g_scaleform = scaleform_install();
      g_fsmod = fsmod_install();
      g_onboarding = onboarding_install();
      g_intro = intro_install(0);
      matsort_install();
      texsearch_install();
      default_asset_log_install();
#ifdef R1_PRIVATE
      private_early();
#endif
    } else if (g_engine && g_engine->build == BUILD_RETAIL_319) {
      install_early_319();
    }
    CreateThread(NULL, 0, main_thread, NULL, 0, NULL);
  }
  return TRUE;
}
