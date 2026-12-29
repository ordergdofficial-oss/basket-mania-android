// Судейство и очки, перенесены из HTML-версии. Во время игры память не выделяется.
#pragma once
#include "chart.h"

namespace bm {

struct Session {
    Chart chart;
    std::vector<int> lane[4];  // индексы нот по дорожкам
    size_t ptr[4] = {};
    double win[5] = {}, totalComboWeight = 0, comboPoints = 0, accValue = 0, accPts = 0;
    double classicRaw = 0, bonus = 100, hp = 100, errSum = 0, errSq = 0;
    int counts[6] = {}, combo = 0, maxCombo = 0, judged = 0, errN = 0, score = 0, last = -1;
    int early = 0;  // +1 рано, -1 поздно, 0 точно
    struct Err { float d; uint8_t i; double at; };
    std::vector<Err> errs;  // память выделяется заранее
    unsigned bursts = 0;    // биты дорожек: пора выпустить искры
    double lastAt = -1e9;
    bool classic = false, noFail = false;

    static double comboWeight(int k) {
        return std::min(std::max(.5, std::log((double)k) / std::log(4.0)), std::log(400.0) / std::log(4.0));
    }

    // Стандартный счёт считается всегда: по нему идут BP и при классическом подсчёте.
    int stdScore() const {
        if (!judged || chart.notes.empty()) return 0;
        double a = accValue / (305.0 * judged);
        return (int)std::lround(15e4 * comboPoints / totalComboWeight + 85e4 * std::pow(a, 2 + 2 * a) * judged / chart.notes.size());
    }

    void load(Chart c) {
        chart = std::move(c);
        for (auto& l : lane) l.clear();
        errs.reserve(chart.notes.size());
        for (size_t i = 0; i < chart.notes.size(); i++) lane[chart.notes[i].lane].push_back((int)i);
        reset(false, false);
    }

    void reset(bool classicMode, bool nofail) {
        classic = classicMode;
        noFail = nofail;
        for (Note& n : chart.notes) n.st = Waiting;
        for (auto& p : ptr) p = 0;
        for (int& c : counts) c = 0;
        const double od = chart.od;
        const double w[5] = {16, 64 - 3 * od, 97 - 3 * od, 127 - 3 * od, 151 - 3 * od};
        for (int i = 0; i < 5; i++) win[i] = w[i];
        totalComboWeight = 0;
        for (size_t k = 1; k <= chart.notes.size(); k++) totalComboWeight += 300 * comboWeight((int)k);
        comboPoints = accValue = accPts = classicRaw = errSum = errSq = 0;
        bonus = hp = 100;
        combo = maxCombo = judged = errN = score = early = 0;
        last = -1;
        lastAt = -1e9;
        errs.clear();
        bursts = 0;
    }

    double accuracy() const { return judged ? accPts / judged * 100 : 100; }
    double meanError() const { return errN ? errSum / errN : 0; }  // мс, плюс = рано
    double unstableRate() const {
        if (!errN) return 0;
        double m = meanError();
        return 10 * std::sqrt(std::max(0.0, errSq / errN - m * m));
    }

    // d = (время ноты − время нажатия), мс
    void apply(int i, double d, double t) {
        static const double ACC[6] = {1, 1, .66, .33, .16, 0};
        static const double BASE[5] = {300, 300, 200, 100, 50}, ACCV[6] = {305, 300, 200, 100, 50, 0};
        static const double CV[6] = {320, 300, 200, 100, 50, 0}, BV[6] = {32, 32, 16, 8, 4, 0};
        static const double STEP[5] = {2, 1, -8, -24, -44};
        const double N = (double)chart.notes.size();
        counts[i]++;
        judged++;
        accPts += ACC[i];
        if (i == 5) { combo = 0; hp -= 9; }
        else {
            combo++;
            maxCombo = std::max(maxCombo, combo);
            hp = std::min(100.0, hp + (i < 3 ? 1.2 : i == 3 ? 0 : -3));
            if (errs.size() < errs.capacity()) errs.push_back({(float)d, (uint8_t)i, t});
            errN++;
            errSum += d;
            errSq += d * d;
        }
        last = i;
        lastAt = t;
        early = (i > 0 && i < 5) ? (d > 0 ? 1 : -1) : 0;
        if (i < 5) comboPoints += BASE[i] * comboWeight(combo);
        accValue += ACCV[i];
        if (classic) {
            bonus = i == 5 ? 0 : std::clamp(bonus + STEP[i], 0.0, 100.0);
            classicRaw += 5e5 / N * (CV[i] + BV[i] * std::sqrt(bonus)) / 320;
            score = (int)std::lround(classicRaw);
        } else {
            score = stdScore();
        }
    }

    Note* front(int l) { return ptr[l] < lane[l].size() ? &chart.notes[lane[l][ptr[l]]] : nullptr; }

    // Возвращает взятую ноту (для звука и искр) или nullptr.
    const Note* press(int l, double t) {
        Note* n = front(l);
        if (!n || n->st != Waiting) return nullptr;
        double d = (n->t - t) * 1000;
        if (d > win[4] + 37) return nullptr;
        int i = 0;
        while (i < 5 && std::fabs(d) > win[i]) i++;
        if (i == 5) {
            if (d > 0) { n->st = Missed; apply(5, d, t); ptr[l]++; }
            return nullptr;
        }
        apply(i, d, t);
        bursts |= 1u << l;
        n->judge = (uint8_t)i;
        if (n->hold) n->st = Held;
        else { n->st = Hit; ptr[l]++; }
        return n;
    }

    void release(int l, double t) {
        static const double ACC[5] = {1, 1, .66, .33, .16};
        Note* n = front(l);
        if (!n || n->st != Held) return;
        if (n->e - t > .12) {
            n->st = Broken;
            combo = 0;
            hp -= 6;
            accPts -= ACC[n->judge] * .5;
            last = 6;  // СРЫВ
            early = 0;
            lastAt = t;
        } else n->st = Hit;
        ptr[l]++;
    }

    void update(double t) {
        for (int l = 0; l < 4; l++) {
            while (Note* n = front(l)) {
                if (n->st == Held && t >= n->e) { n->st = Hit; bursts |= 1u << l; ptr[l]++; continue; }
                if (n->st == Waiting && t - n->t > win[4] / 1000) { n->st = Missed; apply(5, -999, t); ptr[l]++; continue; }
                break;
            }
        }
    }
    bool failed() const { return hp <= 0 && !noFail; }
};

}  // namespace bm
