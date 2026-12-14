#!/usr/bin/env python3
"""Copia el codigo recompilado para la Switch envolviendo cada acceso directo `base + <dir>` con PPC_FOLD(<dir>) (alias de la
memoria fisica por software, ver runtime/switch_compat.h) y aplicando el cambio de __rdtsc. Solo reescribe lo que cambio.

  switch_fold.py <ppc_out> <destino>
"""
import os, re, sys, hashlib
src, dst = sys.argv[1], sys.argv[2]
os.makedirs(dst, exist_ok=True)
IDENT = re.compile(r'[A-Za-z_][A-Za-z0-9_.]*')
# 29FK: accesos a la pila (r1 + constante) sin plegar: las pilas nunca estan en los alias 0xC0/0xE0 (PPC_*_S en switch_compat.h)
STACK = re.compile(r'PPC_(LOAD|STORE)_U(8|16|32|64)\((ctx\.r1\.u32(?: \+ -?(?:0x[0-9A-Fa-f]+|\d+))?)(?=[,)])')
STACKV = re.compile(r'^\(?\(?ctx\.r1\.u32(?: \+ -?(?:0x[0-9A-Fa-f]+|\d+))?\)?( & ~0xF)?\)?$')
# 29FP: barreras para los accesos sin volatile (ver switch_compat.h)
FUNC = re.compile(r'^PPC_FUNC_IMPL\(.*?^\}\n', re.M | re.S)
LABEL = re.compile(r'^(loc_[0-9A-F]+):\n', re.M)
SYNC = re.compile(r'^(\t+)// (sync|lwsync|eieio)[ \t]*\n', re.M)
def barriers(text):
    nl = [0]
    def fix(m):
        f = m.group(0)
        gotos = {}
        for g in re.finditer(r'goto (loc_[0-9A-F]+);', f): gotos.setdefault(g.group(1), []).append(g.start())
        out = []; last = 0
        for l in LABEL.finditer(f):
            if any(p > l.start() for p in gotos.get(l.group(1), [])):
                out.append(f[last:l.end()]); out.append('\tPPC_LOOP_BARRIER();\n'); last = l.end(); nl[0] += 1
        out.append(f[last:])
        return ''.join(out)
    text = FUNC.sub(fix, text)
    text, ns = SYNC.subn(lambda m: m.group(0) + m.group(1) + '__atomic_thread_fence(__ATOMIC_SEQ_CST);\n', text)
    return text, nl[0], ns
def stack(text):
    return STACK.subn(lambda m: 'PPC_%s_U%s_S(%s' % (m.group(1), m.group(2), m.group(3)), text)

def fold(text):
    out = []; i = 0; n = 0
    while True:
        j = text.find('base + ', i)
        if j < 0: out.append(text[i:]); break
        k = j + 7
        out.append(text[i:k])
        if text.startswith('PPC_', k) or text.startswith('PPC_IMAGE', k):
            i = k; continue
        if k < len(text) and text[k] == '(':
            depth = 0; e = k
            while e < len(text):
                c = text[e]
                if c == '(': depth += 1
                elif c == ')':
                    depth -= 1
                    if depth == 0: break
                e += 1
            expr = text[k:e + 1]; i = e + 1
        else:
            m = IDENT.match(text, k)
            if not m: i = k; continue
            expr = m.group(0); i = m.end()
        if STACKV.match(expr): out.append(expr); continue
        out.append('PPC_FOLD(' + expr + ')'); n += 1
    return ''.join(out), n

total = 0; tstack = [0]; tbar = [0, 0]
for f in sorted(os.listdir(src)):
    p = os.path.join(src, f)
    if not os.path.isfile(p): continue
    t = open(p, encoding='utf-8', errors='surrogateescape').read()
    if f.startswith('ppc_recomp.') and f.endswith('.cpp'):
        t, n = fold(t); total += n
        t, m = stack(t); tstack[0] += m
        t, lb, sb = barriers(t); tbar[0] += lb; tbar[1] += sb
    elif f == 'sw_helpers_inline.h':
        t, m = stack(t); tstack[0] += m
    elif f == 'sw_leaves_inline.h':   # 29FN: cuerpos copiados del codigo generado: mismo tratamiento que ppc_recomp.*.cpp
        t, k = fold(t); total += k
        t, m = stack(t); tstack[0] += m
    elif f == 'ppc_context.h':
        old = 'asm volatile("mrs %0, cntvct_el0\\n\\t"\n                 : "=r"(ret)::"memory");\n    return ret;'
        new = 'asm volatile("mrs %0, cntpct_el0" : "=r"(ret)::"memory");   /* Switch: 19,2 MHz -> 50 MHz */\n    return ret * 125 / 48;'
        if old in t: t = t.replace(old, new)
        elif new not in t: sys.exit("switch_fold: no se encontro __rdtsc en ppc_context.h")
        # 29GK: comparaciones siempre en linea (GCC dejaba fuera compare(double,double): 1,9 % del hilo del juego solo en llamadas);
        # con los cr en variables locales, en linea desaparecen los campos que nadie mira. Mismo resultado con NaN (lt/gt/eq a 0).
        oc = """        un = __builtin_isnan(left) || __builtin_isnan(right);
        lt = !un && (left < right);
        gt = !un && (left > right);
        eq = !un && (left == right);"""
        nc = """        un = __builtin_isunordered(left, right);
        lt = __builtin_isless(left, right);
        gt = __builtin_isgreater(left, right);
        eq = left == right;"""
        if oc in t: t = t.replace(oc, nc)
        elif nc not in t: sys.exit("switch_fold: no se encontro compare(double,double) en ppc_context.h")
        t = re.sub(r'(?<!always_inline\)\) )\binline void (compare|setFromMask)\(', r'__attribute__((always_inline)) inline void \1(', t)
        # 29HP: modo de coma flotante (idea CG-13 de blur-nx / renut_nx_ultimate_base, solo la idea). g_fpModo (runtime, OBLIVION_FPMODO):
        # 0 = como lo genera XenonRecomp (las instrucciones VMX hacen msr fpcr SIEMPRE: ~41 ciclos cada una en el A57), 1 = esas tambien
        # solo si el modo guardado no es ya el bueno (exacto: nadie mas toca el FPCR del hilo), 2 = un solo modo (con vaciado de
        # desnormales) para todo: no exacto con desnormales en la FPU escalar (la VMX de la Xbox ya los vacia).
        # 30AR: OBLIVION_FPMODO (y OBLIVION_AB_PRUEBA=fp) solo valen compilando con -DOBLIVION_FPMODO_PRUEBA.
        if 'kFpModo' not in t:
            ou = """    inline void enableFlushModeUnconditional() noexcept
    {
        csr |= FlushMask;
        setcsr(csr);
    }

    inline void disableFlushModeUnconditional() noexcept
    {
        csr &= ~FlushMask;
        setcsr(csr);
    }"""
            nu = """    inline void enableFlushModeUnconditional() noexcept
    {
        if (kFpModo) [[likely]] { enableFlushMode(); return; }
        csr |= FlushMask;
        setcsr(csr);
    }

    inline void disableFlushModeUnconditional() noexcept
    {
        if (kFpModo) [[likely]] { disableFlushMode(); return; }
        csr &= ~FlushMask;
        setcsr(csr);
    }"""
            od = """    inline void disableFlushMode() noexcept
    {
        if ((csr & FlushMask) != 0) [[unlikely]]"""
            nd = """    inline void disableFlushMode() noexcept
    {
        if (kFpModo == 2) { enableFlushMode(); return; }
        if ((csr & FlushMask) != 0) [[unlikely]]"""
            if ou not in t or od not in t: sys.exit("switch_fold: no se encontro enable/disableFlushMode en ppc_context.h")
            t = t.replace(ou, nu).replace(od, nd)
            k = t.index('struct PPCFPSCRRegister') if 'struct PPCFPSCRRegister' in t else -1
            if k < 0: sys.exit("switch_fold: no se encontro PPCFPSCRRegister")
            t = t[:k] + '#ifdef OBLIVION_FPMODO_PRUEBA   // 30AR: en la version normal es una constante (antes se leia de memoria en cada funcion)\nextern int g_fpModo __attribute__((visibility("hidden")));   // 29HP (runtime/main.cpp)\n#define kFpModo g_fpModo\n#else\nstatic constexpr int kFpModo = 1;\n#endif\n' + t[k:]
    q = os.path.join(dst, f)
    if os.path.exists(q) and open(q, encoding='utf-8', errors='surrogateescape').read() == t: continue
    open(q, 'w', encoding='utf-8', errors='surrogateescape').write(t)
print(f"   accesos directos envueltos con PPC_FOLD: {total}; accesos a la pila sin plegar: {tstack[0]}; barreras de bucle: {tbar[0]}, de sync/eieio: {tbar[1]}")
