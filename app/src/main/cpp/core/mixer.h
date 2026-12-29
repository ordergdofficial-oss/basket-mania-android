// Свой микшер и единые часы. render() вызывается из аудиоколбэка: без выделений и без ожиданий.
#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>
#include "lockfree.h"

namespace bm {

struct Pcm {
    std::vector<int16_t> data;
    int rate = 44100, channels = 1;
    size_t frames() const { return data.size() / channels; }
};

class Mixer {
    std::mutex swap_;  // колбэк только try_lock
    Pcm music_;
    std::vector<Pcm> bank_;  // сэмплы хитсаундов, моно
    double speed_ = 1;       // мод скорости трека
    Spsc<int, 128> sfx_;
    struct Voice { double at = 0; int id = -1; } voices_[32];
    int64_t startFrame_ = 0;
    bool started_ = false;
    int64_t startNs_ = 0;  // локальное монотонное время позиции 0; под swap_
    std::atomic<bool> playing_{false};
    std::atomic<double> offset_{0};  // позиция песни = монотонное время (с) + offset_

public:
    std::atomic<float> musicGain{.8f}, sfxGain{1};
    int rate = 48000;  // частота устройства, задаётся до запуска потока

    void load(Pcm music, std::vector<Pcm> bank, double speed) {
        std::lock_guard<std::mutex> g(swap_);
        playing_ = false;
        music_ = std::move(music);
        bank_ = std::move(bank);
        speed_ = speed > 0 ? speed : 1;
        for (auto& v : voices_) v.id = -1;
    }
    // Время в прошлом тоже годится: так продолжаем после паузы.
    void play(int64_t startNs) {
        std::lock_guard<std::mutex> g(swap_);
        startNs_ = startNs;
        started_ = false;
        offset_ = -startNs * 1e-9;
        playing_ = true;
    }
    void stop() { playing_ = false; }
    bool playing() const { return playing_; }
    // Переоткрытие звукового устройства: заново привязать начало к номеру кадра.
    void restartStream() { std::lock_guard<std::mutex> g(swap_); started_ = false; }
    // Только из потока обновления (под замком мира), это единственный писатель.
    void trigger(int id) { sfx_.push(id); }

    double offsetRaw() const { return offset_.load(std::memory_order_relaxed); }

    // out: стерео float. refFrame выходит из динамика в момент refNs (по getTimestamp);
    // firstFrame: номер первого кадра этого буфера.
    void render(float* out, int frames, int64_t firstFrame, int64_t refFrame, int64_t refNs) {
        for (int i = 0; i < frames * 2; i++) out[i] = 0;
        std::unique_lock<std::mutex> g(swap_, std::try_to_lock);
        if (!g.owns_lock()) return;
        int id;
        while (sfx_.pop(id))
            for (auto& v : voices_)
                if (v.id < 0) { v = {0, id}; break; }
        for (auto& v : voices_) {
            if (v.id < 0) continue;
            if (v.id >= (int)bank_.size()) { v.id = -1; continue; }
            const Pcm& s = bank_[v.id];
            const double step = s.rate / (double)rate;
            const size_t total = s.frames();
            for (int i = 0; i < frames; i++, v.at += step) {
                size_t a = (size_t)v.at;
                if (a + 1 >= total) { v.id = -1; break; }
                float k = (float)(v.at - a), x = (s.data[a] + (s.data[a + 1] - s.data[a]) * k) / 32768.f * sfxGain;
                out[i * 2] += x;
                out[i * 2 + 1] += x;
            }
        }
        if (playing_) {
            if (!started_) {
                startFrame_ = refFrame + std::llround((startNs_ - refNs) * 1e-9 * rate);
                started_ = true;
            }
            // Положение песни на выходе динамика как функция времени.
            offset_.store((refFrame - startFrame_) / (double)rate - refNs * 1e-9, std::memory_order_relaxed);
            const double step = music_.rate * speed_ / rate;
            const size_t total = music_.frames();
            const int ch = music_.channels;
            for (int i = 0; i < frames; i++) {
                int64_t f = firstFrame + i - startFrame_;
                if (f < 0) continue;
                double src = f * step;  // из номера кадра, поэтому без накопления дрейфа
                size_t a = (size_t)src;
                if (a + 1 >= total) break;
                float k = (float)(src - a);
                for (int c = 0; c < 2; c++) {
                    int sc = ch == 1 ? 0 : c;
                    float x = music_.data[a * ch + sc], y = music_.data[(a + 1) * ch + sc];
                    out[i * 2 + c] += (x + (y - x) * k) / 32768.f * musicGain;
                }
            }
        }
        for (int i = 0; i < frames * 2; i++) out[i] = out[i] > 1 ? 1 : out[i] < -1 ? -1 : out[i];
    }
};

}  // namespace bm
