// Поток отрисовки (EGL + GLES 3) и, в многопоточном режиме, отдельный поток обновления.
// Повторяет draw() из HTML-версии. Фон, видео и сториборд рисует страница под прозрачной поверхностью.
// Во время игры память не выделяется.
#pragma once
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <android/native_window.h>
#include <sys/resource.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include "assets.h"
#include "core/engine.h"
#include "core/lan.h"

class Renderer {
    bm::Engine& e_;
    Assets& as_;
    std::thread render_, update_;
    std::atomic<bool> run_{false};
    ANativeWindow* win_ = nullptr;
    bool multi_ = true;
    float density_ = 1;

    struct C { float r, g, b, a; };
    static constexpr C rgb(unsigned hex, float a = 1) {
        return {((hex >> 16) & 255) / 255.f, ((hex >> 8) & 255) / 255.f, (hex & 255) / 255.f, a};
    }
    static C fade(C c, float a) { c.a *= a; return c; }

    // Вершина: позиция, uv, цвет (предумноженный), половина размера, радиус, режим.
    static constexpr int kStride = 12, kMaxVerts = 24000, kMaxRuns = 512;
    enum Mode { Solid = 0, Round = 1, Stroke = 2, Picture = 3, Text = 4 };
    float v_[kMaxVerts * kStride];
    int n_ = 0;
    struct Run { int first, count, tex; } runs_[kMaxRuns];
    int nRuns_ = 0;

    GLuint tex_[kImages] = {};
    float aspect_[kImages] = {};  // высота / ширина, 0 = картинки нет
    int uploaded_ = 0;
    Glyph glyphs_[256];
    int nGlyphs_ = 0;

    // Эффекты.
    float flash_[4] = {};
    float clip_ = 1e9f;  // лайн кавер: ниже этой высоты не рисуем
    struct Particle { float x, y, vx, vy, life; int lane; } parts_[128] = {};
    int nextPart_ = 0;
    uint32_t seed_ = 12345;
    float rnd(float a, float b) {
        seed_ = seed_ * 1664525u + 1013904223u;
        return a + (b - a) * ((seed_ >> 8) / 16777216.f);
    }

    void quad(float x, float y, float w, float h, C c, Mode mode = Solid, float radius = 0, int tex = -1,
              float u0 = 0, float v0 = 0, float u1 = 0, float v1 = 0) {
        if (n_ + 6 > kMaxVerts || w <= 0 || h <= 0 || c.a <= 0) return;
        if (tex >= 0 && (!nRuns_ || (runs_[nRuns_ - 1].tex != tex && runs_[nRuns_ - 1].tex >= 0))) {
            if (nRuns_ == kMaxRuns) return;
            runs_[nRuns_++] = {n_, 0, tex};
        }
        if (!nRuns_) runs_[nRuns_++] = {0, 0, -1};
        if (tex >= 0) runs_[nRuns_ - 1].tex = tex;  // сплошные фигуры не требуют своей текстуры
        const float a = std::min(1.f, c.a), hw = w / 2, hh = h / 2, pad = (mode == Stroke) ? 3.f : (mode == Round ? 1.f : 0.f);
        const float X[2] = {x - pad, x + w + pad};
        float Y[2] = {y - pad, y + h + pad};
        const float U[2] = {u0, u1};
        float V[2] = {v0, v1};
        if (Y[1] > clip_) { V[1] = v0 + (clip_ - y) / h * (v1 - v0); Y[1] = clip_; }
        if (Y[1] <= Y[0]) return;
        static const int IX[6] = {0, 1, 0, 1, 1, 0}, IY[6] = {0, 0, 1, 0, 1, 1};
        float* o = v_ + n_ * kStride;
        for (int i = 0; i < 6; i++) {
            const float px = X[IX[i]], py = Y[IY[i]];
            *o++ = px; *o++ = py;
            const bool sdf = mode == Round || mode == Stroke;
            *o++ = sdf ? px - (x + hw) : U[IX[i]];
            *o++ = sdf ? py - (y + hh) : V[IY[i]];
            *o++ = c.r * a; *o++ = c.g * a; *o++ = c.b * a; *o++ = a;
            *o++ = hw; *o++ = hh; *o++ = radius; *o++ = (float)mode;
        }
        n_ += 6;
        runs_[nRuns_ - 1].count += 6;
    }
    void picture(int slot, float x, float y, float w, float h, float alpha) {
        quad(x, y, w, h, {1, 1, 1, alpha}, Picture, 0, slot, 0, 0, 1, 1);
    }

    static int utf8(const char*& s) {
        unsigned char c = (unsigned char)*s++;
        if (c < 0x80) return c;
        int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1, cp = c & (0x3F >> n);
        while (n-- && *s) cp = (cp << 6) | ((unsigned char)*s++ & 0x3F);
        return cp;
    }
    int find(int cp) const {
        for (int i = 0; i < nGlyphs_; i++)
            if (glyphs_[i].cp == cp) return i;
        return -1;
    }
    float measure(const char* s, float size) const {
        float w = 0;
        while (*s) { int i = find(utf8(s)); if (i >= 0) w += glyphs_[i].advance; }
        return w * size / 64;
    }
    // Как fillText: y — базовая линия, align 0 слева, 1 по центру, 2 справа.
    void text(const char* s, float x, float y, float size, C c, int align = 0) {
        x -= align * measure(s, size) / 2;
        const float k = size / 64, cell = 80;
        const int rows = (nGlyphs_ + 15) / 16;
        while (*s) {
            const int i = find(utf8(s));
            if (i < 0) continue;
            const float u = (i % 16) / 16.f, v = (i / 16) / (float)rows;
            quad(x - 8 * k, y - 62 * k, cell * k, cell * k, c, Text, 0, kFontSlot, u, v, u + 1 / 16.f, v + 1.f / rows);
            x += glyphs_[i].advance * k;
        }
    }

    // Вызывается под e_.world. Единицы — dp, как CSS-пиксели в HTML.
    void build(float W, float H, float dt, float ahead, int fps) {
        static const char* NAMES[7] = {"ИДЕАЛ", "ОТЛИЧНО", "ХОРОШО", "НОРМ", "ПЛОХО", "МИМО", "СРЫВ"};
        static const C JC[7] = {rgb(0xfff2a8), rgb(0x7dffb0), rgb(0x59c8ff), rgb(0xc59bff), rgb(0xff9a5c), rgb(0xff4b6e), rgb(0xff4b6e)};
        static const C COL[4] = {rgb(0x3df2ff), rgb(0xff5cc8), rgb(0xff5cc8), rgb(0x3df2ff)};
        n_ = nRuns_ = 0;
        bm::Session& s = e_.session;
        const bm::View& view = e_.view;
        const int phase = e_.phase;
        if (phase == bm::Idle) return;
        if (!e_.clockValid) e_.syncClock();
        const int64_t now = bm::monoNs();
        const double raw = e_.rawTime(now) + ahead, judgeT = e_.songTime(now);
        const bm::Layout l = bm::layoutFor(W, H, view);
        const float LW = l.lw, FX = l.fx, HY = l.hy;
        const double PPS = HY * std::max(view.speed, .5f) / 11.485, base = s.chart.pos(raw);

        // поле
        quad(FX, 0, LW * 4, H, {8 / 255.f, 4 / 255.f, 24 / 255.f, .74f});
        for (int i = 1; i < 4; i++) quad(FX + i * LW - .5f, 0, 1, H, {1, 1, 1, .1f});
        quad(FX - 1, 0, 2, H, rgb(0x3df2ff, .55f));
        quad(FX + 4 * LW - 1, 0, 2, H, rgb(0x3df2ff, .55f));
        for (int k = 0; k < 4; k++) {
            flash_[k] = e_.laneDown[k] ? 1 : std::max(0.f, flash_[k] - dt * 6);
            if (flash_[k] > 0) quad(FX + k * LW, HY - 260, LW, 260, fade(COL[k], flash_[k] * .18f));
        }
        // ноты
        clip_ = view.cover ? HY : 1e9f;
        for (int k = 0; k < 4; k++) {
            const float x = FX + k * LW + LW * .12f, w = LW * .76f;
            const size_t from = s.ptr[k] > 8 ? s.ptr[k] - 8 : 0;
            for (size_t i = from; i < s.lane[k].size(); i++) {
                const bm::Note& nt = s.chart.notes[s.lane[k][i]];
                if (nt.st == bm::Hit || nt.st == bm::Broken) continue;
                const float y = (float)(HY - (s.chart.pos(nt.t) - base) * PPS);
                if (y < -40) break;
                const bool held = nt.st == bm::Held, missed = nt.st == bm::Missed;
                const float yh = held ? HY : y;
                if (nt.hold) {
                    const float y2 = (float)(HY - (s.chart.pos(nt.e) - base) * PPS);
                    if (yh > -40) {
                        const float top = std::max(-40.f, y2), bot = std::min(yh, H + 40);
                        const float a = missed ? .15f : .5f;
                        if (aspect_[8 + k] > 0) picture(8 + k, FX + k * LW, top, LW, bot - top, a);
                        else quad(x + w * .18f, top, w * .64f, bot - top, fade(COL[k], a));
                    }
                }
                if (y > H + 40 && !held) continue;
                const float a = missed ? .25f : 1;
                const int slot = nt.hold && aspect_[4 + k] > 0 ? 4 + k : aspect_[k] > 0 ? k : -1;
                if (slot >= 0) {
                    const float h = std::min(LW * aspect_[slot], LW);
                    picture(slot, FX + k * LW, yh - h / 2, LW, h, a);
                } else {
                    quad(x, yh - view.nh / 2, w, view.nh, fade(COL[k], a), Round, std::min(7.f, view.nh / 2));
                    quad(x + 6, yh - 8, w - 12, 3, {1, 1, 1, .65f * a});
                }
            }
        }
        // рецепторы
        clip_ = 1e9f;
        for (int k = 0; k < 4; k++) {
            const int key = e_.laneDown[k] && aspect_[16 + k] > 0 ? 16 + k : aspect_[12 + k] > 0 ? 12 + k : -1;
            if (key >= 0) { picture(key, FX + k * LW, HY, LW, H - HY, 1); continue; }
            quad(FX + k * LW + LW * .1f, HY - 13, LW * .8f, 26, fade(COL[k], .45f + flash_[k] * .55f), Stroke, 8);
            text(view.keys[k], FX + k * LW + LW / 2, HY + 36, 14, {1, 1, 1, .45f}, 1);
        }
        // искры
        for (int k = 0; k < 4; k++)
            if (view.particles && (s.bursts & (1u << k)))
                for (int i = 0; i < 9; i++) {
                    parts_[nextPart_] = {FX + k * LW + LW / 2, HY, rnd(-140, 140), rnd(-300, -40), .5f, k};
                    nextPart_ = (nextPart_ + 1) % 128;
                }
        s.bursts = 0;
        const float step = phase == bm::Paused ? 0 : dt;
        for (Particle& p : parts_) {
            if (p.life <= 0) continue;
            p.life -= step;
            p.x += p.vx * step;
            p.y += p.vy * step;
            p.vy += 700 * step;
            quad(p.x - 2, p.y - 2, 4, 4, fade(COL[p.lane], p.life * 2));
        }
        // HUD
        char b[96];
        snprintf(b, sizeof b, "%07d", s.score);
        text(b, W - 16, 40, 28, {1, 1, 1, 1}, 2);
        const int acc = (int)(s.accuracy() * 100 + .5);
        snprintf(b, sizeof b, "%d.%02d%%", acc / 100, acc % 100);
        text(b, W - 16, 62, 16, {1, 1, 1, .7f}, 2);
        quad(0, 0, W, 4, {1, 1, 1, .1f});
        if (s.chart.end > 0) quad(0, 0, W * (float)std::clamp(raw / s.chart.end, 0.0, 1.0), 4, rgb(0x3df2ff));
        const float bh = std::min(H * .4f, 300.f), hpx = std::max(4.f, FX - 14), hp = (float)std::max(s.hp, 0.0);
        quad(hpx, HY - bh, 6, bh, {1, 1, 1, .1f});
        quad(hpx, HY - bh * hp / 100, 6, bh * hp / 100, hp > 35 ? rgb(0x7dffb0) : rgb(0xff4b6e));
        if (s.combo > 1) {
            snprintf(b, sizeof b, "%d", s.combo);
            text(b, W / 2, H * view.cy, 56, {1, 1, 1, .28f}, 1);
        }
        // сглаживание часов может дать возраст чуть меньше нуля: надпись не должна мигать
        const float since = (float)(judgeT - s.lastAt), age = std::max(0.f, since);
        if (s.last >= 0 && since > -.1f && age < .7f) {
            const float k = 1 - age / .7f, sc = 1 + std::max(0.f, .25f - age) * 2;
            const C c = fade(JC[s.last], std::min(1.f, k * 1.5f));
            const int hit = s.last < 6 ? 20 + s.last : -1;
            if (hit >= 0 && aspect_[hit] > 0) {
                const float h = 44 * sc, w = h / aspect_[hit];
                picture(hit, W / 2 - w / 2, H * view.jy - h / 2, w, h, c.a);
            } else text(NAMES[s.last], W / 2, H * view.jy, std::round(30 * sc), c, 1);
            if (s.early) text(s.early > 0 ? "рано" : "поздно", W / 2, H * view.jy + 32, 14, c, 1);
        }
        // шкала отклонений
        const float mx = W / 2, my = H - 14;
        quad(mx - 100, my, 200, 2, rgb(0x555555));
        quad(mx - 1, my - 7, 2, 16, {1, 1, 1, 1});
        for (size_t i = s.errs.size() > 20 ? s.errs.size() - 20 : 0; i < s.errs.size(); i++) {
            const auto& er = s.errs[i];
            const float a = 1 - (float)(judgeT - er.at) / 3;
            const float off = std::clamp(er.d / (float)s.win[4], -1.f, 1.f) * 100;
            quad(mx + off - 1, my - 6, 2, 14, fade(JC[er.i], a));
        }
        if (raw < 0) {
            text("Приготовьтесь", W / 2, H * .4f, 26, {1, 1, 1, 1}, 1);
            snprintf(b, sizeof b, "%d", (int)std::ceil(-raw));
            text(b, W / 2, H * .4f + 64, 54, {1, 1, 1, 1}, 1);
        }
        // кнопка паузы (в дуэли — выход со вторым нажатием)
        const bool arm = now < e_.exitArmedUntil;
        const float pw = arm ? 74.f : 40.f;
        quad(10, 10, pw, 40, {20 / 255.f, 12 / 255.f, 50 / 255.f, .7f}, Round, 12);
        quad(10, 10, pw, 40, {140 / 255.f, 120 / 255.f, 1, .5f}, Stroke, 12);
        if (arm) text("Выйти?", 47, 35, 14, {1, 1, 1, 1}, 1);
        else { quad(24, 23, 4, 14, {1, 1, 1, 1}); quad(32, 23, 4, 14, {1, 1, 1, 1}); }
        const int rival = e_.opponentScore;
        if (rival >= 0) {
            snprintf(b, sizeof b, "Соперник: %d", rival);
            text(b, 96, 30, 16, rgb(0xff5cc8));
        }
        if (view.fps) {
            snprintf(b, sizeof b, "%d FPS %s %s", fps, multi_ ? "MT" : "ST", audioInfo);
            text(b, W - 6, H - 30, 11, rgb(0x888888), 2);
        }
        const int cancels = e_.systemCancels;
        if (cancels > 0) {
            snprintf(b, sizeof b, "Android отобрал касания: %d", cancels);
            text(b, 6, H - 30, 11, rgb(0xff9a5c));
        }
    }

    static GLuint shader(GLenum type, const char* src) {
        GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[512];
            glGetShaderInfoLog(s, sizeof log, nullptr, log);
            __android_log_print(ANDROID_LOG_ERROR, "basket", "shader: %s", log);
        }
        return s;
    }

    // Загрузка картинок в GPU, если они изменились (не во время кадра матча).
    void upload() {
        const int gen = as_.generation;
        if (gen == uploaded_) return;
        std::lock_guard<std::mutex> g(as_.m);
        for (int i = 0; i < kImages; i++) {
            if (tex_[i]) { glDeleteTextures(1, &tex_[i]); tex_[i] = 0; }
            const Image& im = as_.img[i];
            aspect_[i] = 0;
            if (im.px.empty()) continue;
            glGenTextures(1, &tex_[i]);
            glBindTexture(GL_TEXTURE_2D, tex_[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, im.w, im.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, im.px.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            aspect_[i] = (float)im.h / im.w;
        }
        nGlyphs_ = (int)std::min<size_t>(as_.glyphs.size(), 256);
        for (int i = 0; i < nGlyphs_; i++) glyphs_[i] = as_.glyphs[i];
        uploaded_ = gen;
    }

    void renderLoop() {
        setpriority(PRIO_PROCESS, 0, -8);
        EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        eglInitialize(dpy, nullptr, nullptr);
        const EGLint attr[] = {EGL_RENDERABLE_TYPE, 0x40 /* ES3 */, EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
                               EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
        const EGLint ctxAttr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
        EGLConfig cfg;
        EGLint count = 0;
        eglChooseConfig(dpy, attr, &cfg, 1, &count);
        EGLSurface surf = count ? eglCreateWindowSurface(dpy, cfg, win_, nullptr) : EGL_NO_SURFACE;
        EGLContext ctx = count ? eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttr) : EGL_NO_CONTEXT;
        if (surf == EGL_NO_SURFACE || ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, surf, surf, ctx)) {
            __android_log_print(ANDROID_LOG_ERROR, "basket", "EGL init failed 0x%x", eglGetError());
            eglTerminate(dpy);
            return;
        }
        eglSwapInterval(dpy, 1);

        GLuint prog = glCreateProgram();
        glAttachShader(prog, shader(GL_VERTEX_SHADER,
            "#version 300 es\n"
            "layout(location=0) in vec2 p; layout(location=1) in vec2 uv; layout(location=2) in vec4 c; layout(location=3) in vec4 sh;\n"
            "uniform vec2 size; out vec2 vUv; out vec4 col; out vec4 shape;\n"
            "void main(){vUv=uv; col=c; shape=sh; gl_Position=vec4(p.x/size.x*2.0-1.0, 1.0-p.y/size.y*2.0, 0.0, 1.0);}"));
        glAttachShader(prog, shader(GL_FRAGMENT_SHADER,
            "#version 300 es\n"
            "precision highp float; in vec2 vUv; in vec4 col; in vec4 shape; uniform sampler2D tex; uniform float dens; out vec4 o;\n"
            "void main(){\n"
            "  int m=int(shape.w+0.5);\n"
            "  if(m==0){o=col;return;}\n"
            "  if(m==3){o=texture(tex,vUv)*col.a;return;}\n"
            "  if(m==4){o=col*texture(tex,vUv).a;return;}\n"
            "  vec2 q=abs(vUv)-shape.xy+shape.z; float d=length(max(q,0.0))+min(max(q.x,q.y),0.0)-shape.z;\n"
            "  if(m==2) d=abs(d)-1.5;\n"
            "  o=col*clamp(0.5-d*dens,0.0,1.0);\n"
            "}"));
        glLinkProgram(prog);
        glUseProgram(prog);
        const GLint uSize = glGetUniformLocation(prog, "size"), uDens = glGetUniformLocation(prog, "dens");
        GLuint vbo;
        glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof v_, nullptr, GL_STREAM_DRAW);
        const int sizes[4] = {2, 2, 4, 4};
        for (int i = 0, off = 0; i < 4; off += sizes[i], i++) {
            glEnableVertexAttribArray(i);
            glVertexAttribPointer(i, sizes[i], GL_FLOAT, GL_FALSE, kStride * 4, reinterpret_cast<const void*>((size_t)off * 4));
        }
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);  // всё с предумноженной альфой
        uploaded_ = 0;
        for (auto& t : tex_) t = 0;

        int64_t last = bm::monoNs(), second = last;
        float frame = 1.f / 60;
        int frames = 0, fps = 0;
        while (run_) {
            upload();
            EGLint pw = 0, ph = 0;
            eglQuerySurface(dpy, surf, EGL_WIDTH, &pw);
            eglQuerySurface(dpy, surf, EGL_HEIGHT, &ph);
            const int64_t now = bm::monoNs();
            const float dt = std::min((now - last) * 1e-9f, .05f);
            frame += (dt - frame) * .05f;
            last = now;
            frames++;
            if (now - second >= 1000000000) { fps = frames; frames = 0; second = now; }
            const float W = pw / density_, H = ph / density_;
            {
                std::lock_guard<std::mutex> g(e_.world);
                if (!multi_) e_.update(bm::monoNs());
                // Кадр виден примерно через два периода: рисуем чуть вперёд.
                build(W, H, dt, e_.phase == bm::Playing ? std::min(2 * frame, .03f) : 0, fps);
            }
            glViewport(0, 0, pw, ph);
            glClearColor(0, 0, 0, 0);  // под нами фон, видео и сториборд
            glClear(GL_COLOR_BUFFER_BIT);
            glUniform2f(uSize, W, H);
            glUniform1f(uDens, density_);
            glBufferSubData(GL_ARRAY_BUFFER, 0, n_ * kStride * 4, v_);
            for (int i = 0; i < nRuns_; i++) {
                if (runs_[i].tex >= 0) glBindTexture(GL_TEXTURE_2D, tex_[runs_[i].tex]);
                glDrawArrays(GL_TRIANGLES, runs_[i].first, runs_[i].count);
            }
            if (!eglSwapBuffers(dpy, surf)) std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
        for (auto& t : tex_) if (t) glDeleteTextures(1, &t);
        glDeleteBuffers(1, &vbo);
        glDeleteProgram(prog);
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(dpy, ctx);
        eglDestroySurface(dpy, surf);
        eglTerminate(dpy);
    }

    void updateLoop() {
        setpriority(PRIO_PROCESS, 0, -8);
        while (run_) {
            {
                std::lock_guard<std::mutex> g(e_.world);
                e_.update(bm::monoNs());
            }
            std::this_thread::sleep_for(std::chrono::microseconds(1000));
        }
    }

public:
    char audioInfo[40] = "";

    Renderer(bm::Engine& e, Assets& a) : e_(e), as_(a) {}

    // Забирает ссылку на окно.
    void start(ANativeWindow* win, bool multi, float density) {
        stop();
        win_ = win;
        multi_ = multi;
        density_ = density > 0 ? density : 1;
        run_ = true;
        render_ = std::thread([this] { renderLoop(); });
        if (multi_) update_ = std::thread([this] { updateLoop(); });
    }
    void stop() {
        run_ = false;
        if (render_.joinable()) render_.join();
        if (update_.joinable()) update_.join();
        if (win_) { ANativeWindow_release(win_); win_ = nullptr; }
    }
};
