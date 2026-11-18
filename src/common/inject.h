/* Load DLLs into a process created with CREATE_SUSPENDED, before its entry point runs.
 * Used by the launcher (r1-iips.dll and r1-mod.dll into the client) and by r1-iips.dll (itself into
 * IIPSHostApp.exe). The entry point is held on `jmp $` until the loader has finished, every DLL is
 * loaded with LoadLibraryA in a remote thread, then the entry bytes are restored and the thread runs on.
 * Header-only so each program gets its own static copy. */
#ifndef R1_INJECT_H
#define R1_INJECT_H

#include <windows.h>
#include <string.h>

/* Returns how many DLLs loaded; ok[i] (if given) is 1 for each one that did. 0 also when the entry
 * point was never reached. The thread is resumed in every case where it was suspended by us. */
static int inject_dlls(PROCESS_INFORMATION *pi, const char *const *dlls, int count, int *ok)
{
    CONTEXT ctx;
    unsigned char saved[2], spin[2] = {0xEB, 0xFE};
    SIZE_T done;
    DWORD old, code;
    void *entry, *remote;
    HANDLE th;
    int i, reached = 0, loaded = 0;
    LPTHREAD_START_ROUTINE load =
        (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA");

    for (i = 0; ok && i < count; i++)
        ok[i] = 0;
    ctx.ContextFlags = CONTEXT_FULL;
    if (!GetThreadContext(pi->hThread, &ctx)) /* a new suspended process: eax = image entry point */
        return 0;
    entry = (void *)(uintptr_t)ctx.Eax;
    if (!ReadProcessMemory(pi->hProcess, entry, saved, 2, &done) ||
        !VirtualProtectEx(pi->hProcess, entry, 2, PAGE_EXECUTE_READWRITE, &old) ||
        !WriteProcessMemory(pi->hProcess, entry, spin, 2, &done))
        return 0;
    FlushInstructionCache(pi->hProcess, entry, 2);
    ResumeThread(pi->hThread);
    for (i = 0; i < 400; i++) {
        Sleep(25);
        SuspendThread(pi->hThread);
        ctx.ContextFlags = CONTEXT_CONTROL;
        reached = GetThreadContext(pi->hThread, &ctx) && (void *)(uintptr_t)ctx.Eip == entry;
        if (reached)
            break;
        ResumeThread(pi->hThread);
    }
    if (!reached) /* left spinning would hang it; the caller terminates the process */
        return 0;
    /* main thread suspended at the entry point; every static import is loaded */
    for (i = 0; i < count; i++) {
        size_t len = strlen(dlls[i]) + 1;
        code = 0;
        remote = VirtualAllocEx(pi->hProcess, NULL, len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (remote && WriteProcessMemory(pi->hProcess, remote, dlls[i], len, &done)) {
            th = CreateRemoteThread(pi->hProcess, NULL, 0, load, remote, 0, NULL);
            if (th) {
                WaitForSingleObject(th, 20000);
                GetExitCodeThread(th, &code); /* low 32 bits of the module handle */
                CloseHandle(th);
            }
        }
        if (remote)
            VirtualFreeEx(pi->hProcess, remote, 0, MEM_RELEASE);
        if (code) {
            loaded++;
            if (ok)
                ok[i] = 1;
        }
    }
    WriteProcessMemory(pi->hProcess, entry, saved, 2, &done);
    VirtualProtectEx(pi->hProcess, entry, 2, old, &old);
    FlushInstructionCache(pi->hProcess, entry, 2);
    ResumeThread(pi->hThread);
    return loaded;
}

#endif
