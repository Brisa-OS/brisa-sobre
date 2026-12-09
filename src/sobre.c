/*
 * sobre 1.0: "Sobre o tablet" — informações do hardware ao vivo (estilo CPU-Z), para toque.
 * Seis cartões, atualizados a cada segundo: Processador, Memória, Bateria, Wi-Fi, Gráficos/Tela,
 * Sistema/Armazenamento. Tudo lido de /proc e /sys (procura bateria, temperatura e GPU pelo tipo,
 * sem caminhos fixos). Leve: só lê arquivos pequenos; nada roda em segundo plano.
 */
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <cairo/cairo-xlib.h>
#include <math.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <sys/select.h>
#include "estacao.h"

static Display *d; static Window win; static int W = 800, H = 451, scr;
static cairo_surface_t *sup; static cairo_t *cr;

static int le(const char *arq, char *o, size_t n) {
    FILE *f = fopen(arq, "r"); if (!f) { o[0] = 0; return 0; }
    size_t r = fread(o, 1, n - 1, f); fclose(f); o[r] = 0;
    while (r && (o[r - 1] == '\n' || o[r - 1] == ' ')) o[--r] = 0;
    return r > 0;
}
static long le_num(const char *arq, long padrao) { char b[64]; return le(arq, b, sizeof b) ? atol(b) : padrao; }
static long meminfo(const char *k) {
    FILE *f = fopen("/proc/meminfo", "r"); char l[128]; long v = -1; size_t n = strlen(k);
    if (!f) return -1;
    while (fgets(l, sizeof l, f)) if (!strncmp(l, k, n) && l[n] == ':') { v = atol(l + n + 1); break; }
    fclose(f); return v;
}
/* ---- coleta ---- */
typedef struct { char rot[8][24], val[8][96]; int n; double barra; const char *cor_barra; } Cartao;
static Cartao C[6];
static void lin(Cartao *c, const char *r, const char *fmt, ...) {
    if (c->n >= 8) return;
    snprintf(c->rot[c->n], sizeof c->rot[0], "%s", r);
    va_list a; va_start(a, fmt); vsnprintf(c->val[c->n], sizeof c->val[0], fmt, a); va_end(a); c->n++;
}
static unsigned long long cpu_tot0, cpu_ocio0;
static double carga_cpu(void) {
    FILE *f = fopen("/proc/stat", "r"); unsigned long long u, n, s, i, w, q, sq, st = 0;
    if (!f) return 0;
    int k = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &u, &n, &s, &i, &w, &q, &sq, &st); fclose(f);
    if (k < 7) return 0;
    unsigned long long tot = u + n + s + i + w + q + sq + st, ocio = i + w;
    double r = tot > cpu_tot0 ? 1.0 - (double)(ocio - cpu_ocio0) / (tot - cpu_tot0) : 0;
    cpu_tot0 = tot; cpu_ocio0 = ocio; return r < 0 ? 0 : r > 1 ? 1 : r;
}
/* primeira temperatura disponível (thermal_zone ou hwmon), em °C; -999 se não houver */
static double temperatura(char *fonte, size_t n) {
    char p[160], b[64]; DIR *dd;
    if ((dd = opendir("/sys/class/thermal"))) {
        struct dirent *e;
        while ((e = readdir(dd))) if (!strncmp(e->d_name, "thermal_zone", 12)) {
            snprintf(p, sizeof p, "/sys/class/thermal/%s/temp", e->d_name); long t = le_num(p, -999999);
            if (t > -999999) { snprintf(p, sizeof p, "/sys/class/thermal/%s/type", e->d_name); le(p, fonte, n); closedir(dd); return t / 1000.0; }
        }
        closedir(dd);
    }
    if ((dd = opendir("/sys/class/hwmon"))) {
        struct dirent *e;
        while ((e = readdir(dd))) if (e->d_name[0] != '.') {
            snprintf(p, sizeof p, "/sys/class/hwmon/%s/temp1_input", e->d_name); long t = le_num(p, -999999);
            if (t > -999999) { snprintf(p, sizeof p, "/sys/class/hwmon/%s/name", e->d_name); le(p, b, sizeof b); snprintf(fonte, n, "%s", b); closedir(dd); return t / 1000.0; }
        }
        closedir(dd);
    }
    return -999;
}
static void coleta(void) {
    char b[256], p[200];
    memset(C, 0, sizeof C);
    /* Processador */
    Cartao *c = &C[0]; double cg = carga_cpu();
    char modelo[96] = "ARM Cortex-A8";
    FILE *f = fopen("/proc/cpuinfo", "r"); char l[200];
    if (f) { while (fgets(l, sizeof l, f)) if (!strncmp(l, "Hardware", 8)) { char *v = strchr(l, ':'); if (v) { v += 2; v[strcspn(v, "\n")] = 0; snprintf(modelo, sizeof modelo, "Cortex-A8 · %s", v); } } fclose(f); }
    lin(c, "Modelo", "Allwinner A13 (%s)", modelo);
    long cur = le_num("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", 0), mn = le_num("/sys/devices/system/cpu/cpu0/cpufreq/scaling_min_freq", 0),
         mx = le_num("/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq", 0);
    le("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", b, sizeof b);
    if (cur) lin(c, "Frequência", "%ld MHz  (%ld–%ld, %s)", cur / 1000, mn / 1000, mx / 1000, b);
    lin(c, "Uso", "%.0f %%", cg * 100); c->barra = cg; c->cor_barra = cg > 0.85 ? T.perigo : T.destaque;
    char fonte[64] = ""; double t = temperatura(fonte, sizeof fonte);
    if (t > -999) lin(c, "Temperatura", "%.1f °C  (%s)", t, fonte);
    double la[3] = {0}; f = fopen("/proc/loadavg", "r"); if (f) { if (fscanf(f, "%lf %lf %lf", &la[0], &la[1], &la[2]) != 3) la[0] = 0; fclose(f); }
    lin(c, "Carga média", "%.2f  %.2f  %.2f", la[0], la[1], la[2]);
    /* Memória */
    c = &C[1];
    long mt = meminfo("MemTotal"), ma = meminfo("MemAvailable"), st = meminfo("SwapTotal"), sf = meminfo("SwapFree"), ct = meminfo("CmaTotal"), cf = meminfo("CmaFree");
    if (mt > 0) { lin(c, "RAM", "%ld MB usados de %ld MB", (mt - ma) / 1024, mt / 1024); c->barra = (double)(mt - ma) / mt; c->cor_barra = c->barra > 0.85 ? T.perigo : T.destaque; }
    lin(c, "Livre", "%ld MB", ma / 1024);
    if (st > 0) lin(c, "Swap (SD)", "%ld MB usados de %ld MB", (st - sf) / 1024, st / 1024); else lin(c, "Swap", "desligado");
    if (ct > 0) lin(c, "CMA (vídeo)", "%ld MB livres de %ld MB", cf / 1024, ct / 1024);
    lin(c, "DRAM", "DDR3 384 MHz (512 MB)");
    /* Bateria / energia */
    c = &C[2]; DIR *dd = opendir("/sys/class/power_supply"); int achou = 0; char rede[80] = "";
    if (dd) {
        struct dirent *e;
        while ((e = readdir(dd))) if (e->d_name[0] != '.') {
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/type", e->d_name); le(p, b, sizeof b);
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/online", e->d_name);
            if ((!strcmp(b, "Mains") || !strcmp(b, "USB")) && le_num(p, 0) == 1) snprintf(rede, sizeof rede, "%s", !strcmp(b, "USB") ? "USB" : "carregador");
            if (strcmp(b, "Battery") || achou) continue;
            achou = 1;
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/capacity", e->d_name); long cap = le_num(p, -1);
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/status", e->d_name); char stt[40]; le(p, stt, sizeof stt);
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/voltage_now", e->d_name); long v = le_num(p, -1);
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/current_now", e->d_name); long a = le_num(p, -1);
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/health", e->d_name); char hl[40]; le(p, hl, sizeof hl);
            const char *pt = !strcmp(stt, "Charging") ? "carregando" : !strcmp(stt, "Discharging") ? "descarregando" : !strcmp(stt, "Full") ? "cheia" : stt;
            if (cap >= 0) { lin(c, "Carga", "%ld %%  (%s)", cap, pt); c->barra = cap / 100.0; c->cor_barra = cap < 20 ? T.perigo : T.ok; }
            if (v > 0) lin(c, "Tensão", "%.2f V", v / 1e6);
            if (a >= 0) lin(c, "Corrente", "%ld mA", a / 1000);
            if (hl[0]) lin(c, "Saúde", "%s", !strcmp(hl, "Good") ? "boa" : hl);
        }
        closedir(dd);
    }
    if (!achou) lin(c, "Bateria", "não encontrada");
    lin(c, "Alimentação", "%s", rede[0] ? rede : "bateria");
    /* Wi-Fi */
    c = &C[3]; char ssid[64] = "", mac[32] = "", ip[40] = "";
    le("/sys/class/net/wlan0/address", mac, sizeof mac);
    /* SSID, sinal, velocidade e IP publicados pelo vigia-wifi em /tmp/wifi-estado (07/12: antes, "iw dev wlan0
       link" e getifaddrs aqui — com o módulo travado ficavam presos no kernel e o Sobre não abria) */
    int nivel = 0, vel = 0; double qual = -1; char wt[24];
    est_wifi("ssid", ssid, sizeof ssid); est_wifi("ip", ip, sizeof ip);
    if (est_wifi("sinal", wt, sizeof wt)) { nivel = atoi(wt); qual = (nivel + 90) / 60.0; if (qual < 0) qual = 0; }
    if (est_wifi("vel", wt, sizeof wt)) vel = atoi(wt);
    if (!est_wifi_livre()) snprintf(ssid, sizeof ssid, "reiniciando o módulo...");
    lin(c, "Rede", "%s", ssid[0] ? ssid : "desconectado");
    if (qual >= 0 && nivel) { lin(c, "Sinal", vel ? "%d dBm  ·  %d Mbit/s" : "%d dBm", nivel, vel); c->barra = qual > 1 ? 1 : qual; c->cor_barra = qual < 0.35 ? T.perigo : T.ok; }
    lin(c, "IP", "%s", ip[0] ? ip : "—");
    lin(c, "MAC", "%s", mac);
    lin(c, "Potência", "%s", "10 dBm (economia)");
    /* Gráficos / tela */
    c = &C[4];
    lin(c, "GPU", "Mali-400 MP1 (%s)", access("/sys/module/lima", F_OK) == 0 ? "lima, ativa" : "sem driver");
    if ((dd = opendir("/sys/class/devfreq"))) {
        struct dirent *e;
        while ((e = readdir(dd))) if (e->d_name[0] != '.') { snprintf(p, sizeof p, "/sys/class/devfreq/%s/cur_freq", e->d_name); long fq = le_num(p, 0); if (fq) { lin(c, "Freq. GPU", "%ld MHz", fq / 1000000); break; } }
        closedir(dd);
    }
    lin(c, "VPU", "%s", access("/dev/video0", F_OK) == 0 ? "cedrus (H.264, VP8, MPEG-2)" : "ausente");
    lin(c, "Tela", "%d×%d, %d bits, toque GSL1680", DisplayWidth(d, scr), DisplayHeight(d, scr), DefaultDepth(d, scr));
    long br = le_num("/sys/class/backlight/backlight/brightness", -1), bm = le_num("/sys/class/backlight/backlight/max_brightness", -1);
    if (br >= 0 && bm > 0) lin(c, "Brilho", "%ld de %ld", br, bm);
    /* Sistema / armazenamento */
    c = &C[5]; struct utsname u; uname(&u);
    lin(c, "Kernel", "Linux %s", u.release);
    double up = 0; f = fopen("/proc/uptime", "r"); if (f) { if (fscanf(f, "%lf", &up) != 1) up = 0; fclose(f); }
    lin(c, "Ligado há", "%dh %02dmin", (int)up / 3600, ((int)up % 3600) / 60);
    struct statvfs sv;
    if (!statvfs("/mnt/sd", &sv) && sv.f_blocks) {
        double tot = (double)sv.f_blocks * sv.f_frsize / 1e9, liv = (double)sv.f_bavail * sv.f_frsize / 1e9;
        lin(c, "Cartão SD", "%.1f GB livres de %.1f GB", liv, tot); c->barra = 1 - liv / tot; c->cor_barra = c->barra > 0.9 ? T.perigo : T.destaque;
    } else lin(c, "Cartão SD", "não montado");
    if (!statvfs("/", &sv) && sv.f_blocks) lin(c, "Sistema", "%.0f MB em RAM (initramfs)", (double)(sv.f_blocks - sv.f_bfree) * sv.f_frsize / 1e6);
    if (le("/etc/estacao-versao", b, sizeof b)) lin(c, "Versão", "%s", b);
}
/* ---- desenho ---- */
static const char *TIT[6] = {"Processador", "Memória", "Bateria", "Wi-Fi", "Gráficos e tela", "Sistema"};
static void desenha(void) {
    cairo_push_group(cr); tema_carrega(); est_fundo(cr, W, H);
    double m = 8, cw = (W - 3 * m) / 2, ch = (H - 4 * m) / 3;
    for (int i = 0; i < 6; i++) {
        double x = m + (i % 2) * (cw + m), y = m + (i / 2) * (ch + m); Cartao *c = &C[i];
        est_cartao(cr, x, y, cw, ch, 0);
        est_cor(cr, T.destaque, 1); est_texto(cr, TIT[i], x + 12, y + 21, 14, 1, 0, cw * 0.5);
        if (c->cor_barra) {   /* barra de uso ao lado do título */
            double bx = x + cw * 0.52, bw = cw * 0.48 - 12;
            est_cor(cr, T.texto2, 0.2); est_ret(cr, bx, y + 11, bw, 9, 4.5); cairo_fill(cr);
            est_cor(cr, c->cor_barra, 1); est_ret(cr, bx, y + 11, bw * c->barra, 9, 4.5); cairo_fill(cr);
        }
        double ly = y + 41, lh = (ch - 48) / (c->n > 5 ? c->n : 5);
        for (int k = 0; k < c->n; k++) {
            est_cor(cr, T.texto2, 1); est_texto(cr, c->rot[k], x + 12, ly + k * lh, 11.5, 0, 0, 92);
            est_cor(cr, T.texto, 1); est_texto(cr, c->val[k], x + 108, ly + k * lh, 12, 1, 0, cw - 118);
        }
    }
    cairo_pop_group_to_source(cr); cairo_paint(cr); cairo_surface_flush(sup); XFlush(d);
}
int main(void) {
    if (!(d = XOpenDisplay(NULL))) return 1;
    if (est_ja_aberto(d, "sobre")) return 0;
    scr = DefaultScreen(d); W = DisplayWidth(d, scr); H = DisplayHeight(d, scr);
    win = XCreateSimpleWindow(d, RootWindow(d, scr), 0, 0, W, H, 0, 0, BlackPixel(d, scr));
    est_janela_app(d, win, "Sobre o tablet", "sobre");
    XSelectInput(d, win, ExposureMask | StructureNotifyMask | KeyPressMask);
    XMapRaised(d, win);
    sup = cairo_xlib_surface_create(d, win, DefaultVisual(d, scr), W, H); cr = cairo_create(sup);
    carga_cpu(); tema_carrega(); coleta();
    XEvent e;
    for (;;) {
        while (!XPending(d)) {
            fd_set fs; FD_ZERO(&fs); FD_SET(ConnectionNumber(d), &fs); struct timeval tv = {1, 0};
            if (select(ConnectionNumber(d) + 1, &fs, NULL, NULL, &tv) == 0) { tema_carrega(); coleta(); desenha(); }
        }
        XNextEvent(d, &e);
        if (est_pediu_fechar(&e)) break;
        if (e.type == Expose && e.xexpose.count == 0) desenha();
        else if (e.type == ConfigureNotify && (e.xconfigure.width != W || e.xconfigure.height != H)) {
            W = e.xconfigure.width; H = e.xconfigure.height; cairo_xlib_surface_set_size(sup, W, H); desenha();
        } else if (e.type == KeyPress && XLookupKeysym(&e.xkey, 0) == XK_Escape) break;
    }
    return 0;
}
