// Встроенная музыка и щелчок: рендер в PCM заранее, чтобы в игре ничего не создавать.
#pragma once
#include "chart.h"
#include "mixer.h"

namespace bm {

enum Wave { Sine, Triangle, Saw, Square, Noise };

struct Synth {
    std::vector<float> buf;
    int rate;
    Rng rng{1};
    Synth(int r, double seconds) : buf((size_t)(seconds * r) + 1, 0.f), rate(r) {}

    // Для шума f0 — частота среза фильтра высоких частот.
    void tone(Wave w, double f0, double t, double d, double v, double f1 = 0) {
        size_t a = (size_t)(t * rate), n = (size_t)(d * rate);
        double phase = 0, hpA = std::exp(-2 * M_PI * f0 / rate), prevX = 0, prevY = 0;
        for (size_t i = 0; i < n && a + i < buf.size(); i++) {
            double s = i / (double)rate, att = w == Noise ? 0 : .006;
            double env = s < att ? v * s / att : v * std::pow(.0001 / v, (s - att) / (d - att));
            double x;
            if (w == Noise) {
                double in = rng.next() * 2 - 1;
                prevY = hpA * (prevY + in - prevX);
                prevX = in;
                x = prevY;
            } else {
                double f = f1 > 0 ? f0 * std::pow(f1 / f0, s / d) : f0;
                phase += f / rate;
                phase -= std::floor(phase);
                x = w == Sine ? std::sin(2 * M_PI * phase)
                  : w == Square ? (phase < .5 ? 1 : -1)
                  : w == Saw ? 2 * phase - 1
                  : 4 * std::fabs(phase - .5) - 1;
            }
            buf[a + i] += (float)(x * env);
        }
    }
    Pcm pcm(double gain) const {
        Pcm p;
        p.rate = rate;
        p.data.resize(buf.size());
        for (size_t i = 0; i < buf.size(); i++) p.data[i] = (int16_t)(std::tanh(buf[i] * gain) * 32000);
        return p;
    }
};

// Банк 0..3: щелчок, свист, финиш, хлопок. hv = громкость хитсаундов из настроек.
inline std::vector<Pcm> makeHitSounds(int rate, double hv) {
    Synth tick(rate, .045), whistle(rate, .13), finish(rate, .36), clap(rate, .1);
    tick.tone(Sine, 1500, 0, .04, hv * .4 + .002);
    whistle.tone(Sine, 2400, 0, .12, hv * .4 + .002);
    finish.tone(Noise, 5000, 0, .35, hv * .5 + .001);
    clap.tone(Noise, 2000, 0, .09, hv * .6 + .001);
    return {tick.pcm(1), whistle.pcm(1), finish.pcm(1), clap.pcm(1)};
}

inline Pcm renderTrack(int index) {
    const int rate = 44100;
    const Track& T = TRACKS[index];
    std::vector<MelodyNote> melody;
    Chart chart = buildTrack(index, &melody);
    static const int SC[10] = {0, 3, 5, 7, 10, 12, 15, 17, 19, 22};
    static const int ROOT[4] = {0, -4, 3, -2}, CHORD[4][4] = {{0, 3, 7, 12}, {0, 4, 7, 12}, {0, 4, 7, 12}, {0, 4, 7, 12}};
    const double sd = 60.0 / T.bpm / 4, k = std::pow(2.0, T.key / 12.0);
    Synth s(rate, chart.end + 1);
    size_t m = 0;
    for (int step = 0; step < T.bars * 16; step++) {
        double t = step * sd;
        if (t > chart.end) break;
        int bar = step >> 4, p = step & 15, c = bar % 4;
        if (p % 8 == 0 || (T.four && p % 4 == 0) || (p == 10 && bar % 2)) s.tone(Sine, 150, t, .22, .95, 42);
        if (p == 4 || p == 12) { s.tone(Noise, 1800, t, .14, .35); s.tone(Triangle, 210, t, .1, .25); }
        if (p % 2 == 0) s.tone(Noise, 7500, t, p % 4 == 2 ? .08 : .035, p % 4 == 2 ? .16 : .1);
        if (p % 4 == 0 || p == 6 || p == 14) {
            double f = 110 * k * std::pow(2.0, ROOT[c] / 12.0);
            s.tone(Triangle, f, t, sd * 3, .4);
            s.tone(Saw, f, t, sd * 2, .08);
        }
        if (bar >= 2 && p % 2 == 0) s.tone(Square, 220 * k * std::pow(2.0, (ROOT[c] + CHORD[c][(p >> 1) % 4]) / 12.0), t, .12, .035);
        while (m < melody.size() && melody[m].step < step) m++;
        if (m < melody.size() && melody[m].step == step) {
            double f = 262 * k * std::pow(2.0, SC[melody[m].idx] / 12.0), d = std::max(melody[m].len * sd * .95, .14);
            s.tone(Square, f, t, d, .07);
            s.tone(Sine, f * 2, t, d, .035);
        }
    }
    return s.pcm(.8);
}

}  // namespace bm
