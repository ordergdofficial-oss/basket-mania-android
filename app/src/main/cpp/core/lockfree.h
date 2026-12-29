// Очередь без блокировок: один писатель, один читатель.
#pragma once
#include <atomic>
#include <cstddef>

namespace bm {

template <class T, size_t N>
class Spsc {
    T data_[N];
    std::atomic<size_t> head_{0}, tail_{0};
public:
    bool push(const T& v) {
        size_t h = head_.load(std::memory_order_relaxed);
        if (h - tail_.load(std::memory_order_acquire) == N) return false;
        data_[h % N] = v;
        head_.store(h + 1, std::memory_order_release);
        return true;
    }
    bool pop(T& v) {
        size_t t = tail_.load(std::memory_order_relaxed);
        if (t == head_.load(std::memory_order_acquire)) return false;
        v = data_[t % N];
        tail_.store(t + 1, std::memory_order_release);
        return true;
    }
};

}  // namespace bm
