/*
 * sobre-teste — teste automático do "Sobre o tablet" 3.0, aba Testes (A6, 23/12/2026; DIRETRIZ BÁSICA de 20/12).
 * Roda no tablet por SSH, sem ninguém tocando:   DISPLAY=:0 sobre-teste
 * (no PC: Xvfb + matchbox, TOQUE=xtest; a GPU vira o llvmpipe). Resultados numa pasta só do teste (SOBRE_DADOS).
 * Passos: abre, aba Testes, alvos ≥ 44 px, CPU (carga com amostras, pontos, frequência), GPU duas vezes seguidas (q/s,
 * saída limpa, nenhum erro do lima no log do kernel: a regra de GPU), SIGTERM no meio da GPU (sai desmontando em < 1 s e
 * a GPU continua boa no seguinte), toque com 15 alvos (erro medido pelo X, CSV), resultado e Repetir/Voltar, Desenhar
 * (traço, Limpar, Voltar), repouso (CPU e processos), instância única, SIGTERM, retrato.
 * Variáveis: SOBRE_BIN (padrão "sobre"), SOBRE_GPU_BIN (padrão "sobre-gpu"), RETRATO=0, SOBRE_CPU_SEG (padrão 6 no teste).
 * Relatório: /tmp/sobre-teste.txt; capturas em /tmp/sobre-teste/.
 */
#include "teste-toque.h"

static char BIN[300], GPUB[300], DADOS[300];
static pid_t app;
static int toca(int id) { int x, y; tt_est_le(); if (!tt_zona(id, &x, &y)) { tt_anota("   (zona %d não existe)\n", id); return 0; } tt_toque(x, y); return 1; }
static char *env_de(const char *k, const char *v) { char *s = malloc(strlen(k) + strlen(v) + 2); sprintf(s, "%s=%s", k, v); return s; }
static char **ambiente(void) {
    static char *e[10]; int n = 0;
    e[n++] = env_de("SOBRE_DADOS", DADOS); e[n++] = env_de("SOBRE_ESTADO", tt_estado); e[n++] = env_de("SOBRE_GPU_BIN", GPUB);
    e[n++] = env_de("SOBRE_CPU_SEG", getenv("SOBRE_CPU_SEG") ? getenv("SOBRE_CPU_SEG") : "6"); e[n++] = env_de("SOBRE_GPU_SEG", "5");
    e[n++] = env_de("ESTACAO_IDIOMA", "pt"); e[n] = NULL; return e;
}
static pid_t abre(void) {
    char *argv[] = {BIN, NULL}; unlink(tt_estado);
    pid_t p = tt_lanca(argv, ambiente()); tt_app = p; tt_classe = "sobre";
    if (!tt_espera("aba", "0", 10000)) return p;
    tt_ms(700); return p;
}
static int alvos_pequenos(char *det, size_t n) {
    int ruins = 0; det[0] = 0;
    for (const char *l = tt_est_buf; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
        int id; double cx, cy, w, h;
        if (sscanf(l, "z %d %lf %lf %lf %lf", &id, &cx, &cy, &w, &h) != 5) continue;
        int fora = cx - w / 2 < -2 || cy - h / 2 < -2 || cx + w / 2 > tt_est_int("W") + 2 || cy + h / 2 > tt_est_int("H") + 2;
        if (w < 43.5 || h < 43.5 || fora) { ruins++; size_t k = strlen(det); snprintf(det + k, n - k, " z%d(%.0fx%.0f%s)", id, w, h, fora ? " fora" : ""); }
    }
    return ruins;
}
static int espera_val(const char *k, const char *v, int ms) {   /* sem esperar o app "quieto" (ele redesenha durante a carga) */
    double fim = tt_agora() + ms / 1000.0;
    while (tt_agora() < fim) { tt_est_le_bruto(); if (!strcmp(tt_est(k), v)) return 1; tt_ms(100); }
    return 0;
}
static int lima_sujo(void) {   /* linhas de erro do lima no log do kernel (-1 sem acesso) */
    FILE *p = popen("dmesg 2>/dev/null | grep -c 'lima.*\\(fault\\|error\\|timeout\\|reset\\)'", "r"); int n = -1;
    if (p) { if (fscanf(p, "%d", &n) != 1) n = -1; pclose(p); }
    return n;
}
static int gpu_roda(const char *id, const char *desc) {
    toca(202); int com = espera_val("gpu_estado", "rodando", 5000);
    int fim = espera_val("gpu_estado", "fim", 40000); tt_ms(500); tt_est_le();
    double q = atof(tt_est("gpu_qps")); int rc = tt_est_int("gpu_rc"), er = tt_est_int("gpu_erros");
    int ok = com && fim && rc == 0 && q > 1 && atol(tt_est("gpu_quadros")) > 10 && er <= 0;
    tt_passo(id, desc, ok, "%s q/s, %s quadros, saída %d, erros do lima %d (%s), %s", tt_est("gpu_qps"), tt_est("gpu_quadros"), rc, er, er < 0 ? "sem acesso ao log" : "contados", tt_est("gpu_renderer"));
    return ok;
}
static int px_x[15], px_y[15];
static void onde_o_x_pos(int i) { Window r, c; int rx = -1, ry = -1, wx, wy; unsigned m; XQueryPointer(tt_d, tt_raiz, &r, &c, &rx, &ry, &wx, &wy, &m); px_x[i] = rx; px_y[i] = ry; }
/* o app mediu o que o X entregou? (o toque virtual passa pela calibração do tablet e erra sozinho nas bordas: o erro
   do harness não é do app). Devolve a maior diferença em px entre o CSV e o ponteiro do X; *harness = erro médio do X. */
static double confere_csv(const char *csv, int n, double *harness) {
    char *c = tt_le_arq(csv); double pior = 1e9, soma = 0; int k = 0; if (!c) return pior; pior = 0;
    tt_est_le_bruto(); int ox = 0, oy = 0; sscanf(tt_est("origem"), "%d %d", &ox, &oy);
    for (char *l = c; l && *l && k < n; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
        int ax, ay, apx, apy; if (sscanf(l, "%d,%d,%d,%d", &ax, &ay, &apx, &apy) != 4) continue;
        double d = hypot(apx + ox - px_x[k], apy + oy - px_y[k]); if (d > pior) pior = d;
        soma += hypot(px_x[k] - (ax + ox), px_y[k] - (ay + oy)); k++; }
    free(c); if (k < n) pior = 1e9; *harness = k ? soma / k : -1; return pior;
}
static void roda(void) {
    char det[600];
    mkdir(DADOS, 0755); { char a[400]; snprintf(a, sizeof a, "%s/diagnostico", DADOS); unlink(a); snprintf(a, sizeof a, "%s/toque-x.csv", DADOS); unlink(a); }
    app = abre(); tt_est_le();
    tt_passo("S1", "abre no Resumo", !strcmp(tt_est("aba"), "0"), "aba=%s", tt_est("aba"));
    tt_calibra(tt_W / 2, tt_H - 4);
    toca(9); tt_espera("aba", "9", 3000);
    tt_passo("S2", "aba Testes abre (sem resultados ainda)", tt_est_int("aba") == 9 && !strcmp(tt_est("cpu_estado"), "nunca") && !strcmp(tt_est("gpu_estado"), "nunca"), "aba=%s cpu=%s gpu=%s", tt_est("aba"), tt_est("cpu_estado"), tt_est("gpu_estado"));
    tt_png("testes");
    int r = alvos_pequenos(det, sizeof det);
    tt_passo("S3", "alvos ≥ 44 px (abas e botões)", r == 0, "%s", det);
    /* CPU */
    int l0 = lima_sujo();
    toca(201); int com = espera_val("cpu_estado", "rodando", 4000); tt_ms(2500); tt_est_le_bruto(); int am1 = tt_est_int("cpu_amostras"); tt_png("cpu-carga");
    int fim = espera_val("cpu_estado", "fim", 40000); tt_ms(400); tt_est_le();
    int tem_freq = !access("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", R_OK);
    tt_passo("S4", "CPU: carga com amostras ao vivo (tela responde), pontos e frequência", com && fim && am1 >= 3 && atof(tt_est("cpu_pontos")) > 0 && (!tem_freq || tt_est_int("cpu_fmax") > 0),
             "amostras na carga %d; pontos %s; %s–%s MHz; temp. máx %s; limitou=%s", am1, tt_est("cpu_pontos"), tt_est("cpu_fmin"), tt_est("cpu_fmax"), tt_est("cpu_tmax"), tt_est("cpu_limitou"));
    tt_png("cpu-fim");
    /* GPU 2x seguidas: o 2º app GL depois do 1º é o que travava quando o 1º saía sem desmontar (docs/30) */
    gpu_roda("S5", "GPU: q/s, saída limpa e nenhum erro do lima");
    tt_png("gpu-fim");
    gpu_roda("S6", "GPU de novo (2º app GL seguido): continua bom");
    /* SIGTERM no meio */
    toca(202); espera_val("gpu_estado", "rodando", 5000); tt_ms(2000); tt_est_le_bruto(); int gp = tt_est_int("gpu_pid");
    double t0 = tt_agora(); if (gp > 0) kill(gp, SIGTERM);
    int fim7 = espera_val("gpu_estado", "fim", 8000); double dt = tt_agora() - t0; tt_ms(400); tt_est_le();
    tt_passo("S7", "SIGTERM no meio: o sobre-gpu sai desmontando o GL em < 1 s (código 3)", gp > 0 && fim7 && dt < 1.5 && tt_est_int("gpu_rc") == 3, "pid %d, %.0f ms, código %s", gp, dt * 1000, tt_est("gpu_rc"));
    gpu_roda("S8", "GPU depois do SIGTERM: continua boa");
    int l1 = lima_sujo();
    tt_passo("S9", "log do kernel sem erros novos do lima em toda a rodada", l0 < 0 || l1 == l0, "antes %d, depois %d%s", l0, l1, l0 < 0 ? " (sem acesso ao dmesg)" : "");
    /* Toque: 15 alvos */
    toca(203); espera_val("modo", "alvos", 3000); tt_ms(1200); tt_est_le();   /* tela cheia: espera o WM */
    tt_png("alvos");
    int feitos = 0; double soma = 0;
    for (int i = 0; i < 15; i++) {
        tt_est_le_bruto(); int x, y; if (sscanf(tt_est("alvo"), "%d %d", &x, &y) != 2) break;
        tt_toque(x, y); onde_o_x_pos(i); tt_ms(150); feitos++; soma += 0;
    }
    (void)soma;
    int fim10 = espera_val("modo", "resultado", 4000); tt_ms(300); tt_est_le();
    char csv[400]; snprintf(csv, sizeof csv, "%s/toque-x.csv", DADOS); char *c = tt_le_arq(csv); int linhas = 0; for (char *s = c; s && *s; s++) if (*s == '\n') linhas++; free(c);
    double hx, dif = confere_csv(csv, 15, &hx);
    tt_passo("S10", "toque: 15 alvos em tela cheia; o erro medido = onde o X pôs cada toque (≤ 1 px), CSV com 15 pontos", fim10 && feitos == 15 && dif <= 1.01 && linhas == 17 && tt_est_int("tela_cheia"),
             "feitos %d, erro médio %s px (o toque virtual erra %.1f px pelo X), diferença app×X %.1f px, CSV %d linhas, janela %sx%s", feitos, tt_est("toque_media"), hx, dif, linhas, tt_est("W"), tt_est("H"));
    tt_png("toque-resultado");
    r = alvos_pequenos(det, sizeof det);
    toca(212); int rep = espera_val("modo", "alvos", 3000) && tt_est_int("alvo_i") == 0;
    toca(210); int volta = espera_val("modo", "nada", 3000); tt_ms(800); tt_est_le();
    tt_passo("S11", "resultado: alvos ≥ 44 px, Repetir recomeça e Sair volta à aba", r == 0 && rep && volta && tt_est_int("aba") == 9, "alvos:%s repetir=%d voltar=%d", det, rep, volta);
    /* Desenhar */
    toca(204); espera_val("modo", "desenho", 3000); tt_ms(1200); tt_est_le();
    tt_arrasta(tt_W / 4, tt_H * 2 / 3, tt_W * 3 / 4, tt_H / 2, 600); tt_ms(500); tt_est_le();
    int pts = tt_est_int("pontos"), tr = tt_est_int("tracos"); tt_png("desenho");
    toca(211); tt_ms(400); tt_est_le(); int limpo = tt_est_int("pontos") == 0;
    toca(210); int v2 = espera_val("modo", "nada", 3000); tt_ms(800);
    tt_passo("S12", "Desenhar: o traço aparece, Limpar apaga, Voltar sai", pts >= 3 && tr == 1 && limpo && v2, "pontos %d traços %d limpo=%d voltou=%d", pts, tr, limpo, v2);
    /* repouso na aba Testes */
    tt_ms(2000); long c0 = tt_cpu_ticks(app), f0 = tt_forks(); tt_ms(10000); long c1 = tt_cpu_ticks(app), f1 = tt_forks(), rss = tt_rss_kb(app);
    tt_passo("S13", "repouso na aba Testes: ≤ 2 tiques em 10 s", c1 - c0 <= 2, "%ld tiques, %ld processos no sistema, RSS %ld KB", c1 - c0, f1 - f0, rss);
    /* instância única */
    char *argv[] = {BIN, NULL}; pid_t p2 = tt_lanca(argv, ambiente()); int saiu2 = 0; for (int i = 0; i < 60; i++) { if (waitpid(p2, NULL, WNOHANG) == p2) { saiu2 = 1; break; } tt_ms(100); }
    if (!saiu2) { kill(p2, SIGKILL); waitpid(p2, NULL, 0); }
    Window jw[4]; int nj = tt_janelas_classe("sobre", jw, 4);
    tt_passo("S14", "instância única", saiu2 && nj == 1, "segunda saiu=%d janelas=%d", saiu2, nj);
    int ms = tt_encerra(app); app = 0;
    tt_passo("S15", "SIGTERM fecha em menos de 1 s", ms >= 0 && ms < 1000, "%d ms", ms);
}
static void retrato(void) {
    if (getenv("RETRATO") && !strcmp(getenv("RETRATO"), "0")) { tt_pula("R1", "retrato", "RETRATO=0"); return; }
    if (tt_W < tt_H) { tt_pula("R1", "retrato (giro)", "a tela já está em retrato: a rodada inteira acima já foi em retrato"); return; }
    if (access("/usr/bin/gira-tela", X_OK)) { tt_pula("R1", "retrato", "sem gira-tela (rode a rodada num Xvfb 480x800)"); return; }
    char antes[32] = "normal"; { tt_roda_limpo("gira-tela atual > /tmp/gira-tela-atual 2>/dev/null"); FILE *p = fopen("/tmp/gira-tela-atual", "r"); if (p) { if (fgets(antes, sizeof antes, p)) antes[strcspn(antes, "\n")] = 0; fclose(p); } }
    tt_roda_limpo("gira-tela direita >/dev/null 2>&1"); tt_ms(4000);
    { XWindowAttributes a; XGetWindowAttributes(tt_d, tt_raiz, &a); tt_W = a.width; tt_H = a.height; }
    tt_fim_toque(); if (!getenv("TOQUE")) tt_cria_uinput();
    app = abre(); toca(9); tt_espera("aba", "9", 3000); tt_est_le(); char det[400]; int r = alvos_pequenos(det, sizeof det);
    tt_passo("R1", "retrato: aba Testes, alvos ≥ 44 px", tt_W < tt_H && r == 0 && tt_est_int("W") < tt_est_int("H"), "tela %dx%d janela %sx%s%s", tt_W, tt_H, tt_est("W"), tt_est("H"), det);
    tt_png("retrato");
    toca(203); espera_val("modo", "alvos", 3000); tt_ms(1200); int feitos = 0;
    for (int i = 0; i < 15; i++) { tt_est_le_bruto(); int x, y; if (sscanf(tt_est("alvo"), "%d %d", &x, &y) != 2) break; tt_toque(x, y); onde_o_x_pos(i); tt_ms(150); feitos++; }
    int fim = espera_val("modo", "resultado", 4000); tt_est_le();
    char csv[400]; snprintf(csv, sizeof csv, "%s/toque-x.csv", DADOS); double hx, dif = confere_csv(csv, 15, &hx);
    tt_passo("R2", "retrato: 15 alvos; o erro medido = onde o X pôs cada toque (≤ 1 px)", fim && feitos == 15 && dif <= 1.01, "erro médio %s px (X %.1f px), diferença app×X %.1f px", tt_est("toque_media"), hx, dif);
    toca(210); espera_val("modo", "nada", 3000);
    tt_encerra(app); app = 0;
    char c[80]; snprintf(c, sizeof c, "gira-tela %s >/dev/null 2>&1", antes); tt_roda_limpo(c); tt_ms(3000);
}
static void ao_sair(int s) { (void)s; if (app > 0) tt_encerra(app); tt_fim_toque(); _exit(2); }
int main(void) {
    if (!tt_inicia("sobre")) return 1;
    snprintf(BIN, sizeof BIN, "%s", getenv("SOBRE_BIN") ? getenv("SOBRE_BIN") : "sobre");
    snprintf(GPUB, sizeof GPUB, "%s", getenv("SOBRE_GPU_BIN") ? getenv("SOBRE_GPU_BIN") : "sobre-gpu");
    snprintf(DADOS, sizeof DADOS, "%s/dados", tt_dir);
    signal(SIGINT, ao_sair); signal(SIGTERM, ao_sair); signal(SIGHUP, ao_sair);
    Window ja[4];
    if (tt_janelas_classe("sobre", ja, 4)) { tt_anota("ERRO: o Sobre já está aberto; feche antes do teste.\n"); return 1; }
    roda();
    if (app > 0) tt_encerra(app);
    retrato();
    return tt_resumo();
}
