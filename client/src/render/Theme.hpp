#pragma once

#include <algorithm>
#include <cstdint>

namespace sr {

struct Color {
    uint8_t r, g, b, a = 255;
};

struct OledTheme {
    const char* name;
    bool isDark;
    Color bg;
    Color surface;
    Color surfaceAlt;
    Color border;
    Color text;
    Color muted;
    Color accent;
    Color highlights[4]; // Amarelo, Verde, Azul, Rosa
};

inline constexpr int kThemeCount = 6;

inline constexpr OledTheme kThemes[kThemeCount] = {
    // 0: OLED Carvão (Anti-Smear) - padrão escuro
    {
        "OLED Carvão",
        true,
        {0x12, 0x12, 0x16, 255},
        {0x1B, 0x1B, 0x22, 255},
        {0x24, 0x24, 0x2E, 255},
        {0x32, 0x32, 0x40, 255},
        {0xDC, 0xDC, 0xE0, 255},
        {0x7E, 0x7E, 0x8A, 255},
        {0x7A, 0xAE, 0xFF, 255},
        {
            {0xD6, 0xB4, 0x40, 95},
            {0x44, 0xB5, 0x78, 95},
            {0x4C, 0x8D, 0xFF, 100},
            {0xD9, 0x6A, 0x9B, 95}
        }
    },
    // 1: OLED Preto Puro - máxima economia de energia
    {
        "OLED Preto Puro",
        true,
        {0x00, 0x00, 0x00, 255},
        {0x0F, 0x0F, 0x12, 255},
        {0x1A, 0x1A, 0x20, 255},
        {0x26, 0x26, 0x2E, 255},
        {0xD4, 0xD4, 0xD4, 255},
        {0x70, 0x70, 0x70, 255},
        {0x6B, 0xA4, 0xFF, 255},
        {
            {0xC9, 0xA6, 0x36, 95},
            {0x3B, 0xA3, 0x6A, 95},
            {0x4C, 0x8D, 0xFF, 100},
            {0xC9, 0x5E, 0x8E, 95}
        }
    },
    // 2: Noturno Âmbar - zero luz azul extremo
    {
        "Noturno Âmbar",
        true,
        {0x00, 0x00, 0x00, 255},
        {0x16, 0x10, 0x0A, 255},
        {0x24, 0x1A, 0x10, 255},
        {0x36, 0x26, 0x16, 255},
        {0xE5, 0xA9, 0x5A, 255},
        {0x8C, 0x67, 0x36, 255},
        {0xFF, 0xB8, 0x6C, 255},
        {
            {0xE5, 0xA9, 0x5A, 85},
            {0xA8, 0x9F, 0x52, 85},
            {0xC9, 0x83, 0x4B, 90},
            {0xB8, 0x65, 0x4A, 85}
        }
    },
    // 3: Sépia Clássico
    {
        "Sépia Clássico",
        false,
        {0xF4, 0xEC, 0xD8, 255},
        {0xEA, 0xDF, 0xC4, 255},
        {0xDE, 0xD2, 0xB4, 255},
        {0xC8, 0xBA, 0x9A, 255},
        {0x2B, 0x26, 0x20, 255},
        {0x7A, 0x70, 0x62, 255},
        {0x8B, 0x45, 0x13, 255},
        {
            {0xF5, 0xD5, 0x67, 130},
            {0x88, 0xD1, 0x9E, 120},
            {0x8E, 0xC2, 0xF5, 125},
            {0xF0, 0xA3, 0xBE, 125}
        }
    },
    // 4: Papel Dia (E-Ink Carta / Papel Algodão Fosco)
    {
        "Papel Dia",
        false,
        {0xEF, 0xE7, 0xD4, 255}, // Folha de livro fosca creme-algodão
        {0xE5, 0xDC, 0xC6, 255},
        {0xD9, 0xCE, 0xB4, 255},
        {0xC3, 0xB6, 0x99, 255},
        {0x2E, 0x2A, 0x25, 255}, // Tinta impressa carvão-quente
        {0x75, 0x6C, 0x5E, 255},
        {0x6E, 0x47, 0x20, 255},
        {
            {0xF0, 0xCF, 0x5B, 125},
            {0x84, 0xC9, 0x98, 115},
            {0x89, 0xBC, 0xED, 120},
            {0xE8, 0x9E, 0xB8, 120}
        }
    },
    // 5: Papel Noite (E-Ink Dark / Ardósia Fosca Quente Anti-Smear)
    {
        "Papel Noite",
        true,
        {0x17, 0x15, 0x12, 255}, // Grafite orgânico quente (evita black smear e reflexo)
        {0x21, 0x1E, 0x1A, 255},
        {0x2B, 0x27, 0x21, 255},
        {0x3B, 0x35, 0x2D, 255},
        {0xCE, 0xBF, 0xA4, 255}, // Tinta pergaminho suave sem halation
        {0x85, 0x7A, 0x67, 255},
        {0xD9, 0x9B, 0x52, 255},
        {
            {0xD1, 0xA8, 0x45, 90},
            {0x4E, 0xA8, 0x75, 90},
            {0x5A, 0x8F, 0xD6, 95},
            {0xC9, 0x6B, 0x8B, 90}
        }
    }
};

inline const OledTheme& getTheme(int index) {
    if (index < 0 || index >= kThemeCount) return kThemes[0];
    return kThemes[index];
}

inline Color applyInkContrast(Color fg, Color bg, float contrast) {
    contrast = std::clamp(contrast, 0.70f, 1.20f);
    auto adj = [contrast](uint8_t f, uint8_t b) -> uint8_t {
        float val = static_cast<float>(b) + (static_cast<float>(f) - static_cast<float>(b)) * contrast;
        return static_cast<uint8_t>(std::clamp(val, 0.0f, 255.0f));
    };
    return Color{adj(fg.r, bg.r), adj(fg.g, bg.g), adj(fg.b, bg.b), fg.a};
}

} // namespace sr
