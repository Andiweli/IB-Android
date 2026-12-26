// Tegra 3 only: the 3D picture is drawn into a 16 bit picture of its own, whose size follows the load of the graphics chip, and is then enlarged onto
// the screen. Fire and smoke are up to twenty transparent layers over the whole screen; every layer reads and writes the memory, half the bytes are
// half the time. Text and controls come after that and keep the full resolution of the screen. debug.ibl.scale: 0 = automatic, 30 to 100 = fixed
// percentage of width and height, 999 = off.
#pragma once
static GLuint scFB, scTex, scDepth, scSten, scProg;
static int scW, scH;
static GLint scRect;
static bool scOn, scBad;
static float scS = 0.75f;
static int scDone = -1;
static double scT0, scC0, scLast, scBlock, scSum;
static int scN;
static double scCpu() {
    timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1e3 + t.tv_nsec * 1e-6;
}
static bool scMake() {
    if (scFB && scW == g_w && scH == g_h) return true;
    if (scBad) return false;
    GLint tx = 0, rb = 0, fb = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tx);
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &rb);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb);
    if (!scFB) {
        glGenFramebuffers(1, &scFB);
        glGenTextures(1, &scTex);
        glGenRenderbuffers(1, &scDepth);
        glGenRenderbuffers(1, &scSten);
        auto sh = [](GLenum t, const char* s) {
            GLuint h = glCreateShader(t);
            glShaderSource(h, 1, &s, nullptr);
            glCompileShader(h);
            return h;
        };
        scProg = glCreateProgram();
        glAttachShader(
            scProg, sh(GL_VERTEX_SHADER,
                        "attribute vec4 P;uniform vec2 S;varying highp vec2 U;void main(){gl_Position=vec4(P.xy*2.0-1.0,0.0,1.0);U=P.xy*S;}"));
        glAttachShader(
            scProg, sh(GL_FRAGMENT_SHADER,
                        "precision mediump float;varying highp vec2 U;uniform sampler2D T;void main(){gl_FragColor=vec4(texture2D(T,U).rgb,1.0);}"));
        glBindAttribLocation(scProg, 0, "P");
        glLinkProgram(scProg);
        scRect = glGetUniformLocation(scProg, "S");
    }
    scW = g_w;
    scH = g_h;
    glBindTexture(GL_TEXTURE_2D, scTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, scW, scH, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, nullptr);
    for (GLenum p : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_2D, p, GL_LINEAR);
    for (GLenum p : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D, p, GL_CLAMP_TO_EDGE);
    glBindRenderbuffer(GL_RENDERBUFFER, scDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, strstr(glext.c_str(), "GL_NV_depth_nonlinear") ? 0x8E2C : GL_DEPTH_COMPONENT16, scW, scH);
    glBindRenderbuffer(GL_RENDERBUFFER, scSten);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_STENCIL_INDEX8, scW, scH);
    glBindFramebuffer(GL_FRAMEBUFFER, scFB);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, scTex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, scDepth);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, scSten);
    GLenum s = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (s != GL_FRAMEBUFFER_COMPLETE) {
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
        s = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        LOG("scene picture without stencil");
    }
    scBad = s != GL_FRAMEBUFFER_COMPLETE;
    LOG("scene picture %dx%d status %x error %x", scW, scH, s, glGetError());
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb);
    glBindTexture(GL_TEXTURE_2D, tx);
    return !scBad;
}
static float scProp() {
    static int n, v;
    if (!(n++ & 15)) v = profProp("debug.ibl.scale");
    return v;
}
static bool scScreen() { return scOn && tl()->screen; }
static void scView(GLint& x, GLint& y, GLsizei& w, GLsizei& h) {
    float s = scS;
    int a = (int)(x * s + 0.5f), b = (int)(y * s + 0.5f);
    w = (int)((x + w) * s + 0.5f) - a;
    h = (int)((y + h) * s + 0.5f) - b;
    x = a;
    y = b;
}
static void sceneBegin(bool keep = false) {
    int p = (int)scProp();
    if (!g_tegra || p == 999 || scOn || scDone == g_frames || !tl()->screen || eglGetCurrentSurface(EGL_DRAW) != winSurf || !scMake()) return;
    scDone = g_frames;
    if (p >= 30 && p <= 100) scS = p / 100.f;
    scOn = true;
    scT0 = ms();
    scC0 = scCpu() + qIdleMs;
    GLint v[4];
    glGetIntegerv(GL_VIEWPORT, v);
    glBindFramebuffer(GL_FRAMEBUFFER, scFB);
    GLboolean k[4], d;
    glGetBooleanv(GL_COLOR_WRITEMASK, k);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &d);
    bool sc = glIsEnabled(GL_SCISSOR_TEST);
    glColorMask(1, 1, 1, 1);
    glDepthMask(1);
    glEnable(GL_SCISSOR_TEST);
    GLint b[4];
    glGetIntegerv(GL_SCISSOR_BOX, b);
    glScissor(0, 0, (int)(g_w * scS) + 2, (int)(g_h * scS) + 2);
    if (!keep) glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    if (!sc) glDisable(GL_SCISSOR_TEST);
    GLint x = b[0], y = b[1];
    GLsizei w = b[2], h = b[3];
    scView(x, y, w, h);
    glScissor(x, y, w, h);
    glColorMask(k[0], k[1], k[2], k[3]);
    glDepthMask(d);
    x = v[0];
    y = v[1];
    w = v[2];
    h = v[3];
    scView(x, y, w, h);
    glViewport(x, y, w, h);
}
// Everything the game believes to be set is put back: it leaves out calls that would change nothing.
struct GlKeep {
    GLint v[4], b[4], p = 0, ab = 0, u = 0, tx = 0, en, sz, ty, no, st, vb;
    void* ptr;
    GLboolean k[4];
    bool on[5];
    static const GLenum caps[5];
    GlKeep() {
        glGetIntegerv(GL_VIEWPORT, v);
        glGetIntegerv(GL_SCISSOR_BOX, b);
        glGetIntegerv(GL_CURRENT_PROGRAM, &p);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &ab);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &u);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &tx);
        for (int i = 0; i < 5; i++) {
            on[i] = glIsEnabled(caps[i]);
            if (on[i]) glDisable(caps[i]);
        }
        glGetBooleanv(GL_COLOR_WRITEMASK, k);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &en);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_SIZE, &sz);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_TYPE, &ty);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &no);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &st);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &vb);
        glGetVertexAttribPointerv(0, GL_VERTEX_ATTRIB_ARRAY_POINTER, &ptr);
        glColorMask(1, 1, 1, 1);
    }
    void quad(const float* q) {
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, 0, 0, q);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    void back() {
        glBindBuffer(GL_ARRAY_BUFFER, vb);
        glVertexAttribPointer(0, sz, ty, no, st, ptr);
        if (!en) glDisableVertexAttribArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, ab);
        glBindTexture(GL_TEXTURE_2D, tx);
        glActiveTexture(u);
        glUseProgram(p);
        glColorMask(k[0], k[1], k[2], k[3]);
        for (int i = 0; i < 5; i++)
            if (on[i]) glEnable(caps[i]);
    }
    void area() {
        glViewport(v[0], v[1], v[2], v[3]);
        glScissor(b[0], b[1], b[2], b[3]);
    }
};
const GLenum GlKeep::caps[5] = {GL_BLEND, GL_DEPTH_TEST, GL_CULL_FACE, GL_STENCIL_TEST, GL_SCISSOR_TEST};
// the ring of the controller (pad.cpp), straight onto the finished picture
extern std::atomic<uint64_t> g_ring;
bool ringFresh();
static void ringDraw() {
    uint64_t r = g_ring;
    if (!r || !ringFresh()) return;
    static thread_local GLuint prog;
    static thread_local GLint where, glow;
    GLint fb = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb);
    GlKeep k;
    if (!prog) {
        auto sh = [](GLenum t, const char* s) {
            GLuint o = glCreateShader(t);
            glShaderSource(o, 1, &s, nullptr);
            glCompileShader(o);
            return o;
        };
        prog = glCreateProgram();
        glAttachShader(prog, sh(GL_VERTEX_SHADER, "attribute vec2 a;uniform vec4 w;varying vec2 p;void main(){p=a;gl_Position=vec4(w.xy+a*w.zw,0.,1.);}"));
        glAttachShader(prog, sh(GL_FRAGMENT_SHADER,
                                 "precision mediump float;varying vec2 p;uniform float g;void main(){float d=abs(length(p)-.8);"
                                 "float a=max(1.-smoothstep(.05,.1,d),.45*(1.-smoothstep(.0,.2,d)));gl_FragColor=vec4(1.,.82,.4,a*g);}"));
        glBindAttribLocation(prog, 0, "a");
        glLinkProgram(prog);
        where = glGetUniformLocation(prog, "w");
        glow = glGetUniformLocation(prog, "g");
    }
    GLint f[4];
    glGetIntegerv(GL_BLEND_SRC_RGB, f);
    glGetIntegerv(GL_BLEND_DST_RGB, f + 1);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, f + 2);
    glGetIntegerv(GL_BLEND_DST_ALPHA, f + 3);
    GLint eq = 0;
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &eq);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, g_w, g_h);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(prog);
    float x = r & 0xffff, y = r >> 16 & 0xffff, s = (r >> 32 & 0xffff) * 1.25f;
    glUniform4f(where, x / g_w * 2 - 1, 1 - y / g_h * 2, s / g_w * 2, s / g_h * 2);
    glUniform1f(glow, (r >> 48) / 60000.f);
    static const float q[] = {-1, -1, 1, -1, -1, 1, 1, 1};
    k.quad(q);
    glDisable(GL_BLEND);
    glBlendEquation(eq);
    glBlendFuncSeparate(f[0], f[1], f[2], f[3]);
    k.back();
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    k.area();
}
// Button pictures (pad.cpp): a dark disc, its edge and letter in the colour of the button. The letters are lines, drawn once into a small texture.
extern std::atomic<uint64_t> g_marks[8];
static const float mkUp = -1; // lifts the pen
static const std::vector<std::vector<float>>& mkLetters() {
    static const std::vector<float> A{0, 1, .5, 0, 1, 1, mkUp, mkUp, .19, .64, .81, .64}, B{0, 0, 0, 1, .7, 1, .95, .87, .95, .62, .7, .48, 0, .48, mkUp, mkUp, .7, .48, .88, .36, .88, .12, .65, 0, 0, 0},
        X{0, 0, 1, 1, mkUp, mkUp, 1, 0, 0, 1}, Y{0, 0, .5, .5, 1, 0, mkUp, mkUp, .5, .5, .5, 1},
        O{.3, 0, .7, 0, .92, .14, 1, .36, 1, .64, .92, .86, .7, 1, .3, 1, .08, .86, 0, .64, 0, .36, .08, .14, .3, 0}, U{0, 0, 0, .68, .1, .9, .32, 1, .68, 1, .9, .9, 1, .68, 1, 0},
        L1{-.35, 0, -.35, 1, .28, 1, mkUp, mkUp, .72, .22, 1.02, 0, 1.02, 1},
        R1{-.35, 1, -.35, 0, .12, 0, .3, .13, .3, .39, .12, .52, -.35, .52, mkUp, mkUp, 0, .52, .34, 1, mkUp, mkUp, .72, .22, 1.02, 0, 1.02, 1};
    static const std::vector<std::vector<float>> l{A, B, X, Y, L1, R1, O, U};
    return l;
}
static GLuint mkTexture() {
    const int C = 64; // eight cells of 64 x 64 in two rows
    std::vector<uint8_t> px(C * 4 * C * 2);
    int n = 0;
    for (auto& l : mkLetters()) {
        for (int y = 0; y < C; y++)
            for (int x = 0; x < C; x++) {
                float u = (x + .5f) / C * 2.9f - .95f, v = (y + .5f) / C * 2.9f - .95f, best = 9; // the letter's box is the middle third
                for (size_t i = 0; i + 3 < l.size(); i += 2) {
                    float ax = l[i], ay = l[i + 1], bx = l[i + 2] - ax, by = l[i + 3] - ay;
                    if (ax == mkUp || l[i + 2] == mkUp) continue;
                    float t = ((u - ax) * bx + (v - ay) * by) / (bx * bx + by * by);
                    t = std::min(1.f, std::max(0.f, t));
                    best = std::min(best, hypotf(u - ax - t * bx, v - ay - t * by));
                }
                px[(n / 4 * C + y) * C * 4 + n % 4 * C + x] = (uint8_t)(255 * std::min(1.f, std::max(0.f, (.17f - best) / .07f)));
            }
        n++;
    }
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    GLint al = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &al);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, C * 4, C * 2, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, px.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, al);
    return t;
}
static bool isOuya() {
    char s[PROP_VALUE_MAX] = "";
    __system_property_get("ro.product.manufacturer", s);
    return !strcasecmp(s, "ouya") || profProp("debug.ibl.ouya") > 0;
}
static void marksDraw() {
    if (!g_marks[0].load() || !ringFresh()) return;
    static thread_local GLuint prog, tex;
    static thread_local GLint where, colour, cell;
    static const bool ouya = isOuya();
    GLint fb = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb);
    GlKeep k;
    if (!prog) {
        auto sh = [](GLenum t, const char* s) {
            GLuint o = glCreateShader(t);
            glShaderSource(o, 1, &s, nullptr);
            glCompileShader(o);
            return o;
        };
        prog = glCreateProgram();
        glAttachShader(prog, sh(GL_VERTEX_SHADER, "attribute vec2 a;uniform vec4 w;uniform vec2 e;varying vec2 p,q;void main(){p=a;q=e+vec2(.125+a.x*.125,.25-a.y*.25);"
                                                  "gl_Position=vec4(w.xy+a*w.zw,0.,1.);}"));
        glAttachShader(prog, sh(GL_FRAGMENT_SHADER, "precision mediump float;varying vec2 p,q;uniform vec4 c;uniform sampler2D t;void main(){float r=length(p);"
                                                    "float l=max(texture2D(t,q).r,smoothstep(.76,.82,r));float a=1.-smoothstep(.92,1.,r);"
                                                    "gl_FragColor=vec4(c.rgb*l,a*mix(.62,1.,l)*c.a);}"));
        glBindAttribLocation(prog, 0, "a");
        glLinkProgram(prog);
        where = glGetUniformLocation(prog, "w");
        colour = glGetUniformLocation(prog, "c");
        cell = glGetUniformLocation(prog, "e");
        tex = mkTexture();
    }
    GLint f[4], eq = 0;
    glGetIntegerv(GL_BLEND_SRC_RGB, f);
    glGetIntegerv(GL_BLEND_DST_RGB, f + 1);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, f + 2);
    glGetIntegerv(GL_BLEND_DST_ALPHA, f + 3);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &eq);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, g_w, g_h);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(prog);
    glBindTexture(GL_TEXTURE_2D, tex);
    static const float q[] = {-1, -1, 1, -1, -1, 1, 1, 1};
    static const float rgb[][3] = {{.35f, .9f, .4f}, {1, .35f, .3f}, {.4f, .65f, 1}, {1, .85f, .3f}, {.9f, .9f, .9f}, {.9f, .9f, .9f}}; // A, B, X, Y, L1, R1
    for (auto& g : g_marks) {
        uint64_t m = g;
        if (!m) break;
        int b = m >> 36 & 255, l = ouya && b == 0 ? 6 : ouya && b == 1 ? 0 : ouya && b == 2 ? 7 : b; // the OUYA's letters: O, A, U, Y
        if (b > 5) continue;
        float x = m & 0xfff, y = m >> 12 & 0xfff, s = m >> 24 & 0xfff;
        glUniform4f(where, x / g_w * 2 - 1, 1 - y / g_h * 2, s / g_w * 2, s / g_h * 2);
        glUniform4f(colour, rgb[b][0], rgb[b][1], rgb[b][2], (m >> 44 & 255) / 255.f);
        glUniform2f(cell, l % 4 * .25f, l / 4 * .5f);
        k.quad(q);
    }
    glDisable(GL_BLEND);
    glBlendEquation(eq);
    glBlendFuncSeparate(f[0], f[1], f[2], f[3]);
    k.back();
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    k.area();
}
static void sceneEnd() {
    if (!scOn) return;
    bool here = tl()->screen;
    scOn = false;
    GLint fb = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb);
    GlKeep k;
    static const float q[] = {0, 0, 1, 0, 0, 1, 1, 1};
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, g_w, g_h);
    glUseProgram(scProg);
    glUniform2f(scRect, (float)((int)(g_w * scS + 0.5f)) / scW, (float)((int)(g_h * scS + 0.5f)) / scH);
    glBindTexture(GL_TEXTURE_2D, scTex);
    k.quad(q);
    k.back();
    if (here) {
        auto up = [](GLint* r) {
            float s = 1 / scS;
            int x = (int)(r[0] * s + 0.5f), y = (int)(r[1] * s + 0.5f);
            r[2] = (int)((r[0] + r[2]) * s + 0.5f) - x;
            r[3] = (int)((r[1] + r[3]) * s + 0.5f) - y;
            r[0] = x;
            r[1] = y;
        };
        up(k.v);
        up(k.b);
    } else glBindFramebuffer(GL_FRAMEBUFFER, fb);
    k.area();
}
// Called once per picture after the swap. Real time minus processor time from the start of the scene to here = waiting for the graphics chip.
static void sceneTune() {
    double t = ms();
    static double last = t;
    double f = t - last;
    last = t;
    if (scDone != g_frames) return;
    double w = (t - scT0) - (scCpu() + qIdleMs - scC0) - (g_fps == 30 ? paceMs : 0);
    if (f > 500) return;
    scSum += f;
    scBlock += w;
    if (++scN < 8) return;
    double T = scSum / scN, W = scBlock / scN;
    scSum = scBlock = 0;
    scN = 0;
    static float shown;
    int p = (int)scProp();
    if (p) return;
    // goal: 30 pictures per second, the game does not make more. Only the part that the chip takes gets shorter with fewer pixels.
    float a = scS * scS, n = a;
    if (T > 36 && W > 6) n = a * std::max(0.75, 1 - (T - 34) / std::max(W, T * 0.6));
    else if (g_fps == 30 ? W < 8 && paceSlack > 4 : W < 5 || T < 34.5) n = a * 1.06f; // larger only when there is time left
    scS = std::min(1.f, std::max(0.5f, sqrtf(n)));
    if (fabsf(scS - shown) > 0.08f) {
        shown = scS;
        LOG("scene picture %d%%: %.0f ms per picture, waiting %.0f ms", (int)(scS * 100), T, W);
    }
}
