#pragma once
#include <stdint.h>
int Ps2Rom_Restore(const char *path);   // copia da ROM os trechos removidos do ELF; 1 = ok (ou nada a fazer)
void Ps2Rom_PostInit(void);             // depois do Ps2Save_Init: honra save/eager.flag
void Ps2Rom_LazyStats(unsigned *count, unsigned *bytes);
// carga sob demanda dos blobs LZ77: chamar antes de ler dados do jogo que possam estar fora da RAM
extern uintptr_t gRomLazyLo, gRomLazyHi;
void Ps2Rom_EnsureSlow(const void *p);
static inline void Ps2Rom_Ensure(const void *p) { uintptr_t a = (uintptr_t)p; if (a - gRomLazyLo < gRomLazyHi - gRomLazyLo) Ps2Rom_EnsureSlow(p); }
