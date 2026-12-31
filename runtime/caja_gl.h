// 30GI (cajavista.h): la mitad del hilo de la GPU. Lo incluye gpu_gl_impl.h.
static float CajaMedio(uint16_t h)
{
    const int e = (h >> 10) & 31; const float m = (h & 1023) / 1024.0f, s = h & 0x8000 ? -1.0f : 1.0f;
    return e == 0 ? s * m / 16384.0f : s * (1 + m) * std::ldexp(1.0f, e - 15);
}
static float CajaF(uint32_t a) { uint32_t v; std::memcpy(&v, g_base + a, 4); v = __builtin_bswap32(v); float f; std::memcpy(&f, &v, 4); return f; }
static void CajaVertice(const uint32_t* regs, const VsObj& V, uint32_t i, float* p)   // posicion de modelo del vertice i
{
    const uint32_t fc0 = regs[0x4800 + 2 * V.pos.k], fc1 = regs[0x4801 + 2 * V.pos.k];
    uint32_t d[3] = {}; std::memcpy(d, g_base + Phys(fc0 & ~3u) + (size_t)(i * V.pos.stride) * 4, V.pos.fmt == 32 ? 8 : 12);
    if ((fc1 & 3) == 2) for (uint32_t& x : d) x = __builtin_bswap32(x);
    float t[4] = {0, 0, 0, 1};
    if (V.pos.fmt == 32) for (int k = 0; k < 4; k++) t[k] = CajaMedio((uint16_t)(d[k >> 1] >> (16 * (k & 1))));
    else std::memcpy(t, d, 12);
    for (int k = 0; k < 3; k++) { const uint32_t s = (V.posSwz >> (3 * k)) & 7; p[k] = s < 4 ? t[s] : 0.0f; }
}
static void CajaAprende1(const uint32_t* regs, const VsObj& V, uint32_t minIdx, uint32_t maxIdx)
{
    const uint32_t geo = regs[kRegCajGeo], clave = regs[kRegCajPase]; if (!geo || !GuestIsCommitted(geo) || !GuestIsCommitted(geo + 543)) return;
    const uint32_t fot = g_tapFot.load(std::memory_order_relaxed);
    CajaGeo* c = nullptr; CajaGeo* libre = nullptr;
    for (uint32_t h = (geo >> 2) * 2654435761u >> 19, k = 0; k < 8; k++)
    {
        CajaGeo& x = g_caj[(h + k) & (kCajN - 1)]; const uint32_t g = x.geo.load(std::memory_order_relaxed);
        if (g == geo) { c = &x; break; }
        if (!libre && (!g || fot - x.uso.load(std::memory_order_relaxed) > 600)) libre = &x;
    }
    uint32_t data; std::memcpy(&data, g_base + geo + 520, 4); data = __builtin_bswap32(data);
    uint32_t nv = 0, bnd[4] = {};
    if (data >= 0x40000000u && data < 0xC0000000u && GuestIsCommitted(data) && GuestIsCommitted(data + 31)) { uint16_t v; std::memcpy(&v, g_base + data + 8, 2); nv = __builtin_bswap16(v); std::memcpy(bnd, g_base + data + 12, 16); }
    if (!c || c->data != data || c->nv != nv || std::memcmp(c->bnd, bnd, 16))
    {
        if (!c) c = libre;
        if (!c) return;
        c->seq.fetch_add(1, std::memory_order_acq_rel);
        for (auto& v : c->ver) v.store(0, std::memory_order_relaxed);
        c->data = data; c->nv = nv; std::memcpy(c->bnd, bnd, 16); c->hayCaja = false; c->malo.store(0, std::memory_order_relaxed);
        c->uso.store(fot, std::memory_order_relaxed); c->geo.store(geo, std::memory_order_release);
        c->seq.fetch_add(1, std::memory_order_release);
    }
    if (c->malo.load(std::memory_order_relaxed)) return;
    uint32_t causa = 0;
    if (!V.rigido || !V.hayPos || (V.pos.fmt != 57 && V.pos.fmt != 32)) causa = CA_MUEVE;
    else
    {
        // el dibujo tiene que usar TODOS los vertices de la geometria, y estos caber en su esfera de modelo
        float bc[4]; for (int k = 0; k < 4; k++) { uint32_t v = __builtin_bswap32(bnd[k]); std::memcpy(&bc[k], &v, 4); }
        if (!nv || maxIdx < minIdx || maxIdx - minIdx + 1 != nv || !(bc[3] > 0)) { c->malo.store(CA_DATOS, std::memory_order_relaxed); return; }
        float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f}; const float tope = bc[3] * 1.01f + 0.5f; bool dentro = true;
        for (uint32_t i = minIdx; i <= maxIdx && dentro; i++)
        {
            float p[3]; CajaVertice(regs, V, i, p);
            float d2 = 0; for (int k = 0; k < 3; k++) { mn[k] = std::min(mn[k], p[k]); mx[k] = std::max(mx[k], p[k]); d2 += (p[k] - bc[k]) * (p[k] - bc[k]); }
            dentro = d2 <= tope * tope;
        }
        if (!dentro) { c->malo.store(CA_DATOS, std::memory_order_relaxed); return; }
        const float tol = 0.5f + 0.005f * bc[3];
        if (c->hayCaja) { for (int k = 0; k < 3; k++) if (std::fabs(mn[k] - c->mn[k]) > tol || std::fabs(mx[k] - c->mx[k]) > tol) { c->malo.store(CA_CAMBIA, std::memory_order_relaxed); return; } }
        else
        {
            c->seq.fetch_add(1, std::memory_order_acq_rel);
            std::memcpy(c->mn, mn, 12); std::memcpy(c->mx, mx, 12); c->hayCaja = true;
            c->seq.fetch_add(1, std::memory_order_release);
        }
        // c0..c3 tiene que ser VP de la camara * transformacion de la geometria
        const uint32_t hueco = regs[kRegCajHueco] & 255; if (!hueco) return;
        const CajVista& v = g_cajVista[(hueco - 1) & 63]; const float* k0 = (const float*)(regs + 0x4000);
        float R[9], T[3]; for (int i = 0; i < 9; i++) R[i] = CajaF(geo + 352 + 16 * (i % 3) + 4 * (i / 3)); for (int i = 0; i < 3; i++) T[i] = CajaF(geo + 400 + 4 * i);
        const float es = CajaF(geo + 412); float err = 0, mag = 0; bool mal = false;
        for (int fila : {0, 1, 3})
        {
            const float* m = v.m + 4 * fila; float q[4];
            for (int j = 0; j < 3; j++) q[j] = es * (m[0] * R[j] + m[1] * R[3 + j] + m[2] * R[6 + j]);
            q[3] = m[0] * T[0] + m[1] * T[1] + m[2] * T[2] + m[3];
            // giro y traslacion por separado: con una sola tolerancia la traslacion (miles) tapaba un giro equivocado (30GI)
            const float tg = 0.003f * std::fabs(es) * std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]) + 1e-4f, tt = 0.0005f * std::fabs(q[3]) + 1.0f;
            for (int j = 0; j < 4; j++) { const float d = std::fabs(q[j] - k0[4 * fila + j]); err = std::max(err, d); mag = std::max(mag, std::fabs(q[j])); mal |= !(d <= (j < 3 ? tg : tt)); }
        }
        if (mal)
        {
            causa = CA_MATRIZ;
            static int n = 0;
            if (g_cajAud && n++ < 12) std::fprintf(stderr, "[caja] matriz no casa: vs %08X geo %08X pasada %u, error %.2f de %.0f; modelo c %.1f %.1f %.1f r %.1f, caja %.1f..%.1f %.1f..%.1f %.1f..%.1f, mundo c %.1f %.1f %.1f r %.1f, T %.1f %.1f %.1f\n",
                V.hash, geo, clave & 0xFFFF, err, mag, bc[0], bc[1], bc[2], bc[3], mn[0], mx[0], mn[1], mx[1], mn[2], mx[2], CajaF(geo + 264), CajaF(geo + 268), CajaF(geo + 272), CajaF(geo + 276), T[0], T[1], T[2]);
        }
    }
    for (uint32_t i = 0; i < kCajVer; i++)
    {
        const uint32_t v = c->ver[i].load(std::memory_order_relaxed);
        if (v && (v & 0x0FFFFFFFu) != clave) continue;
        if (!v || (!(v >> 28) && causa)) c->ver[i].store(clave | causa << 28, std::memory_order_release);
        break;
    }
}
static void CajaAprende(const uint32_t* regs, const VsObj& V, uint32_t minIdx, uint32_t maxIdx)
{
    if (!g_cajLog) { CajaAprende1(regs, V, minIdx, maxIdx); return; }
    const auto a = std::chrono::steady_clock::now(); CajaAprende1(regs, V, minIdx, maxIdx);
    const uint64_t ns = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - a).count();
    g_cajAprN++; g_cajAprNs += ns; if (ns > g_cajAprMax.load()) g_cajAprMax = ns; g_cajAprV += maxIdx >= minIdx ? maxIdx - minIdx + 1 : 0;
}
