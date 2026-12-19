// Salvamento: a SRAM do jogo (gGbaSram) vive em <pasta da ROM>/save/fe8.sav (pendrive via drivers USB, ou host:).
// Carrega ao iniciar; grava quando a SRAM mudou e ficou estavel por ~0,5 s. So usa a pasta "save".
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <stdio.h>
#include <tamtypes.h>
#include <kernel.h>
#include <semaphore.h>
#include "ps2_common.h"
#include "ps2_log.h"
#include "ps2_save.h"

extern unsigned char gGbaSram[0x10000];
#define SAVE_SIZE 0x10000

static unsigned char sShadow[SAVE_SIZE];
static char sDir[160], sFile[176];
static int sDirty, sQuiet, sOn;
const char *Ps2SaveDir(void) { return sOn ? sDir : 0; }

void Ps2Save_Init(const char *romPath)
{
    char base[128];
    sOn = 0;
    if (!ps2_dir_of(romPath, base, sizeof base) || ps2_is_cdrom(base)) { Ps2Log("save: midia somente leitura, sem salvamento"); return; }
    snprintf(sDir, sizeof sDir, "%ssave", base);
    snprintf(sFile, sizeof sFile, "%s/fe8.sav", sDir);
    sOn = 1;
    FILE *f = fopen(sFile, "rb");
    if (!f) { char tp[184]; snprintf(tp, sizeof tp, "%s/fe8.tmp", sDir); f = fopen(tp, "rb"); }   /* queda no meio da troca */
    if (f) {
        static unsigned char tmp[SAVE_SIZE];
        size_t n = fread(tmp, 1, SAVE_SIZE, f);
        fclose(f);
        if (n >= 0x8000) { memcpy(gGbaSram, tmp, n); Ps2Log("save: carregado %s (%u bytes)", sFile, (unsigned)n); }
        else Ps2Log("save: %s pequeno demais (%u bytes), ignorado", sFile, (unsigned)n);
    } else Ps2Log("save: %s nao existe (novo)", sFile);
    memcpy(sShadow, gGbaSram, SAVE_SIZE);
}

/* Gravacao assincrona: a thread principal so copia os 64 KB (microssegundos) e acorda a thread de gravacao
   (prioridade baixa); o I/O bloqueante do cartao/USB nunca trava o jogo. Grava em .tmp e renomeia para que um
   desligamento no meio da escrita nao corrompa o save anterior. */
static unsigned char sOut[SAVE_SIZE];
static volatile int sBusy, sLastOk = 1;
static int sSema = -1;
static char sTmp[184];
static unsigned char sWStack[16 * 1024] __attribute__((aligned(16)));
extern void *_gp;

static int WriteAll(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    size_t n = fwrite(sOut, 1, SAVE_SIZE, f);
    fclose(f);
    return n == SAVE_SIZE;
}

static void SaveThread(void *arg)
{
    (void)arg;
    for (;;) {
        WaitSema(sSema);
        int ok = 0;
        mkdir(sDir, 0777);
        if (WriteAll(sTmp)) {
            if (rename(sTmp, sFile) == 0) ok = 1;
            else {
                remove(sFile);                  /* midia que nao sobrescreve no rename */
                if (rename(sTmp, sFile) == 0) ok = 1;
                else { ok = WriteAll(sFile); remove(sTmp); }   /* sem rename: grava direto */
            }
        } else ok = WriteAll(sFile);
        Ps2Log("save: gravado %s (%s)", sFile, ok ? "ok" : "FALHOU");
        sLastOk = ok;
        sBusy = 0;
    }
}

static int Flush(void)   /* assincrono: devolve 1 se a gravacao foi entregue a thread */
{
    if (sBusy) return 0;
    if (sSema < 0) {
        ee_sema_t sm = {0}; sm.init_count = 0; sm.max_count = 1;
        sSema = CreateSema(&sm);
        snprintf(sTmp, sizeof sTmp, "%s/fe8.tmp", sDir);
        ee_thread_t t = {0};
        t.func = SaveThread; t.stack = sWStack; t.stack_size = sizeof sWStack;
        t.gp_reg = &_gp; t.initial_priority = 8;
        int id = CreateThread(&t);
        if (id < 0 || sSema < 0) { sSema = -1; Ps2Log("save: sem thread, gravacao sincrona"); memcpy(sOut, gGbaSram, SAVE_SIZE); mkdir(sDir, 0777); return WriteAll(sFile); }
        StartThread(id, NULL);
    }
    memcpy(sOut, gGbaSram, SAVE_SIZE);
    sBusy = 1;
    SignalSema(sSema);
    return 1;
}

/* 0 = grava assim que ficar estavel (padrao, assincrono); 1 = adia enquanto o mapa de batalha esta ativo */
#define SAVE_DEFER_IN_MAP 0

extern const char gProc_BMapMain[], ProcScr_SaveMenu[];
extern void *Proc_Find(const void *);
static int sForce, sGap;

void Ps2Save_Tick(void)
{
    static int div;
#ifdef SAVE_TEST
    { static int t; if (++t == 600) gGbaSram[0x7000] ^= 1; }
#endif
    if (!sOn || (++div & 7)) return;
    if (sGap > 0) sGap--;
    if (memcmp(sShadow, gGbaSram, SAVE_SIZE)) { sDirty = 1; sQuiet = 0; memcpy(sShadow, gGbaSram, SAVE_SIZE); return; }
    if (sDirty && Proc_Find(ProcScr_SaveMenu)) sForce = 1;
    if (sDirty && ++sQuiet >= 4) {
#if SAVE_DEFER_IN_MAP
        if (!sForce && Proc_Find(gProc_BMapMain)) { sQuiet = 4; return; }
#endif
        if (sGap > 0 && !sForce) { sQuiet = 4; return; }   /* no minimo ~4 s entre gravacoes */
        if (Flush()) { sDirty = 0; sForce = 0; sGap = 30; }
        else sQuiet = 4;                                   /* thread ocupada: tenta no proximo tick */
    }
}

int Ps2Cfg_Read(const char *name, void *buf, int max)
{
    char p[200];
    if (!sOn) return 0;
    snprintf(p, sizeof p, "%s/%s", sDir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    int n = (int)fread(buf, 1, max, f);
    fclose(f);
    return n;
}

void Ps2Cfg_Write(const char *name, const void *buf, int n)
{
    char p[200];
    if (!sOn) return;
    mkdir(sDir, 0777);
    snprintf(p, sizeof p, "%s/%s", sDir, name);
    FILE *f = fopen(p, "wb");
    if (!f) { Ps2Log("cfg: nao gravou %s", p); return; }
    fwrite(buf, 1, n, f);
    fclose(f);
}
