"""IDA script: every dvar a build registers, with its arguments and the global its pointer goes to.

Run inside IDA (or the IDA MCP execute_python) on the QA 3.3.3.3 or the 3.19.26.22 database:

    exec(open(r"D:\\r1-mod\\tools\\dev\\ida_dvar_table.py").read())
    rows = dvar_table(REGISTRARS_319)          # or REGISTRARS_QA
    write_tsv(rows, r"D:\\r1-mod\\tools\\data\\dvars319_raw.tsv")

Both builds register dvars under numbers ("965") instead of names. Each call site of a Dvar_Register* function is
read back to the previous call: pushes, `sub esp`, `fld` of constants and `fstp`/`mov` into the outgoing argument area
are replayed so the arguments are known (float defaults included); arguments that come from registers or locals stay
empty. After the call, the first `mov ds:global, eax` (or a register copied from eax) is the dvar pointer.
"""
import re
import struct

import ida_bytes
import ida_funcs
import ida_ua
import idautils
import idc

# address -> (type, argument kinds). Kinds: s string, i int, f float, b byte, x raw dword
REGISTRARS_319 = {
    0x770890: ("bool", "s b i s"),
    0x770940: ("int", "s i i i i s"),
    0x7709F0: ("float", "s f f f i s"),
    0x770C60: ("string", "s s i s"),
    0x770A90: ("vec3", "s f f f f f i s"),
    0x770BB0: ("vec4", "s f f f f f f i s"),
    0x770CB0: ("enum", "s x i i s"),
    0x770D60: ("color", "s f f f f i s"),
    0x7707E0: ("variant", "s i i x x x x x x s"),
}
REGISTRARS_QA = {
    0x633A00: ("bool", "s b i s"),
    0x633AB0: ("int", "s i i i i s"),
    0x633B60: ("float", "s f f f i s"),
    0x633DD0: ("string", "s s i s"),
    0x633C00: ("vec3", "s f f f f f i s"),
    0x633CB0: ("vec2", "s f f f f i s"),
    0x633D20: ("vec4", "s f f f f f f i s"),
    0x633E20: ("enum", "s x i i s"),
    0x633ED0: ("color", "s f f f f i s"),
    0x633950: ("variant", "s i i x x x x x x s"),
}

ESP = 4  # register number of esp in IDA's x86 module


def _insns_before(call_ea, limit=60):
    """the instructions from just after the previous call (or `limit` back) up to call_ea"""
    out, ea = [], call_ea
    fn = ida_funcs.get_func(call_ea)
    lo = fn.start_ea if fn else call_ea - 0x400
    for _ in range(limit):
        ea = idc.prev_head(ea, lo)
        if ea == idc.BADADDR or ea < lo or idc.print_insn_mnem(ea) == "call":
            break
        out.append(ea)
    return out[::-1]


def _read_const(ea, size):
    b = ida_bytes.get_bytes(ea, size)
    if not b:
        return None
    return struct.unpack("<d" if size == 8 else "<f", b)[0]


def _esp_disp(insn, op):
    """displacement when the operand is [esp+disp], else None"""
    if op.type not in (ida_ua.o_displ, ida_ua.o_phrase):
        return None
    text = idc.print_operand(insn.ea, op.n)
    if "[esp" not in text or "+e" in text.replace("[esp", ""):
        return None
    return op.addr & 0xFFFFFFFF if op.type == ida_ua.o_displ else 0


_REGNO = {"eax": 0, "ecx": 1, "edx": 2, "ebx": 3, "ebp": 5, "esi": 6, "edi": 7}


def _slot(insn, op, esp, regs):
    """stack offset written by a memory operand: [esp+d], or [reg+d] where reg holds a copy of esp"""
    d = _esp_disp(insn, op)
    if d is not None:
        return esp + d
    if op.type not in (ida_ua.o_displ, ida_ua.o_phrase):
        return None
    mt = re.match(r"^(?:\w+ ptr )?\[(e[a-z]{2})(?:\+([0-9A-F]+)h?)?\]$", idc.print_operand(insn.ea, op.n))
    if not mt or mt.group(1) not in _REGNO:
        return None
    base = regs.get(_REGNO[mt.group(1)])
    if not base or base[0] != "sp":
        return None
    return base[1] + (int(mt.group(2), 16) if mt.group(2) else 0)


def _args(call_ea, count):
    esp, mem, regs, fpu = 0, {}, {}, []
    for ea in _insns_before(call_ea):
        insn = ida_ua.insn_t()
        if not ida_ua.decode_insn(insn, ea):
            continue
        m = insn.get_canon_mnem()
        a, b = insn.ops[0], insn.ops[1]
        if m.startswith("f"):
            # x87 forms keep the memory operand in whichever slot is not the implicit st register
            a = next((o for o in (insn.ops[0], insn.ops[1], insn.ops[2]) if o.type in (ida_ua.o_mem, ida_ua.o_displ, ida_ua.o_phrase)), a)
        if m == "push":
            esp -= 4
            if a.type == ida_ua.o_imm:
                mem[esp] = ("i", a.value)
            elif a.type == ida_ua.o_reg:
                mem[esp] = regs.get(a.reg)
            else:
                mem[esp] = None
        elif m in ("sub", "add") and a.type == ida_ua.o_reg and a.reg == ESP and b.type == ida_ua.o_imm:
            esp += -b.value if m == "sub" else b.value
        elif m == "mov" and a.type == ida_ua.o_reg:
            if b.type == ida_ua.o_imm:
                regs[a.reg] = ("i", b.value)
            elif b.type == ida_ua.o_reg:
                regs[a.reg] = ("sp", esp) if b.reg == ESP else regs.get(b.reg)
            else:
                regs[a.reg] = None
        elif m == "mov" and _slot(insn, a, esp, regs) is not None:
            v = ("i", b.value) if b.type == ida_ua.o_imm else regs.get(b.reg) if b.type == ida_ua.o_reg else None
            mem[_slot(insn, a, esp, regs)] = v
        elif m in ("fld", "fild"):
            if m == "fld" and a.type == ida_ua.o_mem:
                fpu.append(_read_const(a.addr, 8 if a.dtype == ida_ua.dt_double else 4))
            else:
                fpu.append(None)
        elif m == "fld1":
            fpu.append(1.0)
        elif m == "fldz":
            fpu.append(0.0)
        elif m in ("fst", "fstp"):
            top = fpu[-1] if fpu else None
            d = _slot(insn, a, esp, regs)
            if d is not None:
                mem[d] = ("f", top) if top is not None else None
            if m == "fstp" and fpu:
                fpu.pop()
        elif m in ("fchs",) and fpu and fpu[-1] is not None:
            fpu[-1] = -fpu[-1]
        elif m in ("lea", "xor", "or", "and", "movzx", "movsx", "pop", "imul", "shl", "shr") and a.type == ida_ua.o_reg:
            if m == "xor" and b.type == ida_ua.o_reg and a.reg == b.reg:
                regs[a.reg] = ("i", 0)
            elif m == "pop":
                regs[a.reg] = mem.get(esp)
                esp += 4
            else:
                regs[a.reg] = None
        elif m.startswith("f") and m not in ("fnstsw", "fcom", "fcomp", "fucom", "fucomp"):
            fpu.append(None) if m.startswith("fld") else None
    return [mem.get(esp + 4 * i) for i in range(count)]


def _pointer_after(call_ea, limit=20):
    alias = {0}  # eax
    ea = call_ea
    for _ in range(limit):
        ea = idc.next_head(ea)
        insn = ida_ua.insn_t()
        if not ida_ua.decode_insn(insn, ea):
            break
        m = insn.get_canon_mnem()
        a, b = insn.ops[0], insn.ops[1]
        if m in ("call", "retn", "jmp"):
            break
        if m == "mov" and a.type == ida_ua.o_mem and b.type == ida_ua.o_reg and b.reg in alias:
            return a.addr
        if m == "mov" and a.type == ida_ua.o_reg and b.type == ida_ua.o_reg and b.reg in alias:
            alias.add(a.reg)
            continue
        if a.type == ida_ua.o_reg and a.reg in alias and m not in ("test", "cmp", "push"):
            alias.discard(a.reg)
            if not alias:
                break
    return None


def _string(v):
    if not v or v[0] != "i":
        return None
    if not idc.is_loaded(v[1]):
        return None
    if ida_bytes.get_byte(v[1]) == 0:
        return ""
    s = idc.get_strlit_contents(v[1], -1, idc.STRTYPE_C)
    return s.decode("latin-1") if s is not None else None


def _fmt(kind, v):
    if v is None:
        return ""
    t, x = v
    if kind == "s":
        s = _string(v)
        return s if s is not None else "0x%X" % x
    if kind == "f":
        if t == "f":
            return "%g" % x
        return "%g" % struct.unpack("<f", struct.pack("<I", x & 0xFFFFFFFF))[0]
    if kind == "b":
        return str(x & 0xFF)
    if kind == "i":
        x &= 0xFFFFFFFF
        return str(x - (1 << 32) if x & 0x80000000 else x) if x < 0x10000000 or x & 0x80000000 else "0x%X" % x
    return "0x%X" % (x & 0xFFFFFFFF)


_VARIANT_TYPES = {0: "bool", 1: "float", 2: "vec2", 3: "vec3", 4: "vec4", 5: "int", 6: "enum", 7: "string", 8: "color"}


def _variant(args):
    """Dvar_RegisterVariant(name, type, flags, value[4], domain[2], desc) as the typed registrar's argument list"""
    t = args[1][1] if args[1] and args[1][0] == "i" else None
    typ = _VARIANT_TYPES.get(t)
    if typ is None:
        return "variant", [_fmt("x", v) for v in args[1:-1]]
    flags, val, dom = _fmt("i", args[2]), args[3:7], args[7:9]
    if typ == "bool":
        return typ, [_fmt("b", val[0]), flags]
    if typ == "string":
        return typ, [_fmt("s", val[0]), flags]
    if typ == "int":
        return typ, [_fmt("i", val[0]), _fmt("i", dom[0]), _fmt("i", dom[1]), flags]
    if typ == "enum":
        return typ, [_fmt("x", dom[0]), _fmt("i", val[0]), flags]
    if typ == "color":
        return typ, [_fmt("x", val[0]), flags]
    n = {"float": 1, "vec2": 2, "vec3": 3, "vec4": 4}[typ]
    return typ, [_fmt("f", v) for v in val[:n]] + [_fmt("f", dom[0]), _fmt("f", dom[1]), flags]


def dvar_table(registrars):
    rows = []
    for reg, (typ, kinds) in registrars.items():
        kinds = kinds.split()
        for site in idautils.CodeRefsTo(reg, 0):
            fn = ida_funcs.get_func(site)
            if idc.print_insn_mnem(site) != "call" or (fn and fn.start_ea in registrars):
                continue  # the registrars' own calls into each other
            args = _args(site, len(kinds))
            ptr = _pointer_after(site)
            fn = ida_funcs.get_func(site)
            row_type, row_args = typ, [_fmt(k, v) for k, v in zip(kinds[1:-1], args[1:-1])]
            if typ == "variant":
                row_type, row_args = _variant(args)
            rows.append({
                "name": _fmt("s", args[0]),
                "type": row_type,
                "args": row_args,
                "desc": _fmt("s", args[-1]),
                "pointer": "0x%X" % ptr if ptr else "",
                "site": "0x%X" % site,
                "func": "0x%X" % fn.start_ea if fn else "",
            })
    rows.sort(key=lambda r: (int(r["name"]) if r["name"].isdigit() else 1 << 30, r["name"], r["site"]))
    return rows


def write_tsv(rows, path):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("name\ttype\tvalue/min/max/flags\tpointer\tsite\tfunc\tdesc\n")
        for r in rows:
            f.write("\t".join([r["name"], r["type"], " ".join(r["args"]), r["pointer"], r["site"], r["func"],
                               r["desc"].replace("\t", " ").replace("\n", " ")]) + "\n")
