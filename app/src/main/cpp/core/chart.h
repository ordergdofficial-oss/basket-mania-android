// Карта: ноты, изменения скорости (SV), разбор .osu (только mania 4K) и встроенные треки.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace bm {

enum NoteState : uint8_t { Waiting, Held, Hit, Broken, Missed };

struct Note {
    double t = 0, e = 0;  // секунды; e используется только у long note
    int lane = 0;
    bool hold = false;
    uint8_t st = Waiting, judge = 0;
    uint8_t bits = 0;  // добавки хитсаунда из .osu: 2 свист, 4 финиш, 8 хлопок
    int sample = -1;   // свой сэмпл в банке микшера, -1 = синтезированный щелчок
};

struct Sv { double t, p, m; };

struct Chart {
    std::string title, version, audio;
    double od = 8, end = 0;
    std::vector<Note> notes;  // по возрастанию t
    std::vector<Sv> sv;       // пусто = постоянная скорость

    double pos(double t) const {
        if (sv.empty()) return t;
        auto it = std::upper_bound(sv.begin(), sv.end(), t, [](double v, const Sv& s) { return v < s.t; });
        const Sv& s = it == sv.begin() ? sv.front() : *(it - 1);
        return s.p + (t - s.t) * s.m;
    }
};

inline std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n\xEF\xBB\xBF"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

inline std::vector<std::string> split(const std::string& s, char c) {
    std::vector<std::string> out;
    size_t a = 0, b;
    while ((b = s.find(c, a)) != std::string::npos) { out.push_back(s.substr(a, b - a)); a = b + 1; }
    out.push_back(s.substr(a));
    return out;
}

inline bool parseOsu(const std::string& text, Chart& c) {
    c = Chart{};
    std::string section, title, artist;
    int mode = 0, keys = 0;
    std::vector<std::pair<double, double>> timing;  // время, beatLength
    auto num = [](const std::string& s) { return std::strtod(s.c_str(), nullptr); };
    for (const std::string& raw : split(text, '\n')) {
        std::string line = trim(raw);
        if (line.empty() || line.compare(0, 2, "//") == 0) continue;
        if (line[0] == '[') { section = line; continue; }
        if (section == "[General]" || section == "[Metadata]" || section == "[Difficulty]") {
            size_t at = line.find(':');
            if (at == std::string::npos) continue;
            std::string k = trim(line.substr(0, at)), v = trim(line.substr(at + 1));
            if (k == "AudioFilename") c.audio = v;
            else if (k == "Title") title = v;
            else if (k == "Artist") artist = v;
            else if (k == "Version") c.version = v;
            else if (k == "Mode") mode = (int)num(v);
            else if (k == "CircleSize") keys = (int)num(v);
            else if (k == "OverallDifficulty") c.od = std::clamp(num(v), 0.0, 10.0);
        } else if (section == "[TimingPoints]") {
            auto p = split(line, ',');
            if (p.size() >= 2 && std::isfinite(num(p[0])) && std::isfinite(num(p[1])))
                timing.push_back({num(p[0]) / 1000, num(p[1])});
        } else if (section == "[HitObjects]") {
            auto p = split(line, ',');
            if (p.size() < 5) continue;
            Note n;
            double x = num(p[0]);
            n.lane = std::clamp((int)std::floor(x * 4 / 512), 0, 3);
            n.t = num(p[2]) / 1000;
            if (((int)num(p[3]) & 128) && p.size() > 5) {
                n.e = num(split(p[5], ':')[0]) / 1000;
                n.hold = n.e > n.t;
            }
            if (std::isfinite(n.t) && n.t >= 0 && n.t < 3600) c.notes.push_back(n);
        }
    }
    if (mode != 3 || keys != 4 || c.notes.empty() || c.notes.size() > 100000) return false;
    c.title = artist.empty() ? title : artist + " - " + title;
    std::stable_sort(c.notes.begin(), c.notes.end(), [](const Note& a, const Note& b) { return a.t < b.t; });
    std::stable_sort(timing.begin(), timing.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    double last = 0;
    for (const Note& n : c.notes) last = std::max(last, n.hold ? n.e : n.t);
    c.end = last + 2.5;

    // Основной темп = тот, что звучит дольше всего.
    std::vector<std::pair<double, double>> red;
    for (auto& p : timing) if (p.second > 0) red.push_back(p);
    double base = 500, longest = -1e18;
    for (size_t i = 0; i < red.size(); i++) {
        double dur = (i + 1 < red.size() ? red[i + 1].first : last) - red[i].first;
        if (dur > longest) { longest = dur; base = red[i].second; }
    }
    c.sv.push_back({-10, -10, 1});
    double beat = red.empty() ? base : red[0].second;
    for (auto& p : timing) {
        double k = 1;
        if (p.second > 0) beat = p.second;
        else if (p.second < 0) k = -100 / p.second;
        Sv q = c.sv.back();
        c.sv.push_back({p.first, q.p + (p.first - q.t) * q.m, std::clamp(base / beat * k, 0.01, 10.0)});
    }
    return true;
}

// Встроенные треки: тот же генератор, что в HTML-версии (mulberry32 и те же вызовы по порядку).
struct Track { const char* name; int bpm, key; double dens, hold, jump; uint32_t seed; int bars, four; };
inline const Track TRACKS[3] = {
    {"Sky Drizzle", 104, 0, .5, .2, 0, 11, 30, 0},
    {"Basket Beat", 132, 3, .68, .12, .12, 23, 36, 1},
    {"Thunder Grid", 164, -2, .85, .1, .3, 37, 40, 1},
};

struct Rng {
    uint32_t a;
    double next() {
        a += 0x6D2B79F5u;
        uint32_t t = (a ^ (a >> 15)) * (1u | a);
        t = (t + (t ^ (t >> 7)) * (61u | t)) ^ t;
        return (t ^ (t >> 14)) / 4294967296.0;
    }
};

struct MelodyNote { int step, idx, len; };

inline Chart buildTrack(int i, std::vector<MelodyNote>* melody = nullptr) {
    const Track& T = TRACKS[i];
    Rng r{T.seed};
    const double sd = 60.0 / T.bpm / 4;
    const int steps = T.bars * 16, delta[] = {-2, -1, -1, 0, 1, 1, 2}, lens[] = {4, 6, 8};
    Chart c;
    c.title = T.name;
    c.version = "4K";
    int idx = 4, s = 32;
    while (s < steps - 24) {
        int pos = s & 15, bar = s >> 4;
        double m = (bar % 8 >= 6) ? 1.35 : 1;
        double p = (pos % 4 == 0 ? 1 : pos % 2 == 0 ? .65 : .35) * T.dens * m;
        if (r.next() < p) {
            idx = std::clamp(idx + delta[(int)(r.next() * 7)], 0, 9);
            int len = 1;
            if (pos % 4 == 0 && r.next() < T.hold) len = lens[(int)(r.next() * 3)];
            else if (r.next() < .25) len = 2;
            Note n;
            n.hold = len >= 4;
            n.lane = idx % 4;
            n.t = s * sd;
            n.e = n.hold ? (s + len) * sd - .05 : 0;
            if (melody) melody->push_back({s, idx, len});
            c.notes.push_back(n);
            if (pos % 8 == 0 && r.next() < T.jump) {
                Note o = n;
                o.lane = (n.lane + 1 + (int)(r.next() * 3)) % 4;
                c.notes.push_back(o);
            }
            s += len;
        } else s++;
    }
    std::stable_sort(c.notes.begin(), c.notes.end(), [](const Note& a, const Note& b) { return a.t < b.t; });
    double last = 0;
    for (const Note& n : c.notes) last = std::max(last, n.hold ? n.e : n.t);
    c.end = last + 2.5;
    return c;
}

}  // namespace bm
