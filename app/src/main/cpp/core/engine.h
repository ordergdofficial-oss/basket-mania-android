// Ядро матча: ввод -> (очередь) -> обновление -> отрисовка. Не зависит от Android.
#pragma once
#include <atomic>
#include <mutex>
#include "judge.h"
#include "mixer.h"

namespace bm {

struct Input { int64_t ns; int8_t lane; bool down; };

enum Phase { Idle, Playing, Finished, Failed, Paused };

// Настройки поля из HTML-версии. Размеры в dp (= CSS-пиксели страницы).
struct View {
    float lw = 1, fx = 0, hp = .15f, nh = 22, cy = .3f, jy = .42f, speed = 18;
    bool full = false, particles = false, cover = false, fps = true;
    float vol = 1, mv = 1;  // общая громкость и громкость музыки
    char keys[4][8] = {"D", "F", "J", "K"};
};
struct Layout { float w, h, lw, fx, hy; };
// Те же формулы, что resize() в HTML.
inline Layout layoutFor(float w, float h, const View& v) {
    float lw = std::min(std::min(88.f, w / 4.5f) * v.lw, w / 4);
    return {w, h, lw, (w - lw * 4) / 2 * (1 + v.fx), h - std::max(50.f, h * v.hp)};
}
inline int laneAt(float x, float w, float h, const View& v) {
    Layout l = layoutFor(w, h, v);
    float k = v.full ? x / w * 4 : (x - l.fx) / l.lw;
    return k < 0 || k >= 4 ? -1 : (int)k;
}

struct Engine {
    Mixer mixer;
    std::mutex world;  // защищает session, view и часы
    Session session;
    View view;
    Spsc<Input, 256> inputs;
    std::atomic<int> phase{Idle};
    std::atomic<int> opponentScore{-1};
    std::atomic<int> systemCancels{0};  // сколько раз Android отобрал касания
    std::atomic<bool> laneDown[4] = {};
    double userOffset = 0;  // секунды, влияет только на судейство (как в HTML)
    int64_t exitArmedUntil = 0;

    // Поток ввода.
    int pointerLane[32];
    int fingers[4] = {};
    Engine() { for (int& p : pointerLane) p = -1; }

    void pointerDown(int id, int lane, int64_t ns) {
        if (id < 0 || id >= 32 || lane < 0 || lane > 3) return;
        if (pointerLane[id] >= 0) forget(id);  // событие отпускания потерялось
        pointerLane[id] = lane;
        fingers[lane]++;
        laneDown[lane] = true;
        if (phase == Playing) inputs.push({ns, (int8_t)lane, true});
    }
    void pointerUp(int id, int64_t ns) {
        if (id < 0 || id >= 32 || pointerLane[id] < 0) return;
        const int lane = pointerLane[id];
        forget(id);
        if (!fingers[lane] && phase == Playing) inputs.push({ns, (int8_t)lane, false});
    }
    // Android отобрал касание (жест тремя пальцами, защита от ладони): игрок палец не поднимал,
    // поэтому отпускание не отправляется и длинная нота доигрывается до конца.
    void pointerCancel(int id) {
        if (id >= 0 && id < 32 && pointerLane[id] >= 0) { forget(id); systemCancels++; }
    }
    void cancelAll() {
        bool any = false;
        for (int i = 0; i < 32; i++)
            if (pointerLane[i] >= 0) { forget(i); any = true; }
        if (any) systemCancels++;
    }

    // Часы: позиция звука, сглаженная.
    double clock = 0;
    bool clockValid = false;
    double rawTime(int64_t ns) const { return ns * 1e-9 + clock; }        // для отрисовки
    double songTime(int64_t ns) const { return rawTime(ns) - userOffset; }  // для судейства
    void syncClock() {
        double raw = mixer.offsetRaw();
        if (!clockValid || std::fabs(raw - clock) > .05) clock = raw;
        else clock += (raw - clock) * .02;
        clockValid = true;
    }

    // Время для фона и видео; на паузе стоит.
    double shownTime(int64_t now) {
        if (phase == Paused) return pausedAt_;
        if (!clockValid) syncClock();
        return rawTime(now);
    }

    // start/pause/resume вызываются из потока ввода.
    void start(int64_t startNs, double offsetMs, bool nofail, bool classic, bool duel, const View& v) {
        std::lock_guard<std::mutex> g(world);
        resetInput();
        view = v;
        mixer.musicGain = .8f * v.vol * v.mv;
        mixer.sfxGain = v.vol;
        userOffset = offsetMs / 1000;
        session.reset(classic, nofail);
        opponentScore = duel ? 0 : -1;
        systemCancels = 0;
        exitArmedUntil = 0;
        clockValid = false;
        mixer.play(startNs);
        phase = Playing;
    }
    void pause(int64_t now) {
        std::lock_guard<std::mutex> g(world);
        if (phase != Playing) return;
        update_(now);
        if (phase != Playing) return;
        pausedAt_ = rawTime(now);
        mixer.stop();
        resetInput();
        phase = Paused;
    }
    void resume(int64_t now) {
        std::lock_guard<std::mutex> g(world);
        if (phase != Paused) return;
        clockValid = false;
        mixer.play(now - (int64_t)(pausedAt_ * 1e9));
        phase = Playing;
    }
    void stop() {
        std::lock_guard<std::mutex> g(world);
        phase = Idle;
        mixer.stop();
    }

    // Вызывать под world. now: монотонные наносекунды.
    void update(int64_t now) { update_(now); }

private:
    double pausedAt_ = 0;

    void forget(int id) {
        const int lane = pointerLane[id];
        pointerLane[id] = -1;
        if (--fingers[lane] <= 0) { fingers[lane] = 0; laneDown[lane] = false; }
    }
    void resetInput() {
        Input drop;
        while (inputs.pop(drop)) {}
        for (int& p : pointerLane) p = -1;
        for (int i = 0; i < 4; i++) { fingers[i] = 0; laneDown[i] = false; }
    }
    void sound(const Note& n) {
        if (n.sample >= 0) { mixer.trigger(n.sample); return; }
        mixer.trigger(0);
        if (n.bits & 2) mixer.trigger(1);
        if (n.bits & 4) mixer.trigger(2);
        if (n.bits & 8) mixer.trigger(3);
    }
    void update_(int64_t now) {
        if (phase != Playing) return;
        syncClock();
        Input in;
        while (inputs.pop(in)) {
            if (in.down) {
                if (const Note* n = session.press(in.lane, songTime(in.ns))) sound(*n);
            } else session.release(in.lane, songTime(in.ns));
        }
        // 20 мс запаса: событие касания может дойти чуть позже своего времени.
        session.update(songTime(now) - .02);
        if (session.failed()) { phase = Failed; mixer.stop(); }
        else if (songTime(now) > session.chart.end) { phase = Finished; mixer.stop(); }
    }
};

}  // namespace bm
