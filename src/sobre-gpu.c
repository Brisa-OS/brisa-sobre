/*
 * sobre-gpu (23/12/2026, A6 do docs/28): teste curto da GPU (Mali-400 pelo lima) para o "Sobre o tablet" 3.0 (aba Testes).
 * Tela cheia, EGL + OpenGL ES 2 direto no X (sem SDL), sem vsync: fundo com degradê calculado no shader (enche a tela:
 * mede a taxa de preenchimento), três engrenagens girando (vértices) e a barra de progresso. Dura N segundos
 * (padrão 8; "sobre-gpu 5"); tocar na tela ou SIGTERM encerram antes.
 * Saída (o Sobre lê): "RENDERER <nome>" e "RESULTADO quadros=Q segundos=S qps=F pior_ms=M".
 * REGRA DE GPU (docs/30, 20/12): sai SEMPRE desmontando o GL (glFinish, apaga buffers/programa, solta o contexto,
 * destrói superfície e contexto, eglTerminate, destrói a janela) — também no SIGTERM. Sair seco trava o lima no
 * próximo app GL (ppmmu0 page fault). Código de saída: 0 ok, 2 sem EGL/GLES, 3 interrompido por sinal.
 */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

static volatile sig_atomic_t parar;
static void ao_sinal(int s) { (void)s; parar = 1; }
static double agora(void) { struct timeval t; gettimeofday(&t, NULL); return t.tv_sec + t.tv_usec / 1e6; }

static const char *VS =
    "attribute vec2 p; uniform vec2 c; uniform float a; uniform vec2 esc;\n"
    "void main() { float s = sin(a), k = cos(a); vec2 q = vec2(p.x * k - p.y * s, p.x * s + p.y * k);\n"
    "  gl_Position = vec4((q * esc) + c, 0.0, 1.0); }\n";
static const char *FS =
    "precision mediump float; uniform vec4 cor; uniform float t; uniform vec2 tam; uniform int fundo;\n"
    "void main() { if (fundo == 1) { vec2 u = gl_FragCoord.xy / tam;\n"
    "    gl_FragColor = vec4(0.10 + 0.10 * sin(u.x * 6.0 + t), 0.18 + 0.12 * sin(u.y * 5.0 + t * 1.3), 0.32 + 0.10 * cos((u.x + u.y) * 4.0 - t), 1.0); }\n"
    "  else gl_FragColor = cor; }\n";

static GLuint compila(GLenum tipo, const char *src) {
    GLuint s = glCreateShader(tipo); glShaderSource(s, 1, &src, NULL); glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char l[512]; glGetShaderInfoLog(s, sizeof l, NULL, l); fprintf(stderr, "shader: %s\n", l); }
    return s;
}
/* engrenagem: n dentes, triângulos soltos (raio interno 0,5, externo 0,85, dente 1,0) */
static int engrenagem(float *v, int dentes) {
    int k = 0; double passo = 2 * M_PI / dentes;
    for (int i = 0; i < dentes; i++) {
        double a0 = i * passo, a1 = a0 + passo, am = a0 + passo / 2, ad0 = a0 + passo * 0.15, ad1 = a0 + passo * 0.45;
        double ri = 0.30, re = 0.80, rd = 1.0;
        float P[][2] = {{ri * cos(a0), ri * sin(a0)}, {re * cos(a0), re * sin(a0)}, {re * cos(a1), re * sin(a1)},
                        {ri * cos(a0), ri * sin(a0)}, {re * cos(a1), re * sin(a1)}, {ri * cos(a1), ri * sin(a1)},
                        {re * cos(ad0), re * sin(ad0)}, {rd * cos(ad0 + 0.03), rd * sin(ad0 + 0.03)}, {rd * cos(ad1 - 0.03), rd * sin(ad1 - 0.03)},
                        {re * cos(ad0), re * sin(ad0)}, {rd * cos(ad1 - 0.03), rd * sin(ad1 - 0.03)}, {re * cos(ad1), re * sin(ad1)}};
        (void)am;
        for (int j = 0; j < 12; j++) { v[k++] = P[j][0]; v[k++] = P[j][1]; }
    }
    return k / 2;
}
int main(int argc, char **argv) {
    double dur = argc > 1 ? atof(argv[1]) : 8; if (dur <= 0 || dur > 120) dur = 8;
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = ao_sinal; sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL); sigaction(SIGHUP, &sa, NULL);
    Display *d = XOpenDisplay(NULL); if (!d) { fprintf(stderr, "sem DISPLAY\n"); return 2; }
    int scr = DefaultScreen(d), W = DisplayWidth(d, scr), H = DisplayHeight(d, scr);
    if (getenv("SOBRE_GPU_JANELA")) { W = 320; H = 200; }   /* teste no PC sem WM: janela pequena */
    Window win = XCreateSimpleWindow(d, RootWindow(d, scr), 0, 0, W, H, 0, 0, BlackPixel(d, scr));
    XStoreName(d, win, "Teste de GPU"); XClassHint ch = {"sobre-gpu", "sobre-gpu"}; XSetClassHint(d, win, &ch);
    Atom del = XInternAtom(d, "WM_DELETE_WINDOW", False); XSetWMProtocols(d, win, &del, 1);
    Atom est = XInternAtom(d, "_NET_WM_STATE", False), cheia = XInternAtom(d, "_NET_WM_STATE_FULLSCREEN", False);
    XChangeProperty(d, win, est, 4 /* XA_ATOM */, 32, PropModeReplace, (unsigned char *)&cheia, 1);
    XSelectInput(d, win, ButtonPressMask | StructureNotifyMask | ExposureMask);
    XMapRaised(d, win); XFlush(d);

    EGLDisplay ed = eglGetDisplay((EGLNativeDisplayType)d);
    EGLint ma, mi; int rc = 0;
    EGLSurface es = EGL_NO_SURFACE; EGLContext ec = EGL_NO_CONTEXT; GLuint prog = 0, vbo = 0, vs = 0, fs = 0;
    if (ed == EGL_NO_DISPLAY || !eglInitialize(ed, &ma, &mi)) { fprintf(stderr, "EGL indisponível\n"); rc = 2; goto fim_x; }
    eglBindAPI(EGL_OPENGL_ES_API);
    EGLint at[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 5, EGL_GREEN_SIZE, 6, EGL_BLUE_SIZE, 5, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
    EGLConfig cf; EGLint ncf = 0;
    if (!eglChooseConfig(ed, at, &cf, 1, &ncf) || ncf < 1) { fprintf(stderr, "sem configuração EGL\n"); rc = 2; goto fim_egl; }
    es = eglCreateWindowSurface(ed, cf, (EGLNativeWindowType)win, NULL);
    EGLint ca[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    ec = eglCreateContext(ed, cf, EGL_NO_CONTEXT, ca);
    if (es == EGL_NO_SURFACE || ec == EGL_NO_CONTEXT || !eglMakeCurrent(ed, es, es, ec)) { fprintf(stderr, "EGL: superfície/contexto falhou\n"); rc = 2; goto fim_egl; }
    eglSwapInterval(ed, 0);
    printf("RENDERER %s\n", (const char *)glGetString(GL_RENDERER)); fflush(stdout);

    vs = compila(GL_VERTEX_SHADER, VS); fs = compila(GL_FRAGMENT_SHADER, FS);
    prog = glCreateProgram(); glAttachShader(prog, vs); glAttachShader(prog, fs); glBindAttribLocation(prog, 0, "p"); glLinkProgram(prog); glUseProgram(prog);
    static float V[40 * 24 + 64]; int nv = engrenagem(V, 20);
    float Q[] = {-1, -1, 1, -1, -1, 1, 1, 1}; memcpy(V + nv * 2, Q, sizeof Q);   /* quadrado (fundo e barra) depois da engrenagem */
    glGenBuffers(1, &vbo); glBindBuffer(GL_ARRAY_BUFFER, vbo); glBufferData(GL_ARRAY_BUFFER, (nv * 2 + 8) * sizeof(float), V, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
    GLint uc = glGetUniformLocation(prog, "c"), ua = glGetUniformLocation(prog, "a"), ue = glGetUniformLocation(prog, "esc"), ucor = glGetUniformLocation(prog, "cor"),
          ut = glGetUniformLocation(prog, "t"), utam = glGetUniformLocation(prog, "tam"), uf = glGetUniformLocation(prog, "fundo");
    glViewport(0, 0, W, H); glUniform2f(utam, W, H);
    double t0 = agora(), ult = t0, pior = 0; long quadros = 0; double asp = (double)H / W;
    while (!parar && agora() - t0 < dur) {
        while (XPending(d)) { XEvent e; XNextEvent(d, &e);
            if (e.type == ButtonPress || (e.type == ClientMessage && (Atom)e.xclient.data.l[0] == del)) parar = 1;
            else if (e.type == ConfigureNotify && (e.xconfigure.width != W || e.xconfigure.height != H)) { W = e.xconfigure.width; H = e.xconfigure.height; glViewport(0, 0, W, H); glUniform2f(utam, W, H); asp = (double)H / W; } }
        double t = agora() - t0;
        glUniform1f(ut, t); glUniform1i(uf, 1); glUniform2f(uc, 0, 0); glUniform1f(ua, 0); glUniform2f(ue, 1, 1);
        glDrawArrays(GL_TRIANGLE_STRIP, nv, 4);
        glUniform1i(uf, 0);
        static const float CORES[3][4] = {{0.85, 0.25, 0.22, 1}, {0.20, 0.70, 0.35, 1}, {0.25, 0.45, 0.95, 1}};
        static const float POS[3][3] = {{-0.38, -0.05, 0.42}, {0.30, -0.10, 0.30}, {0.06, 0.48, 0.24}};
        for (int g = 0; g < 3; g++) {
            glUniform4fv(ucor, 1, CORES[g]); glUniform2f(uc, POS[g][0], POS[g][1]);
            glUniform1f(ua, (g == 1 ? -2.1 : 1.0) * t * (g == 2 ? 2.0 : 1.0)); glUniform2f(ue, POS[g][2] * asp, POS[g][2]);
            glDrawArrays(GL_TRIANGLES, 0, nv);
        }
        /* barra de progresso embaixo */
        float pr = (float)(t / dur); float cb[4] = {1, 1, 1, 0.9f};
        glUniform4fv(ucor, 1, cb); glUniform1f(ua, 0); glUniform2f(ue, pr, 0.012f); glUniform2f(uc, -1 + pr, -0.97f);
        glDrawArrays(GL_TRIANGLE_STRIP, nv, 4);
        eglSwapBuffers(ed, es); quadros++;
        double ag = agora(); if (quadros > 3 && ag - ult > pior) pior = ag - ult; ult = ag;
    }
    double seg = agora() - t0;
    printf("RESULTADO quadros=%ld segundos=%.2f qps=%.1f pior_ms=%.0f\n", quadros, seg, seg > 0 ? quadros / seg : 0, pior * 1000); fflush(stdout);
    if (parar) rc = 3;
    /* desmonta o GL na ordem (regra de GPU) */
    glFinish();
    glDisableVertexAttribArray(0); glBindBuffer(GL_ARRAY_BUFFER, 0); glDeleteBuffers(1, &vbo);
    glUseProgram(0); glDetachShader(prog, vs); glDetachShader(prog, fs); glDeleteShader(vs); glDeleteShader(fs); glDeleteProgram(prog);
    glFinish();
fim_egl:
    eglMakeCurrent(ed, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (es != EGL_NO_SURFACE) eglDestroySurface(ed, es);
    if (ec != EGL_NO_CONTEXT) eglDestroyContext(ed, ec);
    eglTerminate(ed); eglReleaseThread();
fim_x:
    XDestroyWindow(d, win); XCloseDisplay(d);
    return rc;
}
