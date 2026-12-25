/*
 * sobre 3.0: "Sobre o tablet" — informações do hardware ao vivo (estilo CPU-Z), para toque.
 * 3.0 (23/12, A6 do docs/28 "categoria Diagnóstico"): aba TESTES com três testes curtos, sem duplicar apps:
 *      - GPU: roda o sobre-gpu (EGL/GLES2, 8 s em tela cheia), mostra q/s e confere no log do kernel que o lima não
 *        reclamou (page fault/timeout); o sobre-gpu sai sempre desmontando o GL (regra de GPU, docs/30);
 *      - CPU: carga de 10 s num processo filho, com a frequência e a temperatura a cada 0,5 s (gráfico), pontos,
 *        faixa de frequência e se a frequência caiu sob carga (limitou);
 *      - Toque: grade de 15 alvos em tela cheia pelo X (o caminho inteiro: driver, correção, calibração, rotação = o
 *        que os apps recebem), erro por região (centro, bordas, cantos), deriva ao soltar, CSV em <dados>/toque-x.csv
 *        (base do A13); e Desenhar livre. A calibração continua no "Teste de toque" (evdev, 35 alvos): botão
 *        "Calibrar…" quando ele está instalado.
 *      Resultados em <dados>/diagnostico (SOBRE_DADOS; padrão ~/.estacao). Abas em 2 fileiras no retrato.
 *      Teste automático: sobre-teste (SOBRE_ESTADO = estado e zonas). SOBRE_GPU_BIN, SOBRE_CPU_SEG (duração da carga).
 * 2.0 (19/12, item A6 do docs/28): abas Resumo · CPU · GPU · Memória · Tela · Energia · Armazenamento · Rede · Sistema.
 *      O Resumo é a tela de antes (6 cartões); cada aba tem a lista completa daquele assunto. Tudo de /proc e /sys,
 *      sem fork (exceção nenhuma); só a aba aberta é coletada a cada segundo. Prévia: SOBRE_PNG=x.png [SOBRE_ABA=n].
 * 1.2 (15/12): números decimais com vírgula no português (idioma_dec, decisão D5).
 * 1.1 (15/12): textos traduzíveis (idioma.h, catálogo em ../idiomas/); prévia sem X: SOBRE_PNG=saida.png
 *      [ESTACAO_IDIOMA=en ESTACAO_IDIOMAS=../idiomas-teste].
 * Seis cartões, atualizados a cada segundo: Processador, Memória, Bateria, Wi-Fi, Gráficos/Tela,
 * Sistema/Armazenamento. Tudo lido de /proc e /sys (procura bateria, temperatura e GPU pelo tipo,
 * sem caminhos fixos). Leve: só lê arquivos pequenos; nada roda em segundo plano.
 */
#define _GNU_SOURCE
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
#include <sys/time.h>
#include <mntent.h>
#include <signal.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/klog.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <X11/Xutil.h>
#include "estacao.h"
#include "idioma.h"
#include "texto-util.h"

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
static __attribute__((format(printf, 3, 4))) void lin(Cartao *c, const char *r, const char *fmt, ...) {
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
    lin(c, _("Modelo"), "Allwinner A13 (%s)", modelo);
    long cur = le_num("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", 0), mn = le_num("/sys/devices/system/cpu/cpu0/cpufreq/scaling_min_freq", 0),
         mx = le_num("/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq", 0);
    le("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", b, sizeof b);
    if (cur) lin(c, _("Frequência"), "%ld MHz  (%ld–%ld, %s)", cur / 1000, mn / 1000, mx / 1000, b);
    lin(c, _("Uso"), "%.0f %%", cg * 100); c->barra = cg; c->cor_barra = cg > 0.85 ? T.perigo : T.destaque;
    char fonte[64] = ""; double t = temperatura(fonte, sizeof fonte);
    if (t > -999) lin(c, _("Temperatura"), "%s °C  (%s)", idioma_dec(t, 1), fonte);
    double la[3] = {0}; f = fopen("/proc/loadavg", "r"); if (f) { if (fscanf(f, "%lf %lf %lf", &la[0], &la[1], &la[2]) != 3) la[0] = 0; fclose(f); }
    lin(c, _("Carga média"), "%s  %s  %s", idioma_dec(la[0], 2), idioma_dec(la[1], 2), idioma_dec(la[2], 2));
    /* Memória */
    c = &C[1];
    long mt = meminfo("MemTotal"), ma = meminfo("MemAvailable"), st = meminfo("SwapTotal"), sf = meminfo("SwapFree"), ct = meminfo("CmaTotal"), cf = meminfo("CmaFree");
    if (mt > 0) { lin(c, "RAM", _("%ld MB usados de %ld MB"), (mt - ma) / 1024, mt / 1024); c->barra = (double)(mt - ma) / mt; c->cor_barra = c->barra > 0.85 ? T.perigo : T.destaque; }
    lin(c, _("Livre"), "%ld MB", ma / 1024);
    if (st > 0) lin(c, _("Swap (SD)"), _("%ld MB usados de %ld MB"), (st - sf) / 1024, st / 1024); else lin(c, "Swap", "%s", _("desligado"));
    if (ct > 0) lin(c, _("CMA (vídeo)"), _("%ld MB livres de %ld MB"), cf / 1024, ct / 1024);
    lin(c, "DRAM", "DDR3 384 MHz (512 MB)");
    /* Bateria / energia */
    c = &C[2]; DIR *dd = opendir("/sys/class/power_supply"); int achou = 0; char rede[80] = "";
    if (dd) {
        struct dirent *e;
        while ((e = readdir(dd))) if (e->d_name[0] != '.') {
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/type", e->d_name); le(p, b, sizeof b);
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/online", e->d_name);
            if ((!strcmp(b, "Mains") || !strcmp(b, "USB")) && le_num(p, 0) == 1) snprintf(rede, sizeof rede, "%s", !strcmp(b, "USB") ? "USB" : _("carregador"));
            if (strcmp(b, "Battery") || achou) continue;
            achou = 1;
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/capacity", e->d_name); long cap = le_num(p, -1); if (cap >= 0) cap = est_bateria_real((int)cap);   /* % real (15/12) */
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/status", e->d_name); char stt[40]; le(p, stt, sizeof stt);
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/voltage_now", e->d_name); long v = le_num(p, -1);
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/current_now", e->d_name); long a = le_num(p, -1);
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/health", e->d_name); char hl[40]; le(p, hl, sizeof hl);
            const char *pt = !strcmp(stt, "Charging") ? _("carregando") : !strcmp(stt, "Discharging") ? _("descarregando") : !strcmp(stt, "Full") ? _("cheia") : stt;
            if (cap >= 0) { lin(c, _("Carga"), "%ld %%  (%s)", cap, pt); c->barra = cap / 100.0; c->cor_barra = cap < 20 ? T.perigo : T.ok; }
            if (v > 0) lin(c, _("Tensão"), "%s V", idioma_dec(v / 1e6, 2));
            if (a >= 0) lin(c, _("Corrente"), "%ld mA", a / 1000);
            if (hl[0]) lin(c, _("Saúde"), "%s", !strcmp(hl, "Good") ? _("boa") : hl);
        }
        closedir(dd);
    }
    if (!achou) lin(c, _("Bateria"), "%s", _("não encontrada"));
    lin(c, _("Alimentação"), "%s", rede[0] ? rede : _("bateria"));
    /* Wi-Fi */
    c = &C[3]; char ssid[64] = "", mac[32] = "", ip[40] = "";
    le("/sys/class/net/wlan0/address", mac, sizeof mac);
    /* SSID, sinal, velocidade e IP publicados pelo vigia-wifi em /tmp/wifi-estado (07/12: antes, "iw dev wlan0
       link" e getifaddrs aqui — com o módulo travado ficavam presos no kernel e o Sobre não abria) */
    int nivel = 0, vel = 0; double qual = -1; char wt[24];
    est_wifi("ssid", ssid, sizeof ssid); est_wifi("ip", ip, sizeof ip);
    if (est_wifi("sinal", wt, sizeof wt)) { nivel = atoi(wt); qual = (nivel + 90) / 60.0; if (qual < 0) qual = 0; }
    if (est_wifi("vel", wt, sizeof wt)) vel = atoi(wt);
    if (!est_wifi_livre()) snprintf(ssid, sizeof ssid, "%s", _("reiniciando o módulo..."));
    lin(c, _("Rede"), "%s", ssid[0] ? ssid : _("desconectado"));
    if (qual >= 0 && nivel) { lin(c, _("Sinal"), vel ? "%d dBm  ·  %d Mbit/s" : "%d dBm", nivel, vel); c->barra = qual > 1 ? 1 : qual; c->cor_barra = qual < 0.35 ? T.perigo : T.ok; }
    lin(c, "IP", "%s", ip[0] ? ip : "—");
    lin(c, "MAC", "%s", mac);
    lin(c, _("Potência"), "%s", _("10 dBm (economia)"));
    /* Gráficos / tela */
    c = &C[4];
    lin(c, "GPU", "Mali-400 MP1 (%s)", access("/sys/module/lima", F_OK) == 0 ? _("lima, ativa") : _("sem driver"));
    if ((dd = opendir("/sys/class/devfreq"))) {
        struct dirent *e;
        while ((e = readdir(dd))) if (e->d_name[0] != '.') { snprintf(p, sizeof p, "/sys/class/devfreq/%s/cur_freq", e->d_name); long fq = le_num(p, 0); if (fq) { lin(c, _("Freq. GPU"), "%ld MHz", fq / 1000000); break; } }
        closedir(dd);
    }
    lin(c, "VPU", "%s", access("/dev/video0", F_OK) == 0 ? "cedrus (H.264, VP8, MPEG-2)" : _("ausente"));
    if (d) lin(c, _("Tela"), _("%d×%d, %d bits, toque GSL1680"), DisplayWidth(d, scr), DisplayHeight(d, scr), DefaultDepth(d, scr));
    else lin(c, _("Tela"), _("%d×%d, %d bits, toque GSL1680"), W, H, 16);   /* prévia PNG */
    long br = le_num("/sys/class/backlight/backlight/brightness", -1), bm = le_num("/sys/class/backlight/backlight/max_brightness", -1);
    if (br >= 0 && bm > 0) lin(c, _("Brilho"), _("%ld de %ld"), br, bm);
    /* Sistema / armazenamento */
    c = &C[5]; struct utsname u; uname(&u);
    lin(c, "Kernel", "Linux %s", u.release);
    double up = 0; f = fopen("/proc/uptime", "r"); if (f) { if (fscanf(f, "%lf", &up) != 1) up = 0; fclose(f); }
    lin(c, _("Ligado há"), "%dh %02dmin", (int)up / 3600, ((int)up % 3600) / 60);
    struct statvfs sv;
    if (!statvfs("/mnt/sd", &sv) && sv.f_blocks) {
        double tot = (double)sv.f_blocks * sv.f_frsize / 1e9, liv = (double)sv.f_bavail * sv.f_frsize / 1e9;
        lin(c, _("Cartão SD"), _("%s GB livres de %s GB"), idioma_dec(liv, 1), idioma_dec(tot, 1)); c->barra = 1 - liv / tot; c->cor_barra = c->barra > 0.9 ? T.perigo : T.destaque;
    } else lin(c, _("Cartão SD"), "%s", _("não montado"));
    if (!statvfs("/", &sv) && sv.f_blocks) lin(c, _("Sistema"), _("%.0f MB usados (memória interna)"), (double)(sv.f_blocks - sv.f_bfree) * sv.f_frsize / 1e6);
    if (le("/etc/estacao-versao", b, sizeof b)) lin(c, _("Versão"), "%s", b);
}

/* ---- abas de detalhe (2.0) ---- */
#define NLIN 26
static char LR[NLIN][32], LV[NLIN][112]; static int nl;
static __attribute__((format(printf, 2, 3))) void det(const char *r, const char *fmt, ...) {
    if (nl >= NLIN) return;
    snprintf(LR[nl], sizeof LR[0], "%s", r);
    va_list a; va_start(a, fmt); vsnprintf(LV[nl], sizeof LV[0], fmt, a); va_end(a); nl++;
}
static void det_sec(const char *t) { if (nl < NLIN) { snprintf(LR[nl], sizeof LR[0], "#%s", t); LV[nl][0] = 0; nl++; } }
static int aba;   /* 0 = Resumo */
static const char *ABAS[] = {N_("Resumo"), "CPU", "GPU", N_("Memória"), N_("Tela"), N_("Energia"), N_("Armazen."), N_("Rede"), N_("Sistema"), N_("Testes")};
#define NABAS 10
#define ABA_TESTES 9
/* contadores do /proc/stat para taxas por segundo (trocas de contexto, interrupções, processos criados) */
static unsigned long long st_ctxt0, st_intr0, st_proc0; static double st_t0;
static double agora_s(void) { struct timeval t; gettimeofday(&t, NULL); return t.tv_sec + t.tv_usec / 1e6; }
static void taxas(double *ctxt, double *intr, double *forks, unsigned long long *forks_tot) {
    FILE *f = fopen("/proc/stat", "r"); char l[4096]; unsigned long long c = 0, in = 0, pr = 0;
    if (f) { while (fgets(l, sizeof l, f)) {
        if (!strncmp(l, "ctxt ", 5)) c = strtoull(l + 5, NULL, 10);
        else if (!strncmp(l, "intr ", 5)) in = strtoull(l + 5, NULL, 10);
        else if (!strncmp(l, "processes ", 10)) pr = strtoull(l + 10, NULL, 10);
    } fclose(f); }
    double t = agora_s(), dt = t - st_t0;
    *ctxt = *intr = *forks = -1;
    if (st_t0 > 0 && dt > 0.2) { *ctxt = (c - st_ctxt0) / dt; *intr = (in - st_intr0) / dt; *forks = (pr - st_proc0) / dt; }
    st_ctxt0 = c; st_intr0 = in; st_proc0 = pr; st_t0 = t; *forks_tot = pr;
}
/* regulador pelo nome (ex.: "vdd-cpu"), em volts; -1 se não houver */
static double regulador(const char *parte) {
    DIR *dd = opendir("/sys/class/regulator"); struct dirent *e; char p[200], n[64]; double v = -1;
    if (!dd) return -1;
    while ((e = readdir(dd))) if (e->d_name[0] != '.') {
        snprintf(p, sizeof p, "/sys/class/regulator/%s/name", e->d_name); if (!le(p, n, sizeof n) || !strstr(n, parte)) continue;
        snprintf(p, sizeof p, "/sys/class/regulator/%s/microvolts", e->d_name); long uv = le_num(p, -1); if (uv > 0) { v = uv / 1e6; break; }
    }
    closedir(dd); return v;
}
static void fmt_bytes(char *o, size_t n, double b) {
    if (b >= 1e9) snprintf(o, n, "%s GB", idioma_dec(b / 1e9, 2));
    else if (b >= 1e6) snprintf(o, n, "%s MB", idioma_dec(b / 1e6, 1));
    else snprintf(o, n, "%.0f kB", b / 1e3);
}
static void det_cpu(void) {
    char b[512], p[200];
    for (int k = 0; k < C[0].n; k++) det(C[0].rot[k], "%s", C[0].val[k]);
    double v = regulador("cpu"); if (v > 0) det(_("Tensão"), "%s V", idioma_dec(v, 3));
    if (le("/sys/devices/system/cpu/cpu0/cpufreq/scaling_available_frequencies", b, sizeof b)) {
        char o[200] = ""; size_t k = 0; for (char *t = strtok(b, " "); t && k < sizeof o - 8; t = strtok(NULL, " ")) k += snprintf(o + k, sizeof o - k, "%s%ld", k ? " · " : "", atol(t) / 1000);
        det(_("Degraus (MHz)"), "%s", o);
    }
    FILE *f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/stats/time_in_state", "r");
    if (f) {   /* % do tempo em cada frequência */
        long fr[16], tt[16]; int n = 0; long tot = 0;
        while (n < 16 && fscanf(f, "%ld %ld", &fr[n], &tt[n]) == 2) tot += tt[n++];
        fclose(f);
        if (tot > 0) { char o[200] = ""; size_t k = 0; for (int i = n - 1; i >= 0; i--) if (tt[i] * 100 / tot >= 1) k += snprintf(o + k, sizeof o - k, "%s%ld: %ld%%", k ? " · " : "", fr[i] / 1000, tt[i] * 100 / tot); det(_("Tempo por freq."), "%s", o); }
    }
    double cx, in, fk; unsigned long long ft; taxas(&cx, &in, &fk, &ft);
    if (cx >= 0) { det(_("Trocas/s"), "%.0f", cx); det(_("Interrupções/s"), "%.0f", in); det(_("Processos/s"), "%s  (%llu %s)", idioma_dec(fk, 1), ft, _("desde o boot")); }
    snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu0/cpufreq/scaling_driver"); if (le(p, b, sizeof b)) det(_("Driver"), "%s", b);
    det(_("Núcleos"), "1 (Cortex-A8, NEON, VFPv3)");
}
static void det_gpu(void) {
    char b[256], p[200];
    for (int k = 0; k < C[4].n; k++) if (strcmp(C[4].rot[k], _("Tela")) && strcmp(C[4].rot[k], _("Brilho"))) det(C[4].rot[k], "%s", C[4].val[k]);
    DIR *dd = opendir("/sys/class/devfreq"); struct dirent *e;
    if (dd) { while ((e = readdir(dd))) if (e->d_name[0] != '.') {
        det_sec(e->d_name);
        snprintf(p, sizeof p, "/sys/class/devfreq/%s/governor", e->d_name); if (le(p, b, sizeof b)) det(_("Governador"), "%s", b);
        snprintf(p, sizeof p, "/sys/class/devfreq/%s/min_freq", e->d_name); long mn = le_num(p, 0);
        snprintf(p, sizeof p, "/sys/class/devfreq/%s/max_freq", e->d_name); long mx = le_num(p, 0);
        if (mx) det(_("Faixa"), "%ld–%ld MHz", mn / 1000000, mx / 1000000);
        snprintf(p, sizeof p, "/sys/class/devfreq/%s/trans_stat", e->d_name);
        FILE *f = fopen(p, "r"); if (f) { char l[256]; while (fgets(l, sizeof l, f)) if (strstr(l, "Total transition")) { det(_("Trocas de freq."), "%ld", atol(strchr(l, ':') + 1)); } fclose(f); }
    } closedir(dd); }
    det_sec(_("Vídeo"));
    if (le("/sys/class/video4linux/video0/name", b, sizeof b)) det("VPU", "%s (/dev/video0)", b);
    det(_("Render"), "%s", access("/dev/dri/renderD128", F_OK) == 0 ? "/dev/dri/renderD128 (lima)" : _("ausente"));
    long ct = meminfo("CmaTotal"), cf = meminfo("CmaFree"); if (ct > 0) det("CMA", _("%ld MB livres de %ld MB"), cf / 1024, ct / 1024);
    FILE *f = fopen("/var/log/Xorg.0.log", "r"); int gl = -1;
    if (f) { char l[256]; gl = 0; while (fgets(l, sizeof l, f)) if (strstr(l, "glamor initialized") || strstr(l, "Glamor initialized")) gl = 1; fclose(f); }
    if (gl >= 0) det("Glamor (X)", "%s", gl ? _("ligado (GPU)") : _("desligado"));
}
static void det_memoria(void) {
    static const char *K[] = {"MemTotal", "MemFree", "MemAvailable", "Buffers", "Cached", "Shmem", "Slab", "SwapTotal", "SwapFree", "SwapCached", "CmaTotal", "CmaFree", "Dirty", "Mapped", "PageTables"};
    char o[32];
    for (unsigned i = 0; i < sizeof K / sizeof K[0]; i++) { long v = meminfo(K[i]); if (v >= 0) { fmt_bytes(o, sizeof o, v * 1024.0); det(K[i], "%s", o); } }
    FILE *f = fopen("/proc/swaps", "r"); char l[200];
    if (f) { det_sec(_("Áreas de troca")); if (fgets(l, sizeof l, f)) while (fgets(l, sizeof l, f)) { char dev[80]; long sz, us; if (sscanf(l, "%79s %*s %ld %ld", dev, &sz, &us) == 3) det(dev, _("%ld MB usados de %ld MB"), us / 1024, sz / 1024); } fclose(f); }
    char b[200]; if (le("/sys/block/zram0/mm_stat", b, sizeof b)) { double orig, comp; if (sscanf(b, "%lf %lf", &orig, &comp) == 2 && comp > 0) det("zram", "%s MB → %s MB (%s×)", idioma_dec(orig / 1e6, 1), idioma_dec(comp / 1e6, 1), idioma_dec(orig / comp, 1)); }
}
static void det_tela(void) {
    char b[256], p[200];
    if (d) { int wmm = DisplayWidthMM(d, scr); det(_("Resolução"), "%d×%d, %d bits", DisplayWidth(d, scr), DisplayHeight(d, scr), DefaultDepth(d, scr));
             if (wmm > 0) det("DPI", "%.0f (%d×%d mm)", DisplayWidth(d, scr) * 25.4 / wmm, wmm, DisplayHeightMM(d, scr)); }
    else det(_("Resolução"), "800×480, 16 bits");
    det(_("Painel"), "%s", _("LCD RGB 7\" (simple-panel; liga pelo GPIO0 do AXP209)"));
    DIR *dd = opendir("/sys/class/drm"); struct dirent *e;
    if (dd) { while ((e = readdir(dd))) if (strchr(e->d_name, '-')) {
        snprintf(p, sizeof p, "/sys/class/drm/%s/status", e->d_name); char st[32]; if (!le(p, st, sizeof st)) continue;
        snprintf(p, sizeof p, "/sys/class/drm/%s/dpms", e->d_name); le(p, b, sizeof b);
        det(e->d_name, "%s · DPMS %s", st, b);
        snprintf(p, sizeof p, "/sys/class/drm/%s/modes", e->d_name); if (le(p, b, sizeof b)) { b[strcspn(b, "\n")] = 0; det(_("Modo"), "%s", b); }
    } closedir(dd); }
    long br = le_num("/sys/class/backlight/backlight/brightness", -1), bm = le_num("/sys/class/backlight/backlight/max_brightness", -1), bp = le_num("/sys/class/backlight/backlight/bl_power", -1);
    if (br >= 0) det(_("Brilho"), _("%ld de %ld"), br, bm);
    if (bp >= 0) det(_("Luz de fundo"), "%s", bp == 0 ? _("acesa") : _("apagada"));
    FILE *f = fopen("/proc/bus/input/devices", "r");
    if (f) { char l[256]; while (fgets(l, sizeof l, f)) if (!strncmp(l, "N: Name=", 8) && (strcasestr(l, "silead") || strcasestr(l, "gsl"))) { l[strcspn(l, "\n")] = 0; det(_("Toque"), "%s", l + 8); } fclose(f); }
    if (access("/mnt/sd/calibracao-toque", F_OK) == 0 || access("/mnt/sd/pointercal", F_OK) == 0) det(_("Calibração"), "%s", _("salva no cartão"));
}
static void det_energia(void) {
    char p[200], b[96]; DIR *dd = opendir("/sys/class/power_supply"); struct dirent *e;
    static const char *P[][2] = {{"status", N_("Estado")}, {"capacity", N_("Carga (AXP)")}, {"voltage_now", N_("Tensão")}, {"current_now", N_("Corrente")},
                                 {"health", N_("Saúde")}, {"online", N_("Ligado")}, {"present", N_("Presente")}, {"voltage_min_design", N_("Tensão mín.")},
                                 {"voltage_max_design", N_("Tensão máx.")}, {"constant_charge_current", N_("Corrente de carga")}, {"current_max", N_("Corrente máx.")}};
    if (!dd) return;
    while ((e = readdir(dd))) if (e->d_name[0] != '.') {
        det_sec(e->d_name);
        for (unsigned i = 0; i < sizeof P / sizeof P[0]; i++) {
            snprintf(p, sizeof p, "/sys/class/power_supply/%s/%s", e->d_name, P[i][0]); if (!le(p, b, sizeof b)) continue;
            long v = atol(b);
            if (strstr(P[i][0], "voltage")) det(_(P[i][1]), "%s V", idioma_dec(v / 1e6, 3));
            else if (strstr(P[i][0], "current")) det(_(P[i][1]), "%ld mA", v / 1000);
            else if (!strcmp(P[i][0], "capacity")) det(_(P[i][1]), "%ld %%  (%s %d %%)", v, _("real"), est_bateria_real((int)v));
            else det(_(P[i][1]), "%s", b);
        }
    }
    closedir(dd);
    FILE *f = fopen("/root/.estacao/bateria.csv", "r"); if (f) { char l[160]; int n = 0; while (fgets(l, sizeof l, f)) n++; fclose(f); det_sec(_("Registro")); det("bateria.csv", _("%d linhas"), n); }
}
static void det_armazenamento(void) {
    FILE *f = setmntent("/proc/mounts", "r"); struct mntent *m; char a[32], b[32];
    if (f) { det_sec(_("Montados"));
        while ((m = getmntent(f))) {
            if (strcmp(m->mnt_type, "ubifs") && strcmp(m->mnt_type, "ext4") && strcmp(m->mnt_type, "vfat") && strcmp(m->mnt_type, "exfat") &&
                strcmp(m->mnt_type, "ntfs3") && strcmp(m->mnt_type, "cifs") && strcmp(m->mnt_type, "tmpfs")) continue;
            if (!strcmp(m->mnt_type, "tmpfs") && strcmp(m->mnt_dir, "/tmp")) continue;
            struct statvfs sv; if (statvfs(m->mnt_dir, &sv) || !sv.f_blocks) continue;
            fmt_bytes(a, sizeof a, (double)sv.f_bavail * sv.f_frsize); fmt_bytes(b, sizeof b, (double)sv.f_blocks * sv.f_frsize);
            char r[32]; snprintf(r, sizeof r, "%s", m->mnt_dir);
            det(r, _("%s livres de %s (%s, %s)"), a, b, m->mnt_type, m->mnt_fsname);
        }
        endmntent(f); }
    char p[200], n[64], v[64]; DIR *dd = opendir("/sys/class/ubi"); struct dirent *e;
    if (dd) { det_sec(_("Volumes UBI (NAND)"));
        while ((e = readdir(dd))) if (strchr(e->d_name, '_')) {
            snprintf(p, sizeof p, "/sys/class/ubi/%s/name", e->d_name); if (!le(p, n, sizeof n)) continue;
            snprintf(p, sizeof p, "/sys/class/ubi/%s/data_bytes", e->d_name); long long db = le_num(p, 0); fmt_bytes(v, sizeof v, (double)db);
            det(n, "%s (%s)", v, e->d_name);
        }
        closedir(dd); }
    f = fopen("/proc/mtd", "r");
    if (f) { char l[160]; int k = 0; det_sec(_("Partições da NAND")); if (fgets(l, sizeof l, f)) while (fgets(l, sizeof l, f) && k < 6) { char dev[16], nm[48]; unsigned long sz; if (sscanf(l, "%15[^:]: %lx %*x \"%47[^\"]\"", dev, &sz, nm) == 3) { fmt_bytes(v, sizeof v, (double)sz); det(dev, "%s · %s", nm, v); k++; } } fclose(f); }
}
static unsigned long long rx0, tx0; static double rt0;
static void det_rede(void) {
    for (int k = 0; k < C[3].n; k++) det(C[3].rot[k], "%s", C[3].val[k]);
    char b[200], l[256];
    if (readlink("/sys/class/net/wlan0/device/driver", b, sizeof b - 1) > 0) { b[sizeof b - 1] = 0; char *s = strrchr(b, '/'); det(_("Driver"), "%s", s ? s + 1 : b); }
    FILE *f = fopen("/proc/net/dev", "r");
    if (f) { while (fgets(l, sizeof l, f)) { char *c = strstr(l, "wlan0:"); if (!c) continue;
        unsigned long long rx, tx, d1; if (sscanf(c + 6, "%llu %llu %llu %llu %llu %llu %llu %llu %llu", &rx, &d1, &d1, &d1, &d1, &d1, &d1, &d1, &tx) == 9) {
            char a[32], t[32]; fmt_bytes(a, sizeof a, rx); fmt_bytes(t, sizeof t, tx); det(_("Recebido / enviado"), "%s / %s", a, t);
            double now = agora_s(); if (rt0 > 0 && now - rt0 > 0.2) det(_("Agora"), "↓ %s kB/s · ↑ %s kB/s", idioma_dec((rx - rx0) / (now - rt0) / 1e3, 1), idioma_dec((tx - tx0) / (now - rt0) / 1e3, 1));
            rx0 = rx; tx0 = tx; rt0 = now; } }
        fclose(f); }
    f = fopen("/proc/net/route", "r");
    if (f) { while (fgets(l, sizeof l, f)) { char ifc[16]; unsigned dst, gw; if (sscanf(l, "%15s %x %x", ifc, &dst, &gw) == 3 && dst == 0 && gw) { struct in_addr a = {gw}; det(_("Roteador"), "%s (%s)", inet_ntoa(a), ifc); } } fclose(f); }
    f = fopen("/etc/resolv.conf", "r");
    if (f) { while (fgets(l, sizeof l, f)) if (!strncmp(l, "nameserver", 10)) { l[strcspn(l, "\n")] = 0; det("DNS", "%s", l + 11); } fclose(f); }
    if (le("/proc/sys/kernel/hostname", b, sizeof b)) det(_("Nome"), "%s", b);
}
static void det_sistema(void) {
    char b[300]; struct utsname u; uname(&u);
    det("Kernel", "Linux %s", u.release); det(_("Compilado"), "%s", u.version);
    if (le("/etc/estacao-versao", b, sizeof b)) det(_("Versão"), "%s", b);
    double up = 0; FILE *f = fopen("/proc/uptime", "r"); if (f) { if (fscanf(f, "%lf", &up) != 1) up = 0; fclose(f); }
    det(_("Ligado há"), "%dd %dh %02dmin", (int)up / 86400, ((int)up % 86400) / 3600, ((int)up % 3600) / 60);
    FILE *m = setmntent("/proc/mounts", "r"); struct mntent *e;
    if (m) { while ((e = getmntent(m))) if (!strcmp(e->mnt_dir, "/")) { det(_("Raiz"), "%s (%s)", e->mnt_fsname, e->mnt_type); break; } endmntent(m); }
    int np = 0; DIR *dd = opendir("/proc"); struct dirent *de; if (dd) { while ((de = readdir(dd))) if (de->d_name[0] >= '1' && de->d_name[0] <= '9') np++; closedir(dd); }
    det(_("Processos"), "%d", np);
    double cx, in, fk; unsigned long long ft; taxas(&cx, &in, &fk, &ft);
    det(_("Criados desde o boot"), "%llu", ft);
    if (le("/proc/cmdline", b, sizeof b)) det("cmdline", "%s", b);
    det(_("Idioma"), "%s", conf_le("idioma", "pt"));
    det(_("Tema"), "%s", conf_le("tema", "claro"));
}
static void coleta_aba(void) {
    nl = 0;
    switch (aba) { case 1: det_cpu(); break; case 2: det_gpu(); break; case 3: det_memoria(); break; case 4: det_tela(); break;
                   case 5: det_energia(); break; case 6: det_armazenamento(); break; case 7: det_rede(); break; case 8: det_sistema(); break; }
}
/* ---- desenho ---- */
static const char *TIT[6] = {N_("Processador"), N_("Memória"), N_("Bateria"), "Wi-Fi", N_("Gráficos e tela"), N_("Sistema")};
static int ABA_H = 50;   /* 3.0: duas fileiras de 46 px no retrato (10 abas não cabem em 480 px) */
static void desenha_abas(void) {
    int fil = W < 600 ? 2 : 1, por = (NABAS + fil - 1) / fil; double fh = fil == 2 ? 46 : 50; ABA_H = (int)(fh * fil);
    est_cor(cr, T.barra, 1); cairo_rectangle(cr, 0, 0, W, ABA_H); cairo_fill(cr);
    double aw = (double)W / por;
    for (int i = 0; i < NABAS; i++) {
        double x = (i % por) * aw, y = (i / por) * fh;
        if (i == aba) { est_cor(cr, T.destaque, 1); est_ret(cr, x + 3, y + 4, aw - 6, fh - 8, 10); cairo_fill(cr); }
        est_cor(cr, i == aba ? "#ffffff" : T.barra_txt, 1); est_texto(cr, _(ABAS[i]), x + aw / 2, y + fh / 2.0 + 5, 13, i == aba, 1, aw - 8);
        zona(x, y, aw, fh, i);
    }
}
static void desenha_lista(void) {
    /* duas colunas quando não cabe numa; "#título" = subtítulo de seção */
    double y0 = ABA_H + 10, lh = 26; int cabe = (int)((H - y0 - 6) / lh), cols = nl > cabe ? 2 : 1;
    double cw = (W - 16 - (cols - 1) * 8) / cols;
    for (int col = 0; col < cols; col++) est_cartao(cr, 8 + col * (cw + 8), y0 - 4, cw, H - y0 - 2, 0);
    for (int i = 0; i < nl; i++) {
        int col = cols == 2 && i >= (nl + 1) / 2, k = col ? i - (nl + 1) / 2 : i;
        double x = 8 + col * (cw + 8), y = y0 + 18 + k * lh; if (y > H - 6) break;
        if (LR[i][0] == '#') { est_cor(cr, T.destaque, 1); est_texto(cr, LR[i] + 1, x + 14, y, 13, 1, 0, cw - 28); continue; }
        double rw = cols == 2 ? 118 : 170;
        est_cor(cr, T.texto2, 1); est_texto(cr, LR[i], x + 14, y, 12, 0, 0, rw - 8);
        est_cor(cr, T.texto, 1); est_texto(cr, LV[i], x + 14 + rw, y, 12.5, 1, 0, cw - rw - 26);
    }
}
/* ======== 3.0: aba Testes (GPU, CPU, toque) ======== */
static char DADOS[300];
static const char *arq_dados(const char *n) { static char p[2][400]; static int k; k ^= 1; snprintf(p[k], sizeof p[0], "%s/%s", DADOS, n); return p[k]; }
static double agora_r(void) { struct timeval t; gettimeofday(&t, NULL); return t.tv_sec + t.tv_usec / 1e6; }
/* resultados guardados: uma linha por teste ("gpu ...", "cpu ...", "toque ...") */
static struct { time_t quando; double qps; long quadros; int erros, rc; char renderer[96]; } RG;
static struct { time_t quando; double pontos; long fmin, fmax, fteto; double tini, tmax; int limitou; } RC;
static struct { time_t quando; double media, maxi, deriva; char pior[40]; } RT;
static void le_resultados(void) {
    FILE *f = fopen(arq_dados("diagnostico"), "r"); char l[300];
    while (f && fgets(l, sizeof l, f)) {
        l[strcspn(l, "\n")] = 0;
        if (!strncmp(l, "gpu ", 4)) { long q; sscanf(l + 4, "%ld %lf %ld %d %d %95[^\n]", &q, &RG.qps, &RG.quadros, &RG.erros, &RG.rc, RG.renderer); RG.quando = q; }
        else if (!strncmp(l, "cpu ", 4)) { long q; sscanf(l + 4, "%ld %lf %ld %ld %ld %lf %lf %d", &q, &RC.pontos, &RC.fmin, &RC.fmax, &RC.fteto, &RC.tini, &RC.tmax, &RC.limitou); RC.quando = q; }
        else if (!strncmp(l, "toque ", 6)) { long q; sscanf(l + 6, "%ld %lf %lf %lf %39[^\n]", &q, &RT.media, &RT.maxi, &RT.deriva, RT.pior); RT.quando = q; }
    }
    if (f) fclose(f);
}
static void grava_resultados(void) {
    mkdir(DADOS, 0755);
    char tmp[420]; snprintf(tmp, sizeof tmp, "%s.novo", arq_dados("diagnostico")); FILE *f = fopen(tmp, "w"); if (!f) return;
    if (RG.quando) fprintf(f, "gpu %ld %.1f %ld %d %d %s\n", (long)RG.quando, RG.qps, RG.quadros, RG.erros, RG.rc, RG.renderer[0] ? RG.renderer : "?");
    if (RC.quando) fprintf(f, "cpu %ld %.1f %ld %ld %ld %.1f %.1f %d\n", (long)RC.quando, RC.pontos, RC.fmin, RC.fmax, RC.fteto, RC.tini, RC.tmax, RC.limitou);
    if (RT.quando) fprintf(f, "toque %ld %.1f %.1f %.1f %s\n", (long)RT.quando, RT.media, RT.maxi, RT.deriva, RT.pior[0] ? RT.pior : "-");
    fclose(f); rename(tmp, arq_dados("diagnostico"));
}
static void quando_txt(time_t q, char *o, size_t n) {
    if (!q) { snprintf(o, n, "%s", _("ainda não testado")); return; }
    struct tm tm; localtime_r(&q, &tm); char b[32]; strftime(b, sizeof b, "%d/%m %H:%M", &tm); snprintf(o, n, _("último teste: %s"), b);
}
/* ---- CPU: carga de N s num filho; a frequência e a temperatura a cada 0,5 s ---- */
#define NAM 64
static pid_t cpu_pid; static int cpu_fd = -1; static double cpu_t0, cpu_dur = 10, cpu_ult;
static long cpu_f[NAM]; static double cpu_temp[NAM]; static int cpu_n;
static long freq_atual(void) { return le_num("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", 0) / 1000; }
static void cpu_amostra(void) { if (cpu_n >= NAM) return; char f[64]; cpu_f[cpu_n] = freq_atual(); cpu_temp[cpu_n] = temperatura(f, sizeof f); cpu_n++; cpu_ult = agora_r(); }
static void cpu_inicia(void) {
    if (cpu_pid) return;
    int pp[2]; if (pipe(pp)) return;
    cpu_n = 0; cpu_amostra(); cpu_t0 = agora_r();
    pid_t p = fork();
    if (p == 0) {   /* carga: inteiros e ponto flutuante (VFP), em blocos fixos; conta os blocos */
        close(pp[0]); if (d) close(ConnectionNumber(d));
        double fim = agora_r() + cpu_dur; long blocos = 0; volatile double acc = 0; unsigned x = 12345;
        while (agora_r() < fim) { for (int i = 0; i < 20000; i++) { x = x * 1664525u + 1013904223u; acc += sqrt((double)(x & 0xffff)) * 0.5; } blocos++; }
        double r = blocos / cpu_dur; if (write(pp[1], &r, sizeof r) < 0) {} _exit(0);
    }
    close(pp[1]); if (p < 0) { close(pp[0]); return; }
    cpu_pid = p; cpu_fd = pp[0];
}
static void cpu_fim(void) {
    double r = 0; if (read(cpu_fd, &r, sizeof r) != sizeof r) r = 0;
    close(cpu_fd); cpu_fd = -1; waitpid(cpu_pid, NULL, 0); cpu_pid = 0; cpu_amostra();
    RC.quando = time(NULL); RC.pontos = r; RC.fmin = 1 << 30; RC.fmax = 0; RC.tini = cpu_n ? cpu_temp[0] : -999; RC.tmax = -999;
    for (int i = 1; i < cpu_n; i++) { if (cpu_f[i] > 0 && cpu_f[i] < RC.fmin) RC.fmin = cpu_f[i]; if (cpu_f[i] > RC.fmax) RC.fmax = cpu_f[i]; if (cpu_temp[i] > RC.tmax) RC.tmax = cpu_temp[i]; }
    if (RC.fmin == 1 << 30) RC.fmin = 0;
    RC.fteto = le_num("/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq", 0) / 1000;
    /* "limitou": sob carga a frequência ficou abaixo de 90% do teto depois do 1º segundo (o governador sobe em ~0,1 s) */
    RC.limitou = 0; for (int i = 3; i < cpu_n - 1; i++) if (RC.fteto && cpu_f[i] > 0 && cpu_f[i] < RC.fteto * 0.9) RC.limitou = 1;
    grava_resultados();
}
/* ---- GPU: sobre-gpu em tela cheia; antes e depois, conta as reclamações do lima no log do kernel ---- */
static pid_t gpu_pid; static int gpu_fd = -1; static char gpu_saida[1024]; static int gpu_ns, gpu_lima0, gpu_rodando;
static int conta_lima(void) {   /* -1 = sem acesso ao log (PC sem raiz) */
    int n = klogctl(10, NULL, 0); if (n <= 0) n = 1 << 17;
    char *b = malloc(n + 1); if (!b) return -1;
    int r = klogctl(3, b, n); if (r < 0) { free(b); return -1; }
    b[r] = 0; int c = 0;
    for (char *l = b; l && *l; ) { char *e = strchr(l, '\n'); if (e) *e = 0;
        if (strstr(l, "lima") && (strstr(l, "fault") || strstr(l, "error") || strstr(l, "timeout") || strstr(l, "reset"))) c++;
        l = e ? e + 1 : NULL; }
    free(b); return c;
}
static void gpu_inicia(void) {
    if (gpu_pid) return;
    int pp[2]; if (pipe(pp)) return;
    gpu_lima0 = conta_lima(); gpu_ns = 0; gpu_saida[0] = 0;
    pid_t p = fork();
    if (p == 0) {
        dup2(pp[1], 1); int nul = open("/dev/null", O_RDWR); if (nul >= 0) { dup2(nul, 0); dup2(nul, 2); }
        for (int k = 3; k < 1024; k++) close(k);
        const char *b = getenv("SOBRE_GPU_BIN"); if (!b || !*b) b = "sobre-gpu";
        const char *s = getenv("SOBRE_GPU_SEG"); if (!s || !*s) s = "8";
        execlp(b, b, s, (char *)NULL); _exit(127);
    }
    close(pp[1]); if (p < 0) { close(pp[0]); return; }
    gpu_pid = p; gpu_fd = pp[0]; gpu_rodando = 1; fcntl(gpu_fd, F_SETFL, O_NONBLOCK);
}
static void gpu_le(void) {
    int k = read(gpu_fd, gpu_saida + gpu_ns, sizeof gpu_saida - 1 - gpu_ns);
    if (k > 0) { gpu_ns += k; gpu_saida[gpu_ns] = 0; return; }
    if (k < 0 && errno == EAGAIN) return;
    close(gpu_fd); gpu_fd = -1; int st = 0; waitpid(gpu_pid, &st, 0); gpu_pid = 0; gpu_rodando = 0;
    RG.quando = time(NULL); RG.rc = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st); RG.qps = 0; RG.quadros = 0; RG.renderer[0] = 0;
    char *r = strstr(gpu_saida, "RENDERER "); if (r) { sscanf(r + 9, "%95[^\n]", RG.renderer); }
    r = strstr(gpu_saida, "RESULTADO "); if (r) { char *q = strstr(r, "quadros="), *f = strstr(r, "qps="); if (q) RG.quadros = atol(q + 8); if (f) RG.qps = atof(f + 4); }
    int l1 = conta_lima(); RG.erros = gpu_lima0 >= 0 && l1 >= 0 ? l1 - gpu_lima0 : -1;
    grava_resultados();
}
/* ---- Toque: 15 alvos pelo X (tela cheia), erro por região; desenhar livre ---- */
enum { M_NADA, M_ALVOS, M_RESULT, M_DESENHO };
static int modo; static int tela_cheia_pedida;
#define NC 5
#define NL 3
#define NA (NC * NL)
static int alvo_i; static double ap_x[NA], ap_y[NA], so_x[NA], so_y[NA]; static double ax_atual, ay_atual; static int pressionado, longe;
static void alvo_xy(int i, double *x, double *y) { int c = i % NC, l = i / NC; double mg = 30; *x = mg + c * (W - 2 * mg) / (NC - 1); *y = mg + l * (H - 2 * mg) / (NL - 1); }
static const char *REG_NOME[] = {N_("Centro"), N_("Borda de cima"), N_("Borda de baixo"), N_("Borda esquerda"), N_("Borda direita"), N_("Cantos")};
static int regiao(int i) { int c = i % NC, l = i / NC;
    if ((c == 0 || c == NC - 1) && (l == 0 || l == NL - 1)) return 5;
    if (l == 0) return 1;
    if (l == NL - 1) return 2;
    if (c == 0) return 3;
    return c == NC - 1 ? 4 : 0; }
static double erro_de(int i) { double x, y; alvo_xy(i, &x, &y); return hypot(ap_x[i] - x, ap_y[i] - y); }
static double reg_media[6]; static int reg_n[6];
static void toque_conclui(void) {
    double soma = 0, mx = 0, der = 0; int pior = 0; memset(reg_media, 0, sizeof reg_media); memset(reg_n, 0, sizeof reg_n);
    for (int i = 0; i < NA; i++) { double e = erro_de(i); soma += e; if (e > mx) { mx = e; pior = i; } der += hypot(so_x[i] - ap_x[i], so_y[i] - ap_y[i]); reg_media[regiao(i)] += e; reg_n[regiao(i)]++; }
    for (int r = 0; r < 6; r++) if (reg_n[r]) reg_media[r] /= reg_n[r];
    RT.quando = time(NULL); RT.media = soma / NA; RT.maxi = mx; RT.deriva = der / NA; snprintf(RT.pior, sizeof RT.pior, "%s", REG_NOME[regiao(pior)]);
    grava_resultados();
    FILE *f = fopen(arq_dados("toque-x.csv"), "w");   /* base do A13 (correção não linear das bordas) */
    if (f) { char rot[16] = "normal"; const char *v = conf_le("tela_rotacao", NULL); if (v) snprintf(rot, sizeof rot, "%s", v);
        fprintf(f, "# sobre 3.0: toque pelo X (o que os apps recebem), tela %dx%d, rotação %s, %ld\n", W, H, rot, (long)RT.quando);
        fprintf(f, "alvo_x,alvo_y,aperto_x,aperto_y,solta_x,solta_y,regiao\n");
        for (int i = 0; i < NA; i++) { double x, y; alvo_xy(i, &x, &y); fprintf(f, "%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%d\n", x, y, ap_x[i], ap_y[i], so_x[i], so_y[i], regiao(i)); }
        fclose(f); }
    modo = M_RESULT;
}
#define NPT 6000
static short pt_x[NPT], pt_y[NPT]; static int npt, ntracos;   /* x = -1: começo de traço */
static const char *COR_DEDO = "#e0533d";
static void tela_cheia(int sim) {
    if (!d) return;
    XEvent e = {0}; e.xclient.type = ClientMessage; e.xclient.window = win;
    e.xclient.message_type = XInternAtom(d, "_NET_WM_STATE", False); e.xclient.format = 32;
    e.xclient.data.l[0] = sim ? 1 : 0; e.xclient.data.l[1] = XInternAtom(d, "_NET_WM_STATE_FULLSCREEN", False);
    XSendEvent(d, DefaultRootWindow(d), False, SubstructureRedirectMask | SubstructureNotifyMask, &e); XFlush(d);
    tela_cheia_pedida = sim;
}
static void entra_modo(int m) {
    modo = m; alvo_i = 0; pressionado = 0; longe = 0;
    if (m == M_DESENHO) { npt = 0; ntracos = 0; }
    tela_cheia(m != M_NADA);
}
static int tem_cmd(const char *c) { char p[200]; snprintf(p, sizeof p, "/usr/bin/%s", c); return access(p, X_OK) == 0; }

/* ---- desenho da aba Testes ---- */
static void icone_teste(const char *gl, double cx, double cy, const char *cor) {
    est_cor(cr, cor, 1); cairo_arc(cr, cx, cy, 22, 0, 2 * M_PI); cairo_fill(cr); est_glifo(cr, gl, cx, cy, 24, "#ffffff", 1);
}
static void linha_res(double x, double *y, double w, const char *rot, const char *val, const char *cor) {
    est_cor(cr, T.texto2, 1); est_texto(cr, rot, x, *y, 11.5, 0, 0, w * 0.45);
    est_cor(cr, cor ? cor : T.texto, 1); est_texto(cr, val, x + w, *y, 12.5, 1, 2, w * 0.58); *y += 21;
}
static void grafico_cpu(double x, double y, double w, double h) {
    est_cor(cr, T.texto2, T.escuro ? 0.18 : 0.10); est_ret(cr, x, y, w, h, 8); cairo_fill(cr);
    long teto = le_num("/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq", 0) / 1000; if (teto <= 0) teto = 1200;
    int n = cpu_pid ? (int)((cpu_dur + 1) / 0.5) : cpu_n; if (n < 2) n = 2;
    cairo_set_line_width(cr, 2.2);
    est_cor(cr, T.destaque, 1); int prim = 1;
    for (int i = 0; i < cpu_n; i++) { if (cpu_f[i] <= 0) continue; double px = x + 4 + (w - 8) * i / (n - 1), py = y + h - 4 - (h - 8) * cpu_f[i] / (double)teto;
        if (prim) { cairo_move_to(cr, px, py); prim = 0; } else cairo_line_to(cr, px, py); }
    cairo_stroke(cr);
    est_cor(cr, T.perigo, 1); prim = 1;
    for (int i = 0; i < cpu_n; i++) { if (cpu_temp[i] < -900) continue; double px = x + 4 + (w - 8) * i / (n - 1), py = y + h - 4 - (h - 8) * (cpu_temp[i] - 20) / 80.0;
        if (prim) { cairo_move_to(cr, px, py); prim = 0; } else cairo_line_to(cr, px, py); }
    cairo_stroke(cr);
    est_cor(cr, T.destaque, 1); est_texto(cr, _("MHz"), x + 6, y + 14, 10, 1, 0, 0);
    est_cor(cr, T.perigo, 1); est_texto(cr, "°C", x + w - 6, y + 14, 10, 1, 2, 0);
}
static void desenha_testes(void) {
    double m = 8, top = ABA_H + m; int col3 = W >= 640;
    double cw = col3 ? (W - 4 * m) / 3 : W - 2 * m, ch = col3 ? H - top - m : (H - top - 3 * m) / 3;
    char q[64], v[96];
    for (int k = 0; k < 3; k++) {
        double x = col3 ? m + k * (cw + m) : m, y = col3 ? top : top + k * (ch + m);
        est_cartao(cr, x, y, cw, ch, 0);
        const char *tit = k == 0 ? _("Processador") : k == 1 ? "GPU" : _("Toque");
        icone_teste(k == 0 ? "chip" : k == 1 ? "imagem" : "mao", x + 34, y + 34, k == 0 ? T.destaque : k == 1 ? "#8b5cf6" : "#16a394");
        est_cor(cr, T.texto, 1); est_texto(cr, tit, x + 66, y + 30, 15, 1, 0, cw - 76);
        time_t qd = k == 0 ? RC.quando : k == 1 ? RG.quando : RT.quando; quando_txt(qd, q, sizeof q);
        est_cor(cr, T.texto2, 1); est_texto(cr, q, x + 66, y + 49, 11, 0, 0, cw - 76);
        double ly = y + (col3 ? 82 : 76), lw = col3 ? cw - 28 : cw * 0.5 - 20, lx = x + 14;
        double bh = 50, by = y + ch - bh - 12, bx = col3 ? x + 12 : x + cw * 0.5 + 6, bw = col3 ? cw - 24 : cw * 0.5 - 18;
        if (!col3) { by = y + ch - bh - 12; }
        if (k == 0) {
            if (cpu_pid) {
                double p = (agora_r() - cpu_t0) / cpu_dur; if (p > 1) p = 1;
                snprintf(v, sizeof v, _("Carga: %.0f%%"), p * 100); est_cor(cr, T.texto, 1); est_texto(cr, v, lx, ly, 13, 1, 0, lw); ly += 10;
                grafico_cpu(lx, ly, lw, col3 ? 110 : ch - 120); ly += (col3 ? 110 : ch - 120) + 20;
                if (cpu_n) { snprintf(v, sizeof v, "%ld MHz", cpu_f[cpu_n - 1]); linha_res(lx, &ly, lw, _("Agora"), v, NULL);
                    if (cpu_temp[cpu_n - 1] > -900) { snprintf(v, sizeof v, "%s °C", idioma_dec(cpu_temp[cpu_n - 1], 1)); linha_res(lx, &ly, lw, _("Temperatura"), v, NULL); } }
            } else if (RC.quando) {
                snprintf(v, sizeof v, "%s", idioma_dec(RC.pontos, 0)); linha_res(lx, &ly, lw, _("Pontos"), v, NULL);
                snprintf(v, sizeof v, "%ld–%ld MHz", RC.fmin, RC.fmax); linha_res(lx, &ly, lw, _("Frequência"), RC.fmax ? v : "—", NULL);
                if (RC.tmax > -900) { snprintf(v, sizeof v, "%s → %s °C", idioma_dec(RC.tini, 0), idioma_dec(RC.tmax, 0)); linha_res(lx, &ly, lw, _("Temperatura"), v, RC.tmax >= 75 ? T.perigo : NULL); }
                linha_res(lx, &ly, lw, _("Sob carga"), RC.fmax == 0 ? _("sem dados de frequência") : RC.limitou ? _("limitou a frequência") : _("ficou no máximo"), RC.limitou ? T.perigo : T.ok);
                if (col3 && cpu_n > 1) grafico_cpu(lx, ly - 6, lw, by - ly - 4);
            } else { est_cor(cr, T.texto2, 1); est_texto(cr, _("10 s de carga: pontos, frequência e temperatura."), lx, ly, 11.5, 0, 0, lw); }
            if (!cpu_pid && !gpu_rodando) { est_pilula(cr, bx, by, bw, bh, RC.quando ? _("Testar de novo") : _("Testar (10 s)"), T.destaque, 0, 14); zona(bx, by, bw, bh, 201); }
            else if (cpu_pid) est_pilula(cr, bx, by, bw, bh, _("Testando…"), T.texto2, 1, 14);
        } else if (k == 1) {
            if (gpu_rodando) { est_cor(cr, T.texto, 1); est_texto(cr, _("Testando a GPU…"), lx, ly, 13, 1, 0, lw); }
            else if (RG.quando) {
                if (RG.rc == 0 || RG.rc == 3) {
                    snprintf(v, sizeof v, _("%s q/s"), idioma_dec(RG.qps, 1)); linha_res(lx, &ly, lw, _("Velocidade"), v, NULL);
                    snprintf(v, sizeof v, "%ld", RG.quadros); linha_res(lx, &ly, lw, _("Quadros"), v, NULL);
                    linha_res(lx, &ly, lw, _("Driver"), RG.renderer[0] ? RG.renderer : "?", NULL);
                    linha_res(lx, &ly, lw, _("Erros do lima"), RG.erros < 0 ? _("sem acesso ao log") : RG.erros ? _("houve erros") : _("nenhum"), RG.erros > 0 ? T.perigo : RG.erros == 0 ? T.ok : NULL);
                    if (RG.rc == 3) linha_res(lx, &ly, lw, _("Situação"), _("interrompido"), NULL);
                } else { snprintf(v, sizeof v, _("não rodou (código %d)"), RG.rc); linha_res(lx, &ly, lw, _("Situação"), v, T.perigo); }
            } else { est_cor(cr, T.texto2, 1); est_texto(cr, _("8 s em tela cheia; tocar encerra."), lx, ly, 11.5, 0, 0, lw); }
            if (!cpu_pid && !gpu_rodando) { est_pilula(cr, bx, by, bw, bh, RG.quando ? _("Testar de novo") : _("Testar (8 s)"), "#8b5cf6", 0, 14); zona(bx, by, bw, bh, 202); }
        } else {
            if (RT.quando) {
                snprintf(v, sizeof v, "%s px", idioma_dec(RT.media, 1)); linha_res(lx, &ly, lw, _("Erro médio"), v, RT.media >= 12 ? T.perigo : RT.media >= 6 ? "#d9a21b" : T.ok);
                snprintf(v, sizeof v, "%s px", idioma_dec(RT.maxi, 0)); linha_res(lx, &ly, lw, _("Pior"), v, NULL);
                linha_res(lx, &ly, lw, _("Pior região"), _(RT.pior), NULL);
                snprintf(v, sizeof v, "%s px", idioma_dec(RT.deriva, 1)); linha_res(lx, &ly, lw, _("Deriva ao soltar"), v, NULL);
            } else { est_cor(cr, T.texto2, 1); est_texto(cr, _("15 alvos: erro por região; desenhar livre."), lx, ly, 11.5, 0, 0, lw); }
            int cal = tem_cmd("teste-toque");
            if (!cpu_pid && !gpu_rodando) {
                double b2 = (bw - 8) / 2, by2 = cal && col3 ? by - bh - 8 : by;
                est_pilula(cr, bx, by2, b2, bh, _("Alvos"), "#16a394", 0, 14); zona(bx, by2, b2, bh, 203);
                est_pilula(cr, bx + b2 + 8, by2, b2, bh, _("Desenhar"), "#16a394", 1, 14); zona(bx + b2 + 8, by2, b2, bh, 204);
                if (cal && col3) { est_pilula(cr, bx, by, bw, bh, _("Calibrar…"), T.texto2, 1, 14); zona(bx, by, bw, bh, 205); }
            }
        }
    }
}
static void desenha_toque(void) {
    est_cor(cr, T.escuro ? "#0e151d" : "#f4f8fc", 1); cairo_paint(cr);
    if (modo == M_DESENHO) {
        cairo_set_line_width(cr, 5); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND); est_cor(cr, COR_DEDO, 1);
        for (int i = 0; i < npt; i++) { if (pt_x[i] < 0) continue; if (i == 0 || pt_x[i - 1] < 0) { cairo_move_to(cr, pt_x[i], pt_y[i]); cairo_line_to(cr, pt_x[i] + 0.1, pt_y[i]); } else cairo_line_to(cr, pt_x[i], pt_y[i]); }
        cairo_stroke(cr);
        est_cor(cr, T.texto2, 0.8); est_texto(cr, _("Desenhe com o dedo"), W / 2.0, H / 2.0, 15, 0, 1, W - 40);
        est_pilula(cr, W - 2 * 112 - 16, 10, 108, 48, _("Limpar"), T.destaque, 1, 14); zona(W - 2 * 112 - 16, 10, 108, 48, 211);
        est_pilula(cr, W - 112 - 8, 10, 108, 48, _("Voltar"), T.texto2, 0, 14); zona(W - 112 - 8, 10, 108, 48, 210);
        return;
    }
    if (modo == M_ALVOS) {
        for (int i = 0; i < NA; i++) { double x, y; alvo_xy(i, &x, &y);
            if (i < alvo_i) { est_cor(cr, T.ok, 0.5); cairo_arc(cr, x, y, 6, 0, 2 * M_PI); cairo_fill(cr); continue; }
            if (i > alvo_i) { est_cor(cr, T.texto2, 0.25); cairo_arc(cr, x, y, 5, 0, 2 * M_PI); cairo_fill(cr); continue; }
            est_cor(cr, T.destaque, 0.18); cairo_arc(cr, x, y, 26, 0, 2 * M_PI); cairo_fill(cr);
            est_cor(cr, T.destaque, 1); cairo_set_line_width(cr, 2.5); cairo_arc(cr, x, y, 18, 0, 2 * M_PI); cairo_stroke(cr);
            cairo_move_to(cr, x - 28, y); cairo_line_to(cr, x + 28, y); cairo_move_to(cr, x, y - 28); cairo_line_to(cr, x, y + 28); cairo_set_line_width(cr, 1.5); cairo_stroke(cr);
            ax_atual = x; ay_atual = y; }
        char t[120]; snprintf(t, sizeof t, _("Toque no centro do alvo azul (%d de %d)"), alvo_i + 1, NA);
        est_cor(cr, T.texto, 1); est_texto(cr, t, W / 2.0, H / 2.0 - 64, 16, 1, 1, W - 160);
        est_cor(cr, longe ? T.perigo : T.texto2, 1); est_texto(cr, longe ? _("Longe demais do alvo: toque de novo, no centro.") : _("Toque e solte; o erro de cada região aparece no fim."), W / 2.0, H / 2.0 - 40, 12.5, 0, 1, W - 160);
        double bw = 120; est_pilula(cr, W / 2.0 - bw / 2, H / 2.0 + 44, bw, 48, _("Sair"), T.texto2, 1, 14); zona(W / 2.0 - bw / 2, H / 2.0 + 44, bw, 48, 210);
        return;
    }
    /* resultado: mapa com os erros (setas ×3) e o resumo por região */
    for (int i = 0; i < NA; i++) { double x, y; alvo_xy(i, &x, &y); double e = erro_de(i);
        const char *c = e >= 12 ? T.perigo : e >= 6 ? "#d9a21b" : T.ok;
        est_cor(cr, c, 0.25); cairo_arc(cr, x, y, 14, 0, 2 * M_PI); cairo_fill(cr);
        est_cor(cr, c, 1); cairo_arc(cr, x, y, 4, 0, 2 * M_PI); cairo_fill(cr);
        cairo_set_line_width(cr, 2.2); cairo_move_to(cr, x, y); cairo_line_to(cr, x + (ap_x[i] - x) * 3, y + (ap_y[i] - y) * 3); cairo_stroke(cr); }
    double cw = W < 600 ? W - 90 : 430, chh = 250, cx = (W - cw) / 2, cy = (H - chh) / 2;
    est_cartao(cr, cx, cy, cw, chh, 0);
    char t[120]; snprintf(t, sizeof t, _("Erro médio %s px · pior %s px"), idioma_dec(RT.media, 1), idioma_dec(RT.maxi, 0));
    est_cor(cr, T.texto, 1); est_texto(cr, t, cx + 16, cy + 30, 15, 1, 0, cw - 32);
    double y = cy + 56;
    for (int r = 0; r < 6; r++) { if (!reg_n[r]) continue; char v[32]; snprintf(v, sizeof v, "%s px", idioma_dec(reg_media[r], 1));
        linha_res(cx + 16, &y, cw - 32, _(REG_NOME[r]), v, reg_media[r] >= 12 ? T.perigo : reg_media[r] >= 6 ? "#d9a21b" : T.ok); }
    snprintf(t, sizeof t, _("Deriva ao soltar: %s px · setas = erro ×3"), idioma_dec(RT.deriva, 1)); est_cor(cr, T.texto2, 1); est_texto(cr, t, cx + 16, y + 2, 11, 0, 0, cw - 32);
    double bw = (cw - 3 * 12) / 2, by = cy + chh - 58;
    est_pilula(cr, cx + 12, by, bw, 46, _("Repetir"), "#16a394", 1, 14); zona(cx + 12, by, bw, 46, 212);
    est_pilula(cr, cx + 24 + bw, by, bw, 46, _("Voltar"), T.texto2, 0, 14); zona(cx + 24 + bw, by, bw, 46, 210);
}
static void publica(void) {   /* estado para o sobre-teste (só com SOBRE_ESTADO) */
    if (!tu_estado_abre("SOBRE_ESTADO")) return;
    FILE *f = tu_est_f; int ox = 0, oy = 0;
    if (d) { Window fw; XTranslateCoordinates(d, win, DefaultRootWindow(d), 0, 0, &ox, &oy, &fw); }
    fprintf(f, "W=%d\nH=%d\norigem=%d %d\naba=%d\nmodo=%s\n", W, H, ox, oy, aba, modo == M_ALVOS ? "alvos" : modo == M_RESULT ? "resultado" : modo == M_DESENHO ? "desenho" : "nada");
    fprintf(f, "cpu_estado=%s\ncpu_pontos=%.1f\ncpu_fmin=%ld\ncpu_fmax=%ld\ncpu_tmax=%.1f\ncpu_amostras=%d\ncpu_limitou=%d\n", cpu_pid ? "rodando" : RC.quando ? "fim" : "nunca", RC.pontos, RC.fmin, RC.fmax, RC.tmax, cpu_n, RC.limitou);
    fprintf(f, "gpu_estado=%s\ngpu_pid=%d\ngpu_qps=%.1f\ngpu_quadros=%ld\ngpu_rc=%d\ngpu_erros=%d\ngpu_renderer=%s\n", gpu_rodando ? "rodando" : RG.quando ? "fim" : "nunca", (int)gpu_pid, RG.qps, RG.quadros, RG.rc, RG.erros, RG.renderer);
    fprintf(f, "alvo_i=%d\nalvo=%.0f %.0f\ntoque_media=%.2f\ntoque_maxi=%.1f\ntoque_quando=%ld\npontos=%d\ntracos=%d\ntela_cheia=%d\n", alvo_i, ax_atual + ox, ay_atual + oy, RT.media, RT.maxi, (long)RT.quando, npt - ntracos, ntracos, tela_cheia_pedida);
    tu_estado_fecha();
}
static void desenha(void) {
    cairo_push_group(cr); tema_carrega(); est_fundo(cr, W, H); zonas_limpa();
    if (modo != M_NADA) { desenha_toque(); goto fim; }
    desenha_abas();
    if (aba == ABA_TESTES) { desenha_testes(); goto fim; }
    if (aba) { desenha_lista(); goto fim; }
    {
    double m = 8, top = ABA_H + m, cw = (W - 3 * m) / 2, ch = (H - top - 3 * m) / 3;
    for (int i = 0; i < 6; i++) {
        double x = m + (i % 2) * (cw + m), y = top + (i / 2) * (ch + m); Cartao *c = &C[i];
        est_cartao(cr, x, y, cw, ch, 0);
        double k = EST_FONTE > 1 ? EST_FONTE : 1;   /* F6: acima de 100% as linhas crescem; as que não cabem ficam para a aba (toque no cartão) */
        est_cor(cr, T.destaque, 1); est_texto(cr, _(TIT[i]), x + 12, y + 21 * k, 14, 1, 0, cw * 0.5);
        if (c->cor_barra) {   /* barra de uso ao lado do título */
            double bx = x + cw * 0.52, bw = cw * 0.48 - 12;
            est_cor(cr, T.texto2, 0.2); est_ret(cr, bx, y + 11, bw, 9, 4.5); cairo_fill(cr);
            est_cor(cr, c->cor_barra, 1); est_ret(cr, bx, y + 11, bw * c->barra, 9, 4.5); cairo_fill(cr);
        }
        double ly = y + 38 + 25 * (k - 1), lh = (ch - 44 - 25 * (k - 1)) / (c->n > 5 ? c->n : 5), rw = 92 * k;
        if (rw > cw * 0.42) rw = cw * 0.42;
        int nl = c->n; if (k > 1 && lh < 15 * k) { lh = 15 * k; nl = (int)((y + ch - 6 - ly) / lh) + 1; if (nl > c->n) nl = c->n; if (nl < 1) nl = 1; }
        for (int j = 0; j < nl; j++) {
            est_cor(cr, T.texto2, 1); est_texto(cr, c->rot[j], x + 12, ly + j * lh, 11.5, 0, 0, rw);
            est_cor(cr, T.texto, 1); est_texto(cr, c->val[j], x + 16 + rw, ly + j * lh, 12, 1, 0, cw - rw - 26);
        }
        static const int ABA_DO_CARTAO[6] = {1, 3, 5, 7, 2, 8};
        zona(x, y, cw, ch, 100 + ABA_DO_CARTAO[i]);
    }
    }
fim:
    cairo_pop_group_to_source(cr); cairo_paint(cr); cairo_surface_flush(sup); if (d) XFlush(d);
    publica();
}
static volatile sig_atomic_t sair;
static void ao_sinal(int s) { (void)s; sair = 1; }
static void toque_zona(int z) {
    if (z >= 0 && z < NABAS) { aba = z; coleta(); coleta_aba(); return; }
    if (z >= 100 && z < 100 + NABAS) { aba = z - 100; coleta(); coleta_aba(); return; }
    switch (z) {
    case 201: if (!cpu_pid && !gpu_rodando) cpu_inicia(); break;
    case 202: if (!cpu_pid && !gpu_rodando) gpu_inicia(); break;
    case 203: entra_modo(M_ALVOS); break;
    case 204: entra_modo(M_DESENHO); break;
    case 205: est_executa("teste-toque"); break;
    case 210: entra_modo(M_NADA); break;
    case 211: npt = 0; ntracos = 0; break;
    case 212: entra_modo(M_ALVOS); break;
    }
}
int main(void) {
    EST_TEXTO_RESPONSIVO = 1;   /* F6 (24/12): rótulos com limite abreviam/"…" em vez de encolher (docs/36 §18) */
    { const char *dd = getenv("SOBRE_DADOS"), *h = getenv("HOME");
      if (dd && *dd) snprintf(DADOS, sizeof DADOS, "%s", dd); else snprintf(DADOS, sizeof DADOS, "%s/.estacao", h && *h ? h : "/root"); }
    if (getenv("SOBRE_CPU_SEG")) { cpu_dur = atof(getenv("SOBRE_CPU_SEG")); if (cpu_dur < 1 || cpu_dur > 60) cpu_dur = 10; }
    if (getenv("SOBRE_PNG")) {   /* prévia sem X (notebook): os dados vêm do /proc da máquina que roda */
        tema_carrega(); idioma_inicia("sobre");
        if (getenv("SOBRE_W")) W = atoi(getenv("SOBRE_W"));
        if (getenv("SOBRE_H")) H = atoi(getenv("SOBRE_H"));
        sup = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H); cr = cairo_create(sup);
        if (getenv("SOBRE_ABA")) aba = atoi(getenv("SOBRE_ABA"));
        le_resultados();
        if (getenv("SOBRE_EXEMPLO")) {   /* prévia com resultados de exemplo */
            RG.quando = RC.quando = RT.quando = time(NULL) - 300; RG.qps = 41.3; RG.quadros = 330; RG.erros = 0; snprintf(RG.renderer, sizeof RG.renderer, "Mali400");
            RC.pontos = 2440; RC.fmin = 1008; RC.fmax = 1008; RC.fteto = 1008; RC.tini = 41; RC.tmax = 48; RT.media = 4.2; RT.maxi = 14; RT.deriva = 3.1; snprintf(RT.pior, sizeof RT.pior, "Borda de baixo");
            for (cpu_n = 0; cpu_n < 21; cpu_n++) { cpu_f[cpu_n] = cpu_n < 1 ? 432 : 1008; cpu_temp[cpu_n] = 41 + cpu_n * 0.35; }
        }
        int md = getenv("SOBRE_MODO") ? atoi(getenv("SOBRE_MODO")) : 0;
        if (md == 1) { modo = M_ALVOS; alvo_i = 6; }
        if (md == 2) { modo = M_RESULT; for (int i = 0; i < NA; i++) { double x, y; alvo_xy(i, &x, &y); ap_x[i] = x + (i % 3) * 2; ap_y[i] = y + (i / NC == 2 ? 9 + i % 4 : 2); so_x[i] = ap_x[i]; so_y[i] = ap_y[i] + 3; } toque_conclui(); RT.quando = 0; }
        if (md == 3) { modo = M_DESENHO; for (int i = 0; i < 60; i++) { pt_x[npt] = 100 + i * 8; pt_y[npt++] = 240 + 60 * sin(i / 6.0); } ntracos = 1; }
        carga_cpu(); double x1, x2, x3; unsigned long long x4; taxas(&x1, &x2, &x3, &x4); usleep(300000); coleta(); coleta_aba(); desenha(); cairo_surface_write_to_png(sup, getenv("SOBRE_PNG")); return 0;
    }
    if (!(d = XOpenDisplay(NULL))) return 1;
    tema_carrega(); idioma_inicia("sobre");
    if (est_ja_aberto(d, "sobre")) return 0;
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = ao_sinal; sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL); sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    le_resultados();
    scr = DefaultScreen(d); W = DisplayWidth(d, scr); H = DisplayHeight(d, scr);
    win = XCreateSimpleWindow(d, RootWindow(d, scr), 0, 0, W, H, 0, 0, BlackPixel(d, scr));
    est_janela_app(d, win, _("Sobre o tablet"), "sobre");
    XSelectInput(d, win, ExposureMask | StructureNotifyMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | Button1MotionMask);
    XMapRaised(d, win);
    sup = cairo_xlib_surface_create(d, win, DefaultVisual(d, scr), W, H); cr = cairo_create(sup);
    carga_cpu(); coleta();
    XEvent e; int alvo = -1; double ult_coleta = 0;
    while (!sair) {
        while (!XPending(d) && !sair) {
            fd_set fs; FD_ZERO(&fs); int xf = ConnectionNumber(d), mx = xf; FD_SET(xf, &fs);
            if (cpu_fd >= 0) { FD_SET(cpu_fd, &fs); if (cpu_fd > mx) mx = cpu_fd; }
            if (gpu_fd >= 0) { FD_SET(gpu_fd, &fs); if (gpu_fd > mx) mx = gpu_fd; }
            /* carga da CPU: amostra a cada 0,5 s; aba Testes parada ou teste de toque: nada a coletar (sem custo em repouso) */
            int parado = (aba == ABA_TESTES || modo != M_NADA) && !cpu_pid;
            struct timeval tv = {cpu_pid ? 0 : parado ? 60 : 1, cpu_pid ? 500000 : 0};
            int r = select(mx + 1, &fs, NULL, NULL, &tv);
            if (r < 0) continue;
            if (gpu_fd >= 0 && FD_ISSET(gpu_fd, &fs)) { gpu_le(); if (!gpu_rodando) { coleta(); desenha(); } }
            if (cpu_fd >= 0 && FD_ISSET(cpu_fd, &fs)) { cpu_fim(); desenha(); }
            if (cpu_pid && agora_r() - cpu_ult >= 0.45) { cpu_amostra(); desenha(); }
            if (r == 0 && !cpu_pid && !parado && agora_r() - ult_coleta >= 0.9) {
                tema_carrega();
                if (idioma_confere()) est_janela_app(d, win, _("Sobre o tablet"), "sobre");   /* trocou o idioma: título novo */
                coleta(); coleta_aba(); desenha(); ult_coleta = agora_r();
            }
        }
        if (sair) break;
        XNextEvent(d, &e);
        if (est_pediu_fechar(&e)) break;
        if (e.type == Expose && e.xexpose.count == 0) desenha();
        else if (e.type == ConfigureNotify && (e.xconfigure.width != W || e.xconfigure.height != H)) {
            W = e.xconfigure.width; H = e.xconfigure.height; cairo_xlib_surface_set_size(sup, W, H); desenha();
        } else if (e.type == ConfigureNotify) publica();
        else if (e.type == KeyPress && XLookupKeysym(&e.xkey, 0) == XK_Escape) {
            if (modo != M_NADA) entra_modo(M_NADA); else if (aba) aba = 0; else break;
            desenha();
        } else if (e.type == MotionNotify && modo == M_DESENHO && pressionado) {
            while (XCheckTypedWindowEvent(d, win, MotionNotify, &e)) {}   /* junta os movimentos */
            if (npt < NPT) { int x = e.xmotion.x, y = e.xmotion.y;
                if (npt > 0 && pt_x[npt - 1] >= 0) { cairo_set_line_width(cr, 5); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); est_cor(cr, COR_DEDO, 1);
                    cairo_move_to(cr, pt_x[npt - 1], pt_y[npt - 1]); cairo_line_to(cr, x, y); cairo_stroke(cr); cairo_surface_flush(sup); XFlush(d); }
                pt_x[npt] = x; pt_y[npt++] = y; }
        } else if (e.type == ButtonPress && e.xbutton.button == 1) {
            alvo = zona_em(e.xbutton.x, e.xbutton.y);
            if (modo == M_ALVOS && alvo < 0) { pressionado = 1; ap_x[alvo_i] = e.xbutton.x; ap_y[alvo_i] = e.xbutton.y; continue; }
            if (modo == M_DESENHO && alvo < 0) { pressionado = 1; if (npt + 2 < NPT) { pt_x[npt] = -1; pt_y[npt++] = -1; ntracos++; pt_x[npt] = e.xbutton.x; pt_y[npt++] = e.xbutton.y; }
                cairo_set_line_width(cr, 5); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); est_cor(cr, COR_DEDO, 1); cairo_move_to(cr, e.xbutton.x, e.xbutton.y); cairo_line_to(cr, e.xbutton.x + 0.1, e.xbutton.y); cairo_stroke(cr); cairo_surface_flush(sup); XFlush(d);
                continue; }
            est_realca(cr, sup, e.xbutton.x, e.xbutton.y); XFlush(d);
        } else if (e.type == ButtonRelease && e.xbutton.button == 1) {   /* vale ao soltar, na mesma zona */
            if (modo == M_ALVOS && pressionado) {
                pressionado = 0; so_x[alvo_i] = e.xbutton.x; so_y[alvo_i] = e.xbutton.y;
                if (erro_de(alvo_i) > 90) longe = 1;   /* não era para este alvo: repete */
                else { longe = 0; if (++alvo_i >= NA) toque_conclui(); }
                desenha(); continue;
            }
            if (modo == M_DESENHO && pressionado) { pressionado = 0; publica(); continue; }
            int z = zona_em(e.xbutton.x, e.xbutton.y);
            if (z >= 0 && z == alvo) toque_zona(z);
            alvo = -1; desenha();
        }
    }
    /* saída: os testes em andamento terminam direito (a GPU desmonta o GL ao receber SIGTERM) */
    if (gpu_pid) { kill(gpu_pid, SIGTERM); for (int i = 0; i < 40 && waitpid(gpu_pid, NULL, WNOHANG) == 0; i++) usleep(50000); }
    if (cpu_pid) { kill(cpu_pid, SIGKILL); waitpid(cpu_pid, NULL, 0); }
    return 0;
}
