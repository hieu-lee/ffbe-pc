// Text pictures with the layout of Android's StaticLayout, as Cocos2dxBitmap makes them.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct TextRequest {
    std::string text, font;
    int size = 0;
    float line_spacing = 1;
    std::array<uint8_t, 4> color{};  // red, green, blue, alpha
    int align = 0;                   // low 4 bits horizontal: 1 left, 2 right, 3 centre; high 4 bits vertical: 1 top, 2 bottom, 3 centre
    int width = 0, height = 0;       // 0: as large as the text
    bool stroke = false;
    std::array<uint8_t, 4> stroke_color{};
    float stroke_size = 0;
    bool wrap = true;
    int overflow = 0;  // 1 clamp, 2 shrink
};
struct TextBitmap {
    int width = 0, height = 0;
    std::vector<uint8_t> pixels;  // premultiplied RGBA
};
bool draw_text(const TextRequest& request, TextBitmap& out);
void measure_text(const std::string& text, const std::string& font, int size, float& width, float& height);
int font_size_for_height(int height);
