// Мост между Kotlin и ядром. Строки передаются байтами UTF-8.
#include <android/native_window_jni.h>
#include <jni.h>
#include <cstring>
#include <memory>
#include <string>
#include "assets.h"
#include "audio.h"
#include "core/synth.h"
#include "render.h"

namespace {
bm::Engine engine;
Audio audio(engine.mixer);
Assets assets;
Renderer renderer(engine, assets);
// Загружаемый матч (собирается потоком моста, отдаётся ядру целиком).
bm::Chart pending;
bm::Pcm music;
std::vector<bm::Pcm> extra;  // сэмплы карты и скина, номера начинаются с 4
std::mutex lanMutex;
std::shared_ptr<bm::Lan> lan;

std::string str(JNIEnv* env, jbyteArray a) {
    std::string s(env->GetArrayLength(a), '\0');
    env->GetByteArrayRegion(a, 0, (jsize)s.size(), reinterpret_cast<jbyte*>(&s[0]));
    return s;
}
jbyteArray bytes(JNIEnv* env, const std::string& s) {
    jbyteArray a = env->NewByteArray((jsize)s.size());
    env->SetByteArrayRegion(a, 0, (jsize)s.size(), reinterpret_cast<const jbyte*>(s.data()));
    return a;
}
std::shared_ptr<bm::Lan> getLan() {
    std::lock_guard<std::mutex> g(lanMutex);
    return lan;
}
std::shared_ptr<bm::Lan> newLan() {
    std::shared_ptr<bm::Lan> old, fresh = std::make_shared<bm::Lan>();
    { std::lock_guard<std::mutex> g(lanMutex); old.swap(lan); lan = fresh; }
    if (old) old->close();
    return fresh;
}
}  // namespace

#define FN(ret, name) extern "C" JNIEXPORT ret JNICALL Java_ru_basketmania_Native_##name

FN(jboolean, audioOpen)(JNIEnv*, jobject) { return audio.open(); }
FN(void, audioClose)(JNIEnv*, jobject) { audio.close(); }

FN(void, matchBegin)(JNIEnv*, jobject) {
    engine.stop();
    pending = bm::Chart{};
    music = bm::Pcm{};
    extra.clear();
}
FN(jint, sampleAdd)(JNIEnv* env, jobject, jbyteArray pcm, jint rate) {
    const std::string raw = str(env, pcm);
    if (rate <= 0 || raw.size() < 4 || extra.size() >= 500) return -1;
    bm::Pcm p;
    p.rate = rate;
    p.data.resize(raw.size() / 2);
    memcpy(p.data.data(), raw.data(), p.data.size() * 2);
    extra.push_back(std::move(p));
    return 3 + (jint)extra.size();
}
FN(void, sampleGain)(JNIEnv*, jobject, jdouble hv) {
    for (auto& p : extra)
        for (auto& x : p.data) x = (int16_t)(x * std::max(0.0, std::min(1.0, (double)hv)));
}
// Ноты: по 6 чисел (дорожка, t, e, hold, биты звука, номер сэмпла). SV: по 3 числа (t, p, m).
FN(void, chart)(JNIEnv* env, jobject, jdoubleArray notes, jdoubleArray sv, jdouble od, jdouble end) {
    pending = bm::Chart{};
    pending.od = od;
    pending.end = end;
    std::vector<double> a(env->GetArrayLength(notes)), b(env->GetArrayLength(sv));
    env->GetDoubleArrayRegion(notes, 0, (jsize)a.size(), a.data());
    env->GetDoubleArrayRegion(sv, 0, (jsize)b.size(), b.data());
    for (size_t i = 0; i + 5 < a.size(); i += 6) {
        bm::Note n;
        n.lane = std::max(0, std::min(3, (int)a[i]));
        n.t = a[i + 1];
        n.e = a[i + 2];
        n.hold = a[i + 3] != 0 && n.e > n.t;
        n.bits = (uint8_t)a[i + 4];
        n.sample = (int)a[i + 5];
        pending.notes.push_back(n);
    }
    std::stable_sort(pending.notes.begin(), pending.notes.end(), [](const bm::Note& x, const bm::Note& y) { return x.t < y.t; });
    for (size_t i = 0; i + 2 < b.size(); i += 3) pending.sv.push_back({b[i], b[i + 1], b[i + 2]});
}
FN(void, musicBuiltin)(JNIEnv*, jobject, jint i) {
    if (i >= 0 && i < 3) music = bm::renderTrack(i);
}
// Буфер декодера идёт прямо в ядро, минуя кучу Java.
FN(jboolean, musicAppend)(JNIEnv* env, jobject, jobject buf, jint offset, jint size, jint rate, jint channels, jboolean isFloat) {
    const char* p = static_cast<const char*>(env->GetDirectBufferAddress(buf));
    if (!p || rate <= 0 || channels < 1 || channels > 8) return false;
    music.rate = rate;
    music.channels = channels > 1 ? 2 : 1;
    const size_t bytesPer = isFloat ? 4 : 2, frames = size / (bytesPer * channels);
    if (music.data.size() + frames * music.channels > 80u * 1000 * 1000) return false;  // защита от нехватки памяти
    p += offset;
    for (size_t f = 0; f < frames; f++)
        for (int c = 0; c < music.channels; c++) {
            const char* at = p + (f * channels + c) * bytesPer;
            int16_t s;
            if (isFloat) {
                float x;
                memcpy(&x, at, 4);
                s = (int16_t)(std::max(-1.f, std::min(1.f, x)) * 32767);
            } else memcpy(&s, at, 2);
            music.data.push_back(s);
        }
    return true;
}
// Всё загружено: отдаём ядру. rate — мод скорости трека.
FN(jboolean, matchCommit)(JNIEnv*, jobject, jdouble rate, jdouble hv) {
    if (pending.notes.empty()) return false;
    std::vector<bm::Pcm> bank = bm::makeHitSounds(engine.mixer.rate, hv);
    for (auto& p : extra) bank.push_back(std::move(p));
    extra.clear();
    for (auto& n : pending.notes)
        if (n.sample >= (int)bank.size()) n.sample = -1;
    engine.mixer.load(std::move(music), std::move(bank), rate);
    music = bm::Pcm{};
    std::lock_guard<std::mutex> g(engine.world);
    engine.session.load(std::move(pending));
    pending = bm::Chart{};
    return true;
}

FN(void, start)(JNIEnv* env, jobject, jlong startNs, jdouble offsetMs, jboolean nofail, jboolean classic, jboolean duel,
                jfloatArray view, jbyteArray keys) {
    float f[13] = {1, 0, .15f, 22, .3f, .42f, 18, 0, 0, 0, 1, 1, 1};
    env->GetFloatArrayRegion(view, 0, std::min<jsize>(13, env->GetArrayLength(view)), f);
    bm::View v;
    v.lw = f[0]; v.fx = f[1]; v.hp = f[2]; v.nh = f[3]; v.cy = f[4]; v.jy = f[5]; v.speed = f[6];
    v.full = f[7] != 0;
    v.particles = f[8] != 0;
    v.cover = f[9] != 0;
    v.fps = f[10] != 0;
    v.vol = f[11];
    v.mv = f[12];
    const std::string k = str(env, keys);  // "D\nF\nJ\nK"
    for (size_t i = 0, lane = 0, len = 0; i < k.size() && lane < 4; i++) {
        if (k[i] == '\n') { lane++; len = 0; }
        else if (len < 7) { v.keys[lane][len++] = k[i]; v.keys[lane][len] = 0; }
    }
    audio.info(renderer.audioInfo, sizeof renderer.audioInfo);
    engine.start(startNs > 0 ? startNs : bm::monoNs() + 2400000000LL, offsetMs, nofail, classic, duel, v);
}
FN(void, pauseGame)(JNIEnv*, jobject) { engine.pause(bm::monoNs()); }
FN(void, resumeGame)(JNIEnv*, jobject) { engine.resume(bm::monoNs()); }
FN(void, stopGame)(JNIEnv*, jobject) { engine.stop(); }
FN(void, armExit)(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> g(engine.world);
    engine.exitArmedUntil = bm::monoNs() + 2000000000LL;
}
FN(jdouble, songTime)(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> g(engine.world);
    return engine.phase == bm::Idle ? 0 : engine.shownTime(bm::monoNs());
}

FN(void, surfaceStart)(JNIEnv* env, jobject, jobject surface, jboolean multi, jfloat density) {
    ANativeWindow* w = ANativeWindow_fromSurface(env, surface);
    if (w) renderer.start(w, multi, density);
}
FN(void, surfaceStop)(JNIEnv*, jobject) { renderer.stop(); }

// Касания, без выделений. x, w, h в пикселях.
FN(void, pointerDown)(JNIEnv*, jobject, jint id, jfloat x, jfloat w, jfloat h, jlong ns) {
    // view меняется только в start(), а он вызывается из этого же потока.
    engine.pointerDown(id, bm::laneAt(x, w, h, engine.view), ns);
}
FN(void, pointerUp)(JNIEnv*, jobject, jint id, jlong ns) { engine.pointerUp(id, ns); }
FN(void, pointerCancel)(JNIEnv*, jobject, jint id) { engine.pointerCancel(id); }
FN(void, cancelAll)(JNIEnv*, jobject) { engine.cancelAll(); }

FN(jint, phase)(JNIEnv*, jobject) { return engine.phase; }
FN(jint, score)(JNIEnv*, jobject) { std::lock_guard<std::mutex> g(engine.world); return engine.session.score; }
FN(void, setOpponent)(JNIEnv*, jobject, jint s) { if (engine.opponentScore >= 0) engine.opponentScore = s; }
// JSON для finish() в HTML.
FN(jbyteArray, result)(JNIEnv* env, jobject) {
    std::string out;
    char b[96];
    {
        std::lock_guard<std::mutex> g(engine.world);
        const bm::Session& s = engine.session;
        snprintf(b, sizeof b, "{\"failed\":%s,\"score\":%d,\"maxc\":%d,\"judged\":%d,", engine.phase == bm::Failed ? "true" : "false",
                 s.score, s.maxCombo, s.judged);
        out = b;
        snprintf(b, sizeof b, "\"std\":%d,", s.stdScore());
        out += b;
        snprintf(b, sizeof b, "\"accPts\":%.6f,\"hp\":%.2f,\"cnt\":[%d,%d,%d,%d,%d,%d],\"errs\":[", s.accPts, s.hp, s.counts[0],
                 s.counts[1], s.counts[2], s.counts[3], s.counts[4], s.counts[5]);
        out += b;
        for (size_t i = 0; i < s.errs.size(); i++) {
            snprintf(b, sizeof b, "%s[%.2f,%d]", i ? "," : "", s.errs[i].d, s.errs[i].i);
            out += b;
        }
    }
    out += "]}";
    return bytes(env, out);
}

FN(void, imageClear)(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> g(assets.m);
    for (int i = 0; i < kFontSlot; i++) assets.img[i] = Image{};
    assets.generation++;
}
FN(void, image)(JNIEnv* env, jobject, jint slot, jobject buf, jint w, jint h) {
    const uint8_t* p = static_cast<const uint8_t*>(env->GetDirectBufferAddress(buf));
    if (!p || slot < 0 || slot >= kImages || w <= 0 || h <= 0 || w > 2048 || h > 2048) return;
    std::lock_guard<std::mutex> g(assets.m);
    assets.img[slot].px.assign(p, p + (size_t)w * h * 4);
    assets.img[slot].w = w;
    assets.img[slot].h = h;
    assets.generation++;
}
FN(void, glyphs)(JNIEnv* env, jobject, jintArray codes, jfloatArray advances) {
    const jsize n = std::min(env->GetArrayLength(codes), env->GetArrayLength(advances));
    std::vector<jint> c(n);
    std::vector<float> a(n);
    env->GetIntArrayRegion(codes, 0, n, c.data());
    env->GetFloatArrayRegion(advances, 0, n, a.data());
    std::lock_guard<std::mutex> g(assets.m);
    assets.glyphs.clear();
    for (jsize i = 0; i < n; i++) assets.glyphs.push_back({c[i], a[i]});
    assets.generation++;
}

FN(jboolean, lanHost)(JNIEnv* env, jobject, jbyteArray name, jbyteArray code) { return newLan()->host(str(env, name), str(env, code)); }
FN(jboolean, lanAccept)(JNIEnv*, jobject) { auto l = getLan(); return l && l->accept(); }
FN(jbyteArray, lanDiscover)(JNIEnv* env, jobject, jint ms) {
    std::string out;
    for (auto& s : bm::Lan::discover(ms)) out += s + "\n";
    return bytes(env, out);
}
FN(jboolean, lanConnect)(JNIEnv* env, jobject, jbyteArray ip, jint port) { return newLan()->connect(str(env, ip), port); }
FN(jbyteArray, lanRecv)(JNIEnv* env, jobject) {
    auto l = getLan();
    std::string line;
    return l && l->recv(line) ? bytes(env, line) : nullptr;
}
FN(jboolean, lanSend)(JNIEnv* env, jobject, jbyteArray line) { auto l = getLan(); return l && l->send(str(env, line)); }
FN(void, lanPing)(JNIEnv*, jobject) { if (auto l = getLan()) l->ping(); }
FN(jlong, lanOffset)(JNIEnv*, jobject) { auto l = getLan(); return l ? l->offset() : 0; }
FN(void, lanClose)(JNIEnv*, jobject) {
    std::shared_ptr<bm::Lan> old;
    { std::lock_guard<std::mutex> g(lanMutex); old.swap(lan); }
    if (old) old->close();
}
