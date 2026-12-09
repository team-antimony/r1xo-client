/* Engine reference map for the CoD Online 3.19.26.22 retail build (file version 1649370, IDA base 0x400000).
 *
 * Same purpose as engine_map.h, for the second build r1-mod recognises. The addresses are those of the
 * client's unpacked code; the exe has no relocations, so they are also the runtime addresses (A() adds 0).
 * r1-mod uses the command and dvar rows (game.c) and the renderer and window rows (render.c, for the version
 * banner and the overlay console); the rest is reference for porting the other components. This build names nothing in its messages (Com_Error takes numeric ids such as "897"), so the
 * map was made from structure: the command executor, the dvar registrars and their callers.
 *
 * Deliberately not here, as in engine_map.h: the Demonware transport, the file layer and the WinMain
 * start-up gate.
 *
 * Dvar layout (0x4C bytes): name +0x00, flags +0x04, type +0x08 (0 bool, 1 float, 2-4 vec2-vec4, 5 int,
 * 6 enum, 7 string, 8 color), modified +0x09, current +0x0C, latched +0x1C, reset +0x2C, domain +0x3C,
 * change callback +0x44, hash chain next +0x48. Name, type and value sit where QA 3.3.3.3 has them. */
#ifndef R1_ENGINE_MAP_319_H
#define R1_ENGINE_MAP_319_H

/* --- command buffer --- */
#define EA319_CMD_TEXT           0x76595A4u /* cmd_text[]: {char *data, int maxsize, int cmdsize}, 12 bytes each; [0] is the console's */
#define EA319_CMD_TEXT_LOCK      0x81A55A0u /* CRITICAL_SECTION held around every cmd_text access */
#define EA319_CBUF_INSERT_TEXT   0x4F2BC0u  /* __usercall text in edi; puts a line at the front of cmd_text[0] */
#define EA319_CBUF_EXECUTE       0x4F2EC0u  /* cdecl (buffer, source); splits on ; and newline, runs each command */
/* Cbuf_AddText is not a function in this build: it is inlined at about 49 call sites (copy to data + cmdsize
 * under the lock). game.c appends the same way. */

/* --- commands --- */
#define EA319_CMD_FUNCTIONS      0x33303B0u /* the one command list: node {next, name, func}; the executor moves a hit to the front */
#define EA319_CMD_ARGC           0x3306994u /* int[], indexed by [EA319_CMD_LEVEL] */
#define EA319_CMD_ARGV_TABLE     0x33069D4u /* const char **[], indexed by [EA319_CMD_LEVEL] */
#define EA319_CMD_LEVEL          0x3306910u
#define EA319_CMD_ARGV           0x443F60u  /* cdecl const char *(int) */
#define EA319_CMD_ARGS           0x4F34D0u  /* __usercall first in eax, out in ecx, (size): joins the arguments */
#define EA319_CMD_TOKENIZE       0x4F36C0u  /* fills argc / argv for a new level */
#define EA319_CMD_END_TOKENIZE   0x4F3760u  /* drops the level again */
#define EA319_CMD_EXECUTE_SINGLE 0x4F3890u  /* cdecl (buffer, source, text): tokenize, find in the list, call */
#define EA319_CMD_FIND_COMMAND   0x4F37A0u  /* __usercall name in esi */
#define EA319_CMD_ADD_INTERNAL   0x4F37F0u  /* cdecl (name, func, node); no-op when the name exists */
#define EA319_CMD_REMOVE         0x4F3820u  /* cdecl (name) */
#define EA319_DVAR_COMMAND       0x66C1D0u  /* "<dvar> [value]" typed as a command: the executor's fallback */

/* --- dvars: storage --- */
#define EA319_DVAR_HASH          0x80F8E30u /* dvar *[1024] by name hash; chain next at +0x48 */
#define EA319_DVAR_POOL          0x80F9E30u /* dvar[4096], 0x4C bytes each */
#define EA319_DVAR_COUNT         0x80F4E10u

/* --- dvars: registration (find or create; an existing dvar is re-registered) --- */
#define EA319_DVAR_REGISTER_BOOL    0x770890u /* cdecl dvar *(name, char value, flags, desc); type 0 */
#define EA319_DVAR_REGISTER_INT     0x770940u /* cdecl dvar *(name, value, min, max, flags, desc); type 5 */
#define EA319_DVAR_REGISTER_FLOAT   0x7709F0u /* cdecl dvar *(name, float value, min, max, flags, desc); type 1 */
#define EA319_DVAR_REGISTER_STRING  0x770C60u /* cdecl dvar *(name, value, flags, desc); type 7 */
#define EA319_DVAR_REGISTER_VEC3    0x770A90u /* type 3 */
#define EA319_DVAR_REGISTER_VEC4    0x770BB0u /* type 4 */
#define EA319_DVAR_REGISTER_ENUM    0x770CB0u /* cdecl dvar *(name, const char **values, default, flags, desc); type 6 */
#define EA319_DVAR_REGISTER_COLOR   0x770D60u /* cdecl dvar *(name, r, g, b, a, flags, desc); type 8 */
#define EA319_DVAR_REGISTER_VARIANT 0x7707E0u /* cdecl dvar *(name, type, flags, value..., desc) */

/* --- dvars: lookup, read and set --- */
#define EA319_DVAR_FIND             0x76F190u /* cdecl dvar *(name), case-insensitive */
#define EA319_DVAR_GET_BOOL         0x76F270u /* cdecl bool(name) */
#define EA319_DVAR_GET_INT          0x76F2B0u /* cdecl int(name) */
#define EA319_DVAR_GET_STRING       0x76F330u /* __usercall name in eax */
#define EA319_DVAR_SET_VARIANT      0x76EDF0u /* cdecl (dvar, value[4], source): the setter every other one ends in */
#define EA319_DVAR_SET_INT          0x771320u /* cdecl (dvar, int) */
#define EA319_DVAR_SET_FLOAT        0x771060u /* __usercall dvar in esi, (float, source) */
#define EA319_DVAR_SET_STRING       0x771240u /* __usercall dvar in esi, (const char *) */
#define EA319_DVAR_SET_FROM_STRING  0x7713A0u /* (string, source); dvar in a register */
#define EA319_DVAR_SET_COMMAND      0x7716D0u /* by name, from text; what "<dvar> <value>" in the console ends in */

/* --- errors and formatting --- */
#define EA319_COM_ERROR             0x4F82E0u /* cdecl (code, fmt, ...); fmt is a numeric id plus arguments */
#define EA319_COM_SPRINTF           0x774900u /* cdecl (buf, size, fmt, ...) */
#define EA319_VA                    0x774980u
#define EA319_COM_EXEC_CONFIG       0x4F6A90u /* queues "exec config_mp.cfg" */

/* --- client --- */
#define EA319_CL_CONNECT_TO_HOST    0x470360u
#define EA319_CL_PARSE_GAMESTATE    0x473180u
#define EA319_CL_CHECK_FOR_RESEND   0x5C05F0u
#define EA319_HWND                  0x81AA758u /* main window: set by the window procedure 0x780860 on WM_CREATE,
                                                  cleared on WM_DESTROY; compared with GetForegroundWindow 0x77AD80 */
#define EA319_KEYCATCHERS           0x76446A8u /* int; bit 0 KEYCATCH_CONSOLE, 0x10/0x40 tested in CL_MouseMove 0x5B1490 */
#define EA319_CONNSTATE             0x76446B0u /* keycatchers + 8 as in QA; 0 lobby, 1..8 connecting/loading, 9 primed, 10 in a match */

/* --- renderer (Direct3D 9; Direct3DCreate9Ex when d3d9.dll has it, 0xBE6370) --- */
#define EA319_DX_D3D                0x11C0E88u /* IDirect3D9(Ex) * */
#define EA319_DX_DEVICE             0x11C0E8Cu /* IDirect3DDevice9(Ex) * (dx.device) */
#define EA319_ENDFRAME_FN           0xBE07F0u  /* the frame's end: ... call 0xC1AE70, EndScene (vtable +0xA8) */
#define EA319_ENDFRAME_SITE         0xBE08D5u  /* call EA319_ENDFRAME, right before EndScene (QA 0xA98795) */
#define EA319_ENDFRAME              0xC1AE70u  /* cdecl (void *), result unused (QA 0xAD3DA0) */
#define EA319_FRAME_SITE            0x47550Cu  /* end of the client's 2D pass 0x4754C0, main thread (QA 0x47010F) */
#define EA319_FRAME_MARKER          0xBEC880u  /* queues render command 0x4001F (QA 0xAA7300) */
#define EA319_DRAW_TEXT             0xBEB720u  /* R_AddCmdDrawText, cdecl, QA 0xAA61A0's arguments */
#define EA319_DEV_FONT              0x1C1F6C8u /* font handle of "fonts/smallDevFont" (0x4547E3) */
#define EA319_SCRPLACE              0x1C2B1A0u /* ScreenPlacement, as QA 0x1A32500 (read by the FPS graph 0x474922) */
#define EA319_COLOR_WHITE           0xDA3288u  /* float[4] 1,1,1,1 */

/* --- onboarding (UiCppOnboarding: first login, character, experience, controls, tutorial map) --- */
#define EA319_ONBOARD_STEP          0x73DD30u  /* char __stdcall (step *, const char **next_event): one step's "needed?" test */
#define EA319_ONBOARD_STEP_SITE1    0x73DCF7u  /* the two calls of EA319_ONBOARD_STEP in the step loop 0x73DCE0 */
#define EA319_ONBOARD_STEP_SITE2    0x73DD09u
#define EA319_IS_ONBOARD_COMPLETE   0x6B02A0u  /* cdecl char(void): flag onboard_complete or unlock un_mp_tutorial (QA 0x5C36F0) */
#define EA319_CHAR_SELECTED         0x6BBD50u  /* cdecl char(void): flag onboard_character_selected */
#define EA319_SET_NOTIFY_FLAG       0x6B01D0u  /* usercall eax = flag name; sets uiNotificationFlags row, only in profile state 0 or 2 */

/* --- client game pointer (predicted playerState is at the start of cg) --- */
#define EA319_CLIENT_TABLE    0x1C1D188u /* unsigned[8]: encoded cg pointers, indexed by EA319_CLIENT_SLOT */
#define EA319_CLIENT_SLOT     0x82C3B58u /* unsigned: index into EA319_CLIENT_TABLE; valid 0..7 */
#define EA319_CLIENT_XOR      0xFBB2C97Au /* cg = EA319_CLIENT_TABLE[slot] ^ EA319_CLIENT_XOR */

/* --- accepted snapshot and playerState (cx_snap reads these; base = client + EA319_SNAP_BASE) --- */
#define EA319_SNAP_BASE       12    /* the accepted snapshot starts here inside the client object */
#define EA319_SNAP_PS_SIZE    0x1B8 /* 440 bytes: the accepted playerState */
#define EA319_SNAP_HEADER_OFF 15228 /* 3807 * 4, counted from the snapshot base */
#define EA319_SNAP_HEADER_DW  16    /* u32 words in the snapshot header */

/* --- zone and resource loading state (cx_zone status) --- */
#define EA319_ZONE_PENDING    0x239B11Cu /* u32: pending zone count, cleared before the batch loads */
#define EA319_ZONE_LOADED     0x1E2ACF4u /* u32: tracked zone slots (includes in-flight) */
#define EA319_ZONE_LIMIT      214        /* enqueue rejects past this */
#define EA319_RES_QUEUE_A     0x1CD7F04u /* u32: resource work queue A count */
#define EA319_RES_QUEUE_B     0x1CD9F0Cu /* u32: resource work queue B count */
#define EA319_RES_QUEUE_LIMIT 2048       /* enqueue rejects past this, per queue */
#define EA319_ZONE_EVENT_DONE 0x7886E60u /* u32 handle: resource queue done event */
#define EA319_ZONE_EVENT_GATE 0x7886FB8u /* u32 handle: resource queue gate event */
#define EA319_ASSET_TYPE_COUNT 46        /* 0..45 (physpreset .. marketplacedata) */
#define EA319_POOL_SIZE       0xE5C110u  /* u32 g_poolSize[46] (DB_InitPools 0x49C690) */
#define EA319_XASSET_POOL     0xE5C3F0u  /* void *DB_XAssetPool[46]; [0] = freeHead */
#define EA319_ASSET_NAMES     0xE5C808u  /* const char *g_assetNames[46] */

/* --- Direct3D 9 device state (cx_dx) --- */
#define EA319_DX_LOST         0x11C0EE8u /* u8: device-lost flag */
#define EA319_DX_EXTENDED     0x11C0E84u /* u8: extended-device byte */
#define EA319_DX_PRESENTCLK   0x10BA280u /* u32: present clock */
#define EA319_DX_GPUDONE      0x10BA304u /* u32: GPU completed */
#define EA319_DX_GPUSUBMIT    0x10BA364u /* u32: GPU submitted */
#define EA319_DX_ALLOCFAIL    0x10BA360u /* u8: allocation-failure byte */
#define EA319_ARENA_LOW       0x8167ED4u /* u32: Scaleform arena low cursor */
#define EA319_ARENA_UPPER     0x8168E78u /* u32: Scaleform arena upper frontier */
#define EA319_SF_SEGMENTS     0xE68F30u  /* u32: Scaleform segment count; capacity 64 */

#endif
