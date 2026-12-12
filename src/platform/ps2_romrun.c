// Restaura os dados do jogo que a ferramenta tools/romstrip.py removeu do ELF.
// O ELF publicado nao carrega graficos/mapas/textos. Duas tabelas:
//  - gRomMap:  trechos lidos no boot (tabelas, textos, codigo de dados), em ordem de offset da ROM;
//  - gRomLazy: blobs LZ77 (graficos, mapas de tiles) lidos so na primeira vez que o jogo os descomprime.
//    Os 4 bytes de cabecalho (tipo+tamanho) continuam no ELF, pois o jogo os le direto (GetDataSize).
// Todos vem da fe8.gba do usuario (ja validada por SHA-1).
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "ps2_log.h"
#include "ps2_romrun.h"

#define ROMMAP_MAX  4096
#define ROMLAZY_MAX 8192
struct RomRun { uint32_t dst, rom, len; };
// precisam ficar em .data (valor inicial nao zero) para existir no arquivo ELF; a ferramenta preenche run[] e n
struct { char magic[8]; uint32_t n; uint32_t pad; struct RomRun run[ROMMAP_MAX]; }
    gRomMap __attribute__((used, aligned(16))) = { { 'F', 'E', '8', 'R', 'M', 'A', 'P', '1' }, 0, 0, { { 1, 1, 1 } } };
struct { char magic[8]; uint32_t n; uint32_t pad; struct RomRun run[ROMLAZY_MAX]; }
    gRomLazy __attribute__((used, aligned(16))) = { { 'F', 'E', '8', 'L', 'A', 'Z', 'Y', '1' }, 0, 0, { { 1, 1, 1 } } };

void Fe8LoadProgress(const char *msg, int pct) __attribute__((weak));

static FILE *sRomF;                        // fica aberto: as cargas sob demanda leem dele
static uint8_t sLoaded[ROMLAZY_MAX];
uintptr_t gRomLazyLo = ~(uintptr_t)0, gRomLazyHi = 0;   // faixa de enderecos coberta (checagem rapida inline)
static uint32_t sLazyCount, sLazyBytes;

static int ReadAt(uint32_t rom, void *dst, uint32_t len)
{
    if (fseek(sRomF, (long)rom, SEEK_SET) != 0) return 0;
    return fread(dst, 1, len, sRomF) == len;
}

// le para dentro do ELF todos os trechos do boot; os que ficam proximos entre si (blobs sob demanda no meio)
// vem em janelas de ate 128 KB para nao fazer uma leitura por trecho (USB e lento por chamada)
static int RestoreEager(uint32_t n, uint32_t total)
{
    static uint8_t win[131072] __attribute__((aligned(64)));
    uint32_t winLo = 0, winHi = 0, bytes = 0;
    for (uint32_t i = 0; i < n; i++)
    {
        const struct RomRun *r = &gRomMap.run[i];
        if (r->len >= sizeof win)
        {
            if (!ReadAt(r->rom, (void *)(uintptr_t)r->dst, r->len)) { Ps2Log("romrun: leitura falhou run %u", i); return 0; }
            winLo = winHi = 0;
        }
        else
        {
            if (r->rom < winLo || r->rom + r->len > winHi)
            {
                // estende a leitura pelos trechos seguintes enquanto o buraco entre eles for pequeno (<= 8 KB, mais barato
                // ler do que fazer outra chamada ao USB) e couber na janela
                uint32_t end = r->rom + r->len, j = i + 1;
                while (j < n && gRomMap.run[j].rom <= end + 8192 && gRomMap.run[j].rom + gRomMap.run[j].len - r->rom <= sizeof win)
                { if (gRomMap.run[j].rom + gRomMap.run[j].len > end) end = gRomMap.run[j].rom + gRomMap.run[j].len; j++; }
                if (!ReadAt(r->rom, win, end - r->rom)) { Ps2Log("romrun: leitura falhou run %u", i); return 0; }
                winLo = r->rom; winHi = end;
            }
            memcpy((void *)(uintptr_t)r->dst, win + (r->rom - winLo), r->len);
        }
        { uint32_t nb = bytes + r->len; if (Fe8LoadProgress && total && (nb >> 18) != (bytes >> 18)) Fe8LoadProgress("CARREGANDO DADOS DO JOGO", 45 + (int)((uint64_t)nb * 40 / total)); bytes = nb; }
    }
    Ps2Log("romrun: %u trechos, %u bytes lidos no boot", n, bytes);
    return 1;
}

static int LoadLazy(uint32_t i)
{
    const struct RomRun *r = &gRomLazy.run[i];
    if (sLoaded[i]) return 1;
    // o cabecalho (4 bytes) ja esta no ELF
    if (!ReadAt(r->rom + 4, (void *)(uintptr_t)(r->dst + 4), r->len - 4)) { Ps2Log("romrun: falha ao carregar blob %08x", r->dst); return 0; }
    sLoaded[i] = 1; sLazyCount++; sLazyBytes += r->len - 4;
    return 1;
}

// Garante que o blob que contem `p` esta na RAM. Chamado por LZ77UnComp*, CpuSet, CpuFastSet e DMA.
void Ps2Rom_EnsureSlow(const void *p)
{
    uintptr_t a = (uintptr_t)p;
    uint32_t lo = 0, hi = gRomLazy.n;
    while (lo < hi)
    {
        uint32_t mid = (lo + hi) >> 1;
        const struct RomRun *r = &gRomLazy.run[mid];
        if (a < r->dst) hi = mid;
        else if (a >= r->dst + r->len) lo = mid + 1;
        else { if (!sLoaded[mid]) LoadLazy(mid); return; }
    }
}

int Ps2Rom_Restore(const char *path)
{
    uint32_t n = gRomMap.n;
    if (n == 0 && gRomLazy.n == 0) { Ps2Log("romrun: ELF completo, nada a restaurar"); return 1; }
    sRomF = fopen(path, "rb");
    if (!sRomF) { Ps2Log("romrun: nao abri %s", path); return 0; }
    uint32_t total = 0;
    for (uint32_t i = 0; i < n; i++) total += gRomMap.run[i].len;
    if (!RestoreEager(n, total)) return 0;
    uint32_t nl = gRomLazy.n;
    if (nl)
    {
        gRomLazyLo = gRomLazy.run[0].dst;
        gRomLazyHi = gRomLazy.run[nl - 1].dst + gRomLazy.run[nl - 1].len;
        Ps2Log("romrun: %u blobs sob demanda", nl);
    }
    return 1;
}

// depois do Ps2Save_Init: save/eager.flag (qualquer arquivo) forca carregar tudo no boot, como nas versoes antigas
// Carrega TODOS os blobs sob demanda no boot, em janelas grandes (poucas leituras USB em vez de milhares de leituras
// pequenas durante o jogo: cada leitura pequena no pendrive custa dezenas de ms e causava micro-travadas ao abrir
// tutoriais, caixas de texto e efeitos). save/lazy.flag volta ao carregamento sob demanda.
static int CmpRom(const void *x, const void *y)
{
    uint32_t a = gRomLazy.run[*(const uint32_t *)x].rom, b = gRomLazy.run[*(const uint32_t *)y].rom;
    return a < b ? -1 : a > b;
}
static void LoadAllLazyWindowed(void)
{
    static uint8_t win[131072] __attribute__((aligned(64)));
    static uint32_t idx[ROMLAZY_MAX];
    uint32_t n = gRomLazy.n;
    for (uint32_t i = 0; i < n; i++) idx[i] = i;
    qsort(idx, n, sizeof idx[0], CmpRom);
    uint32_t i = 0, ok = 0;
    while (i < n)
    {
        const struct RomRun *r = &gRomLazy.run[idx[i]];
        uint32_t lo = r->rom, end = r->rom + r->len, j = i + 1;
        while (j < n)
        {
            const struct RomRun *q = &gRomLazy.run[idx[j]];
            if (q->rom > end + 8192 || q->rom + q->len - lo > sizeof win) break;
            if (q->rom + q->len > end) end = q->rom + q->len;
            j++;
        }
        if (end - lo <= sizeof win && ReadAt(lo, win, end - lo))
        {
            for (uint32_t k = i; k < j; k++)
            {
                const struct RomRun *q = &gRomLazy.run[idx[k]];
                if (sLoaded[idx[k]]) continue;
                memcpy((void *)(uintptr_t)(q->dst + 4), win + (q->rom + 4 - lo), q->len - 4);   // cabecalho ja esta no ELF
                sLoaded[idx[k]] = 1; sLazyCount++; sLazyBytes += q->len - 4; ok++;
            }
        }
        else for (uint32_t k = i; k < j; k++) { if (LoadLazy(idx[k])) ok++; }
        i = j;
    }
    Ps2Log("romrun: %u/%u blobs carregados no boot (%u bytes)", ok, n, sLazyBytes);
}

void Ps2Rom_PostInit(void)
{
    extern const char *Ps2SaveDir(void);
    const char *sd = Ps2SaveDir();
    if (!sd || !gRomLazy.n || !sRomF) return;
    char fl[200]; snprintf(fl, sizeof fl, "%s/eager.flag", sd);
    snprintf(fl, sizeof fl, "%s/lazy.flag", sd);
    FILE *ff = fopen(fl, "rb");
    if (ff) { fclose(ff); return; }          // lazy.flag: mantem o carregamento sob demanda
    LoadAllLazyWindowed();
}

void Ps2Rom_LazyStats(unsigned *count, unsigned *bytes) { *count = sLazyCount; *bytes = sLazyBytes; }
