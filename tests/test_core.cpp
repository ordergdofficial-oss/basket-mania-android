#include <cassert>
#include <cstring>
#include <iostream>
#include "engine.h"
#include "lan.h"
#include "synth.h"
using namespace bm;

static Note mk(int lane, double t, double e = 0) {
    Note n;
    n.lane = lane; n.t = t; n.e = e; n.hold = e > t;
    return n;
}
static Chart chartOf(std::vector<Note> notes) {
    Chart c;
    c.notes = std::move(notes);
    c.end = 6.5;
    return c;
}

// Гоняет движок по виртуальному времени; acts(song, now) изображает пальцы.
template <class F>
static bool run(Engine& e, int64_t T0, double until, F acts) {
    static float buf[192 * 2];
    int64_t frame = 0;
    bool sound = false;
    for (int64_t now = T0 - 100000000; now < T0 + (int64_t)(until * 1e9); now += 4000000) {
        e.mixer.render(buf, 192, frame, frame, now + 10000000);  // кадр frame прозвучит через 10 мс
        frame += 192;
        for (float v : buf) sound |= v != 0;
        acts((now - T0) * 1e-9, now);
        std::lock_guard<std::mutex> g(e.world);
        e.update(now);
    }
    return sound;
}

int main(int argc, char**) {
    if (argc > 1) {  // выгрузка встроенных треков для сверки с JS
        for (int i = 0; i < 3; i++) {
            Chart c = buildTrack(i);
            for (const Note& n : c.notes) printf("%d %d %.4f %.4f %d\n", i, n.lane, n.t, n.e, (int)n.hold);
        }
        return 0;
    }
    Session s;
    s.load(chartOf({mk(0, 1), mk(1, 1.5, 2.45), mk(3, 4)}));
    assert(s.press(0, 1.0));
    s.press(1, 1.51); s.release(1, 2.45);
    s.press(3, 4.0); s.update(5);
    assert(s.counts[0] == 3 && s.maxCombo == 3 && s.score == 1000000 && s.accuracy() == 100 && s.errs.size() == 3);
    s.reset(true, false);
    s.press(0, 1.0); s.press(1, 1.5); s.release(1, 2.45); s.press(3, 4.0);
    assert(s.score == 1000000);
    s.reset(false, false);
    s.press(1, 1.5); s.release(1, 1.8);  // срыв
    assert(s.combo == 0 && s.last == 6);

    static Engine e;
    e.mixer.rate = 48000;
    Pcm music;
    music.rate = 44100;
    music.data.assign(44100 * 8, 0);
    const int64_t T0 = 5000000000;

    // Четыре одновременные ноты, потом длинная + три обычные поверх неё.
    e.mixer.load(music, makeHitSounds(48000, .5), 1);
    e.session.load(chartOf({mk(0, 1), mk(1, 1), mk(2, 1), mk(3, 1), mk(0, 2, 3.5), mk(1, 2.5), mk(2, 2.5), mk(3, 2.5)}));
    e.start(T0, 0, false, false, false, View{});
    int step = 0;
    bool sound = run(e, T0, 7, [&](double t, int64_t now) {
        if (step == 0 && t >= 1) { for (int i = 0; i < 4; i++) e.pointerDown(i, i, T0 + 1000000000); step++; }
        if (step == 1 && t >= 1.1) { for (int i = 0; i < 4; i++) e.pointerUp(i, now); step++; }
        if (step == 2 && t >= 2) { e.pointerDown(0, 0, now); step++; }
        if (step == 3 && t >= 2.5) { for (int i = 1; i < 4; i++) e.pointerDown(i, i, now); step++; }
        if (step == 4 && t >= 2.6) { for (int i = 1; i < 4; i++) e.pointerUp(i, now); step++; }
        if (step == 5 && t >= 3.5) { e.pointerUp(0, now); step++; }
    });
    printf("4 пальца: combo=%d miss=%d\n", e.session.maxCombo, e.session.counts[5]);
    assert(sound && e.phase == Finished && e.session.maxCombo == 8 && e.session.counts[5] == 0);

    // Android отменил все касания во время удержания: длинная нота не должна сорваться.
    e.session.load(chartOf({mk(0, 1, 3), mk(1, 1.5)}));
    e.start(T0, 0, false, false, false, View{});
    step = 0;
    run(e, T0, 7, [&](double t, int64_t now) {
        if (step == 0 && t >= 1) { e.pointerDown(0, 0, now); step++; }
        if (step == 1 && t >= 1.5) { e.pointerDown(1, 1, now); step++; }
        if (step == 2 && t >= 1.6) { e.cancelAll(); step++; }
    });
    assert(e.systemCancels == 1 && e.session.maxCombo == 2 && e.session.counts[5] == 0 && e.session.last != 6);

    // Пауза замораживает позицию, после неё игра продолжается с того же места.
    e.session.load(chartOf({mk(0, 1), mk(1, 3)}));
    e.start(T0, 0, false, false, false, View{});
    step = 0;
    run(e, T0, 12, [&](double t, int64_t now) {
        if (step == 0 && t >= 1) { e.pointerDown(0, 0, now); e.pointerUp(0, now); step++; }
        if (step == 1 && t >= 2) { e.pause(now); assert(e.phase == Paused); step++; }
        if (step == 2 && t >= 6) { e.resume(now); step++; }
        if (step == 3 && t >= 7) { e.pointerDown(1, 1, now); e.pointerUp(1, now); step++; }  // 3 с + 4 с паузы
    });
    assert(e.session.counts[5] == 0 && e.session.maxCombo == 2 && e.phase == Finished);

    // Мод скорости 1.5x: музыка идёт быстрее, начало всё так же ровно в T0.
    static Mixer m;
    m.rate = 48000;
    Pcm ramp;
    ramp.rate = 48000;
    for (int i = 0; i < 2000; i++) ramp.data.push_back((int16_t)i);
    m.load(ramp, {}, 1.5);
    m.play(1000000000);
    static float out[960];
    m.render(out, 480, 47760, 47760, 995000000);
    assert(out[239 * 2] == 0 && std::fabs(out[340 * 2] - 150 / 32768.f * .8f) < 1e-5);

    for (int i = 0; i < 3; i++) assert(renderTrack(i).frames() > 44100 * 50);
    View v;
    assert(laneAt(195 - 100, 390, 844, v) == 0 && laneAt(195 + 100, 390, 844, v) == 3 && laneAt(1, 390, 844, v) == -1);

    // Сеть: поиск, подключение, часы, длинные сообщения.
    Lan host, guest;
    assert(host.host("Phone A", "4271", 47999));
    auto found = Lan::discover(600, 47999, "127.0.0.1");
    assert(!found.empty() && found[0].find("|4271|Phone A") != std::string::npos);
    int port = host.hostPort();
    const std::string big(200000, 'x');
    std::thread server([&] {
        assert(host.accept());
        std::string line;
        assert(host.recv(line) && line == "hello");
        assert(host.send(big) && host.send("after"));
    });
    assert(guest.connect("127.0.0.1", port));
    for (int i = 0; i < 4; i++) guest.ping();
    guest.send("hello");
    std::string line;
    assert(guest.recv(line) && line == big);
    assert(guest.recv(line) && line == "after");
    server.join();
    assert(std::llabs(guest.offset()) < 5000000 && guest.rttMs() < 20);
    host.close();
    assert(!guest.recv(line));
    puts("OK");
}
