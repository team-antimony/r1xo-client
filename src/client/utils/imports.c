#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include "utils/imports.h"

DWORD *import_slot(FARPROC target)
{
    unsigned char *base = (unsigned char *)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    IMAGE_IMPORT_DESCRIPTOR *imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress);
    if (!dir.VirtualAddress || !target)
        return NULL;
    for (; imp->Name; imp++) {
        IMAGE_THUNK_DATA *t = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
        for (; t->u1.Function; t++)
            if ((FARPROC)t->u1.Function == target)
                return (DWORD *)&t->u1.Function;
    }
    return NULL;
}

DWORD *import_slot_319(unsigned slot_va, unsigned call_va)
{
    const unsigned char *call = (const unsigned char *)A(call_va);
    DWORD *slot = (DWORD *)A(slot_va);
    /* FF 15 imm32: call dword ptr [slot] */
    if (call[0] != 0xFF || call[1] != 0x15 || *(const DWORD *)(call + 2) != (DWORD)(uintptr_t)slot || !*slot) {
        out(BRAND_LOG_PREFIX "no call through the import slot 0x%x at 0x%x (bytes %02x %02x %02x %02x %02x %02x)\n", slot_va,
            call_va, call[0], call[1], call[2], call[3], call[4], call[5]);
        return NULL;
    }
    return slot;
}

int import_slot_set(DWORD *slot, const void *fn)
{
    DWORD old;
    if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old))
        return 0;
    *slot = (DWORD)(uintptr_t)fn;
    VirtualProtect(slot, sizeof *slot, old, &old);
    return 1;
}
