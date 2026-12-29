// Картинки из Kotlin: атлас шрифта и изображения скина (RGBA с предумноженной альфой).
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

// Слоты: ноты 0..3, головы LN 4..7, тела 8..11, клавиши 12..15, нажатые 16..19, оценки 20..25, шрифт 26.
constexpr int kImages = 27, kFontSlot = 26;
struct Image { std::vector<uint8_t> px; int w = 0, h = 0; };
struct Glyph { int cp; float advance; };

struct Assets {
    std::mutex m;
    Image img[kImages];
    std::vector<Glyph> glyphs;  // по порядку ячеек атласа: 16 в ряд, 80x80, кегль 64
    std::atomic<int> generation{1};
};
