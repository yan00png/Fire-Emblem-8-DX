extern struct Font *gActiveFont;
/* PTBR_FIT2: PT-BR que passa da largura do Text.
 * 1) mensagem com varias linhas: refaz as quebras NO PROPRIO BUFFER (so troca ' ' <-> 0x01, tamanho igual) ate cada linha caber;
 * 2) se nao couber (palavra larga / mais linhas que o original): usa a mensagem original em ingles;
 * 3) o ID vai para save/ptbr_overflow.txt. */
static int PtW(const char *s, int n)
{
    int w = 0;
    while (n-- > 0)
    {
        struct Glyph *g = gActiveFont->glyphs[(u8)*s++];
        if (g == NULL) g = gActiveFont->glyphs['?'];
        w += g->width;
    }
    return w;
}
/* largura da linha mais larga e numero de linhas (0x01 = quebra; controles <0x20 nao tem largura; 0x80 leva 1 byte) */
static int PtMeasure(const char *s, int *lines)
{
    int w = 0, mx = 0, l = 1;
    while (*s)
    {
        u8 c = (u8)*s;
        if (c == 1) { if (w > mx) mx = w; w = 0; l++; s++; continue; }
        if (c == 0x80) { s += (s[1] ? 2 : 1); continue; }
        if (c < 0x20) { s++; continue; }
        w += PtW(s, 1); s++;
    }
    if (w > mx) mx = w;
    *lines = l;
    return mx;
}
static int PtReflow(char *b, int limit)
{
    char *p;
    int w = 0, last = -1, wAtLast = 0, i = 0, ok = 1;
    for (p = b; *p; p++)                                       // quebra "mole" (0x01 sem controle antes) vira espaco
        if (*p == 1 && p > b && (u8)p[-1] >= 0x20 && p[-1] != ' ') *p = ' ';
        else if (*p == 1 && p > b && p[-1] == ' ') *p = ' ';
    for (p = b; *p; p++, i++)
    {
        u8 c = (u8)*p;
        if (c == 1 || (c < 0x20)) { w = 0; last = -1; continue; }   // quebra "dura"/pagina: recomeca
        if (c == 0x80) { if (p[1]) { p++; i++; } continue; }
        if (c == ' ') { last = i; wAtLast = w; }
        w += PtW(p, 1);
        if (w > limit)
        {
            if (last >= 0) { b[last] = 1; w -= wAtLast + PtW(" ", 1); last = -1; }
            else ok = 0;
        }
    }
    return ok;
}
const char *PortLangFit(struct Text *text, const char *str, int *over)
{
    static char en[0x1000];
    int idx = -1, i, limit, lines, enLines;
    const u8 *pt;
    *over = 0;
    if (gPortLang != 1 || text == NULL || str == NULL) return str;
    if (str == sMsgString.buffer1) idx = sActiveMsg;
    else for (i = 0; i < 8; i++) if (sPtRecent[i].p == str) idx = sPtRecent[i].idx;
    if (idx < 0 || (pt = PortLangGet(idx)) == NULL) return str;
    if (strcmp(str, (const char *)pt) != 0) return str;      // ja modificado (nomes etc. ou ja refeito): nao mexe
    limit = text->tile_width * 8;
    if (text->x + PtMeasure(str, &lines) <= limit) return str;
    for (i = 0; i < sOvfN; i++) if (sOvfIds[i] == idx) break;
    if (i == sOvfN && sOvfN < 400)
    {
        static char log[400 * 24]; int n = 0, k;
        sOvfIds[sOvfN++] = idx;
        for (k = 0; k < sOvfN; k++) n += sprintf(log + n, "%d\n", sOvfIds[k]);
        Ps2Cfg_Write("ptbr_overflow.txt", log, n);
    }
    CallARM_DecompText(gMsgTable[idx], en);
    SetMsgTerminator(en);
    PtMeasure(en, &enLines);
    if (lines > 1 && text->x == 0)
    {
        char *b = (char *)str;                                  // buffer proprio (GetStringFromIndex*): reescreve no lugar
        int maxLines = lines > enLines ? lines : enLines, nl;
        if (PtReflow(b, limit) && PtMeasure(b, &nl) <= limit && nl <= maxLines + 1) return str;
        CopyString(b, (const char *)pt);                         // nao coube: restaura e cai no ingles
    }
    if (text->x + PtMeasure(en, &lines) <= limit)
    {
        if (str == sMsgString.buffer1 || 1) { CopyString((char *)str, en); SetMsgTerminator((char *)str); return str; }   // troca a mensagem inteira (as proximas linhas vem do mesmo buffer)
    }
    return str;
}
