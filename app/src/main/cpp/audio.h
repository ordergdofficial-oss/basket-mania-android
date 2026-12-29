// Oboe: низкая задержка, эксклюзивный доступ, колбэк в свой микшер.
#pragma once
#include <oboe/Oboe.h>
#include <cstdio>
#include <memory>
#include <mutex>
#include "core/lan.h"  // monoNs
#include "core/mixer.h"

class Audio : public oboe::AudioStreamDataCallback, public oboe::AudioStreamErrorCallback {
    bm::Mixer& mixer_;
    std::shared_ptr<oboe::AudioStream> stream_;
    std::mutex m_;
    bool wanted_ = false;

    bool openLocked() {
        oboe::AudioStreamBuilder b;
        b.setDirection(oboe::Direction::Output)
            ->setPerformanceMode(oboe::PerformanceMode::LowLatency)
            ->setSharingMode(oboe::SharingMode::Exclusive)
            ->setUsage(oboe::Usage::Game)
            ->setFormat(oboe::AudioFormat::Float)
            ->setFormatConversionAllowed(true)
            ->setChannelCount(2)
            ->setChannelConversionAllowed(true)
            ->setDataCallback(this)
            ->setErrorCallback(this);
        if (b.openStream(stream_) != oboe::Result::OK) return false;
        mixer_.rate = stream_->getSampleRate();
        stream_->setBufferSizeInFrames(stream_->getFramesPerBurst() * 2);
        mixer_.restartStream();
        return stream_->requestStart() == oboe::Result::OK;
    }

public:
    explicit Audio(bm::Mixer& m) : mixer_(m) {}

    bool open() {
        std::lock_guard<std::mutex> g(m_);
        wanted_ = true;
        return stream_ ? true : openLocked();
    }
    void close() {
        std::shared_ptr<oboe::AudioStream> s;
        {
            std::lock_guard<std::mutex> g(m_);
            wanted_ = false;
            s.swap(stream_);
        }
        if (s) { s->stop(); s->close(); }
    }
    // Какой режим система реально дала (эксклюзивный могут и не дать).
    void info(char* out, size_t n) {
        std::lock_guard<std::mutex> g(m_);
        if (!stream_) { snprintf(out, n, "NO AUDIO"); return; }
        snprintf(out, n, "%s %s %d/%d", stream_->getSharingMode() == oboe::SharingMode::Exclusive ? "EXCL" : "SHARED",
                 stream_->getPerformanceMode() == oboe::PerformanceMode::LowLatency ? "LOWLAT" : "NORMAL",
                 stream_->getSampleRate(), stream_->getBufferSizeInFrames());
    }

    oboe::DataCallbackResult onAudioReady(oboe::AudioStream* s, void* data, int32_t frames) override {
        const int64_t first = s->getFramesWritten();
        int64_t refFrame, refNs;
        auto stamp = s->getTimestamp(CLOCK_MONOTONIC);
        if (stamp) {
            refFrame = stamp.value().position;
            refNs = stamp.value().timestamp;
        } else {
            // Пока метки времени нет: этот буфер прозвучит после уже набранного.
            refFrame = first - s->getBufferSizeInFrames();
            refNs = bm::monoNs();
        }
        mixer_.render(static_cast<float*>(data), frames, first, refFrame, refNs);
        return oboe::DataCallbackResult::Continue;
    }
    // Отключили наушники и т.п.: открыть заново.
    void onErrorAfterClose(oboe::AudioStream* s, oboe::Result) override {
        std::lock_guard<std::mutex> g(m_);
        if (stream_.get() != s) return;
        stream_.reset();
        if (wanted_) openLocked();
    }
};
