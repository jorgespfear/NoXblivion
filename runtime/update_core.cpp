// Actualizacion por la red local: nucleo (ver update_core.h). Sin objetos globales con constructor: se usa antes de main().
#include "update_core.h"
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

// ---- SHA-256 (FIPS 180-4) ----
static uint32_t Rr(uint32_t x, int n) { return x >> n | x << (32 - n); }
static void Block(uint32_t* h, const uint8_t* p)
{
    static const uint32_t k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) w[i] = w[i - 16] + (Rr(w[i - 15], 7) ^ Rr(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (Rr(w[i - 2], 17) ^ Rr(w[i - 2], 19) ^ w[i - 2] >> 10);
    uint32_t v[8]; std::memcpy(v, h, 32);
    for (int i = 0; i < 64; i++)
    {
        const uint32_t t1 = v[7] + (Rr(v[4], 6) ^ Rr(v[4], 11) ^ Rr(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
        const uint32_t t2 = (Rr(v[0], 2) ^ Rr(v[0], 13) ^ Rr(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        std::memmove(v + 1, v, 28); v[4] += t1; v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += v[i];
}
void Sha256::Init()
{
    static const uint32_t i0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::memcpy(h, i0, 32); n = 0;
}
void Sha256::Add(const void* p, size_t len)
{
    const uint8_t* s = (const uint8_t*)p; size_t o = n & 63; n += len;
    if (o) { const size_t c = len < 64 - o ? len : 64 - o; std::memcpy(b + o, s, c); s += c; len -= c; if (o + c < 64) return; Block(h, b); }
    for (; len >= 64; s += 64, len -= 64) Block(h, s);
    std::memcpy(b, s, len);
}
void Sha256::End(uint8_t out[32])
{
    const uint64_t bits = n * 8; const uint8_t one = 0x80, zero = 0; uint8_t l[8];
    Add(&one, 1); while ((n & 63) != 56) Add(&zero, 1);
    for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
    Add(l, 8);
    for (int i = 0; i < 32; i++) out[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i & 3)));
}
static void Hex(const uint8_t* p, int n, char* o) { for (int i = 0; i < n; i++) std::snprintf(o + 2 * i, 3, "%02x", p[i]); }
void HmacSha256(const char* key, const char* msg, char hex[65])
{
    uint8_t k[64] = {0}, d[32], x[64]; Sha256 s; const size_t kl = std::strlen(key);
    if (kl > 64) { s.Init(); s.Add(key, kl); s.End(k); } else std::memcpy(k, key, kl);
    for (int i = 0; i < 64; i++) x[i] = k[i] ^ 0x36;
    s.Init(); s.Add(x, 64); s.Add(msg, std::strlen(msg)); s.End(d);
    for (int i = 0; i < 64; i++) x[i] = k[i] ^ 0x5c;
    s.Init(); s.Add(x, 64); s.Add(d, 32); s.End(d); Hex(d, 32, hex);
}
static bool SameHex(const char* a, const char* b)
{
    if (std::strlen(a) != 64 || std::strlen(b) != 64) return false;
    int d = 0; for (int i = 0; i < 64; i++) d |= a[i] ^ b[i];
    return d == 0;
}

// ---- versiones, latest.txt, codigo ----
bool UpdVersionOk(const char* v) { const size_t n = std::strlen(v); return n > 0 && n < 16 && std::strspn(v, "0123456789.") == n && v[0] != '.'; }
bool UpdNewer(const char* a, const char* b)
{
    for (int i = 0; i < 4; i++)
    {
        char* e; const long x = std::strtol(a, &e, 10); a = *e == '.' ? e + 1 : ""; const long y = std::strtol(b, &e, 10); b = *e == '.' ? e + 1 : "";
        if (x != y) return x > y;
    }
    return false;
}
bool UpdParse(const char* t, UpdInfo& o)
{
    std::memset(&o, 0, sizeof o);
    while (*t)
    {
        const size_t n = std::strcspn(t, "\r\n");
        auto get = [&](const char* k, char* d, size_t cap)
        {
            const size_t kl = std::strlen(k); if (*d || n <= kl || std::strncmp(t, k, kl)) return;
            size_t c = n - kl < cap - 1 ? n - kl : cap - 1;
            while (c && c < n - kl && (t[kl + c] & 0xC0) == 0x80) c--;   // sin partir una letra con tilde
            for (size_t i = 0; i < c; i++) d[i] = (uint8_t)t[kl + i] < 32 ? ' ' : t[kl + i];
            d[c] = 0;
        };
        get("version=", o.ver, sizeof o.ver); get("es=", o.txt[0], sizeof o.txt[0]); get("en=", o.txt[1], sizeof o.txt[1]);
        t += n; t += std::strspn(t, "\r\n");
    }
    return UpdVersionOk(o.ver);
}
static const char kAbc[] = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
void UpdMakeCode(const uint8_t r[8], char c[9]) { for (int i = 0; i < 8; i++) c[i] = kAbc[r[i] % (sizeof kAbc - 1)]; c[8] = 0; }
bool UpdCodeOk(const char* c) { return std::strlen(c) == 8 && std::strspn(c, kAbc) == 8; }

// ---- servidor de la consola ----
int UpdListen(int port)
{
    const int s = socket(AF_INET, SOCK_STREAM, 0); if (s < 0) return -1;
    int one = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a; std::memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (sockaddr*)&a, sizeof a) || listen(s, 1)) { close(s); return -1; }
    return s;
}
namespace
{
struct Con { int fd; const std::atomic<bool>* stop; };
bool Ready(const Con& c, int ms)   // hay algo que leer (o se ha cerrado); en pasos cortos para poder cancelar
{
    for (; ms > 0 && !c.stop->load(); ms -= 200)
    {
        pollfd p = {c.fd, POLLIN, 0}; const int r = poll(&p, 1, 200);
        if (r > 0) return true;
        if (r < 0 && errno != EINTR) return false;
    }
    return false;
}
bool Line(const Con& c, char* o, int cap, int ms)
{
    int n = 0;
    while (Ready(c, ms))
    {
        char ch; if (recv(c.fd, &ch, 1, 0) != 1) return false;
        if (ch == '\n') { o[n] = 0; return true; }
        if (n + 1 >= cap) return false;
        o[n++] = ch;
    }
    return false;
}
bool Put(const Con& c, const char* s)
{
    size_t n = std::strlen(s);
#ifdef MSG_NOSIGNAL
    const int fl = MSG_NOSIGNAL;
#else
    const int fl = 0;
#endif
    while (n) { const ssize_t k = send(c.fd, s, n, fl); if (k <= 0) return false; s += k; n -= (size_t)k; }
    return true;
}
// Recibe el fichero en <dest>.parte, lo comprueba y solo entonces cambia el bueno (que queda como <dest>.anterior).
int Receive(const Con& c, uint64_t size, const char* sha, const char* dest, UpdStatus& st)
{
    char tmp[300], old[300]; std::snprintf(tmp, sizeof tmp, "%s.parte", dest); std::snprintf(old, sizeof old, "%s.anterior", dest);
    constexpr size_t kBuf = 256 * 1024; uint8_t* buf = (uint8_t*)std::malloc(kBuf); if (!buf) return UP_E_SD;
    std::remove(tmp);
    FILE* f = std::fopen(tmp, "wb"); if (!f) { std::free(buf); return UP_E_SD; }
    std::setvbuf(f, nullptr, _IONBF, 0);
    Sha256 s; s.Init(); uint64_t got = 0; int res = UP_LISTO; char magic[4] = {0};
    while (got < size && res == UP_LISTO)
    {
        size_t n = 0; const size_t want = size - got < kBuf ? (size_t)(size - got) : kBuf;
        while (n < want)
        {
            if (!Ready(c, 30000)) { res = UP_E_CORTE; break; }
            const ssize_t k = recv(c.fd, buf + n, want - n, 0); if (k <= 0) { res = UP_E_CORTE; break; }
            n += (size_t)k;
        }
        if (res != UP_LISTO) break;
        if (!got && n >= 20) std::memcpy(magic, buf + 16, 4);
        s.Add(buf, n); if (std::fwrite(buf, 1, n, f) != n) res = UP_E_SD;
        got += n; st.pct = (int)(got * 100 / size);
    }
    std::free(buf);
    if (std::fclose(f) && res == UP_LISTO) res = UP_E_SD;
    if (res == UP_LISTO)
    {
        uint8_t d[32]; char hex[65]; s.End(d); Hex(d, 32, hex);
        if (!SameHex(hex, sha) || std::memcmp(magic, "NRO0", 4)) res = UP_E_DATOS;
    }
    if (res == UP_LISTO)
    {
        std::remove(old); const bool had = std::rename(dest, old) == 0;
        if (std::rename(tmp, dest)) { if (had) std::rename(old, dest); res = UP_E_SD; }
    }
    if (res != UP_LISTO) std::remove(tmp);
    return res;
}
// Devuelve el estado que debe quedar en pantalla
int Client(const Con& c, const char* code, const char* dest, const char* ver, void (*rnd)(void*, size_t), UpdStatus& st)
{
    uint8_t r[16]; char nc[33], l[320], m[400], h[65], np[40], got[80]; rnd(r, sizeof r); Hex(r, 16, nc);
    std::snprintf(m, sizeof m, "NOXU1 %s %s\n", nc, ver);
    if (!Put(c, m) || !Line(c, l, sizeof l, 10000)) return UP_ESPERA;
    if (std::sscanf(l, "AUTH %39s %79s", np, got) != 2) return UP_ESPERA;
    std::snprintf(m, sizeof m, "pc%s%s", nc, np); HmacSha256(code, m, h);
    if (!SameHex(h, got))
    {
        Put(c, "NO\n"); for (int i = 0; i < 10 && !c.stop->load(); i++) usleep(100000);   // freno a quien pruebe codigos
        return UP_E_CODIGO;
    }
    std::snprintf(m, sizeof m, "consola%s%s", nc, np); HmacSha256(code, m, h); std::snprintf(m, sizeof m, "OK %s\n", h);
    if (!Put(c, m)) return UP_E_CORTE;
    st.pct = -1; st.state = UP_CONECTADO;
    while (Line(c, l, sizeof l, 60000))
    {
        int p; char id[24], v[16], sha[80]; unsigned long long size;
        if (std::sscanf(l, "MSG %d %23s", &p, id) == 2)
        {
            if (!std::strcmp(id, "UPTODATE")) return UP_ALDIA;
            if (!std::strcmp(id, "ERROR")) return UP_E_PC;
            st.pct = p < 0 ? -1 : p > 100 ? 100 : p;
            st.state = !std::strcmp(id, "DOWNLOAD") ? UP_DESCARGA : UP_GENERA;
            continue;
        }
        if (std::sscanf(l, "FILE %llu %15s %79s %79s", &size, v, sha, got) != 4) return UP_E_DATOS;
        std::snprintf(m, sizeof m, "file%s%llu%s%s", nc, size, v, sha); HmacSha256(code, m, h);
        if (!SameHex(h, got) || !UpdVersionOk(v) || size < (1u << 20) || size > (256u << 20)) { Put(c, "FAIL header\n"); return UP_E_DATOS; }
        st.pct = 0; std::strcpy(st.ver, v); st.state = UP_RECIBE;
        const int e = Receive(c, size, sha, dest, st);
        Put(c, e == UP_LISTO ? "DONE\n" : e == UP_E_SD ? "FAIL sdcard\n" : e == UP_E_DATOS ? "FAIL checksum\n" : "FAIL network\n");
        return e;
    }
    return UP_E_CORTE;
}
}  // namespace
void UpdServe(int lfd, const char* code, const char* dest, const char* localVer, void (*rnd)(void*, size_t), UpdStatus& st, const std::atomic<bool>& stop)
{
    while (!stop.load())
    {
        pollfd p = {lfd, POLLIN, 0}; const int r = poll(&p, 1, 200);
        if (r < 0 && errno != EINTR) { st.state = UP_SINRED; return; }
        if (r <= 0) continue;
        const int fd = accept(lfd, nullptr, nullptr); if (fd < 0) continue;
        const Con c = {fd, &stop}; const int e = Client(c, code, dest, localVer, rnd, st);
        shutdown(fd, SHUT_WR); close(fd);
        st.pct = -1; st.state = e;
        if (e == UP_LISTO) return;
    }
}
