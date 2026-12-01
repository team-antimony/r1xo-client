/* The exe's import slots: the pointers its code calls the system through. Needs std_include.h first. */
#ifndef R1_IMPORTS_H
#define R1_IMPORTS_H

/* the first slot in the exe's import directory that holds target, NULL if there is none */
DWORD *import_slot(FARPROC target);
/* A 3.19 slot by address, for the packed retail exe (runtime_unpack_319=1): its PE header keeps the packer's import
 * directory after it unpacks, so import_slot() finds none of the game's imports. slot_va and call_va are IDA
 * addresses in the statically unpacked image; the slot is returned only when the code at call_va calls through it,
 * NULL (and a log line) otherwise. What it holds is not compared with the system's function: the packer may fill it
 * with another address. Only for use once the game has started: earlier the slot may not be filled yet. */
DWORD *import_slot_319(unsigned slot_va, unsigned call_va);
/* writes fn into the slot; 0 if the page cannot be made writable */
int import_slot_set(DWORD *slot, const void *fn);

#endif
