#include "ability_chart.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <string>

namespace rankedpractice {
namespace {
using Color = std::array<uint8_t, 4>;
constexpr Color background{12, 20, 36, 255}, grid{40, 57, 78, 255};
constexpr Color labels{211, 226, 240, 255}, lineColor{0, 211, 255, 255}, peakColor{255, 196, 90, 255};

// Small bitmap glyphs keep texture generation independent of Unity/font assets.
std::array<uint8_t, 7> Glyph(char c) {
    switch (c) {
        case '0': return {14,17,19,21,25,17,14}; case '1': return {4,12,4,4,4,4,14};
        case '2': return {14,17,1,2,4,8,31}; case '3': return {30,1,1,14,1,1,30};
        case '4': return {2,6,10,18,31,2,2}; case '5': return {31,16,16,30,1,1,30};
        case '6': return {14,16,16,30,17,17,14}; case '7': return {31,1,2,4,8,8,8};
        case '8': return {14,17,17,14,17,17,14}; case '9': return {14,17,17,15,1,1,14};
        case '-': return {0,0,0,31,0,0,0}; case '+': return {0,4,4,31,4,4,0};
        case '.': return {0,0,0,0,0,12,12};
        case 'A': return {14,17,17,31,17,17,17}; case 'C': return {14,17,16,16,16,17,14};
        case 'E': return {31,16,16,30,16,16,31}; case 'F': return {31,16,16,30,16,16,16};
        case 'I': return {14,4,4,4,4,4,14}; case 'R': return {30,17,17,30,20,18,17};
        case 'S': return {15,16,16,14,1,1,30}; case 'T': return {31,4,4,4,4,4,4};
        case 'U': return {17,17,17,17,17,17,14}; case 'Y': return {17,17,10,4,4,4,4};
        case 'O': return {14,17,17,17,17,17,14}; case 'M': return {17,27,21,21,17,17,17};
        case 'P': return {30,17,17,30,16,16,16}; case 'L': return {16,16,16,16,16,16,31};
        case 'X': return {17,17,10,4,10,17,17};
        case 'W': return {17,17,17,21,21,21,10};
        default: return {};
    }
}

class Canvas {
public:
    ChartBitmap bitmap;
    Canvas() : bitmap{} {
        bitmap.pixels.resize(bitmap.width * bitmap.height * 4);
        for (int y = 0; y < bitmap.height; ++y)
            for (int x = 0; x < bitmap.width; ++x) Pixel(x, y, background);
    }
    void Pixel(int x, int y, Color color) {
        if (x < 0 || y < 0 || x >= bitmap.width || y >= bitmap.height) return;
        const auto i = (y * bitmap.width + x) * 4;
        for (int channel = 0; channel < 4; ++channel) bitmap.pixels[i + channel] = color[channel];
    }
    void Dot(int x, int y, int radius, Color color) {
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -radius; dx <= radius; ++dx)
                if (dx * dx + dy * dy <= radius * radius) Pixel(x + dx, y + dy, color);
    }
    void Line(int x0, int y0, int x1, int y1, Color color, int radius = 0) {
        const int steps = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
        for (int i = 0; i <= steps; ++i) {
            const double t = steps ? static_cast<double>(i) / steps : 0.0;
            const int x = std::lround(x0 + (x1 - x0) * t);
            Dot(x, std::lround(y0 + (y1 - y0) * t), radius, color);
        }
    }
    void Text(int x, int y, const std::string& value, int scale = 3) {
        for (char c : value) {
            const auto glyph = Glyph(c);
            for (int row = 0; row < 7; ++row)
                for (int col = 0; col < 5; ++col)
                    if (glyph[row] & (1 << (4 - col)))
                        for (int dy = 0; dy < scale; ++dy)
                            for (int dx = 0; dx < scale; ++dx)
                                Pixel(x + col * scale + dx, y + (6 - row) * scale + dy, labels);
            x += 6 * scale;
        }
    }
};

double PointsTickStep(double span) {
    const double target = std::max(1.0, span / 5.0);
    const double unit = std::pow(10.0, std::floor(std::log10(target)));
    for (double factor : {1.0, 2.0, 5.0}) {
        if (unit * factor >= target) return unit * factor;
    }
    return unit * 10.0;
}

std::string TickLabel(double value, int decimals = 0) {
    char label[32];
    const auto end = value < 10000
        ? std::to_chars(label, label + sizeof(label), value, std::chars_format::fixed, decimals).ptr
        : std::to_chars(label, label + sizeof(label), value, std::chars_format::general, 2).ptr;
    std::replace(label, end, 'e', 'E');
    return std::string(label, end);
}
}

ChartBitmap RenderAbilityChart(const AbilityChart& chart) {
    Canvas canvas;
    constexpr int left = 124, right = 956, bottom = 80, top = 518;
    double low = 0.0, high = 100.0;
    if (!chart.scores.empty()) {
        const auto byPoints = [](const auto& a, const auto& b) { return a.points < b.points; };
        const auto [minScore, maxScore] = std::minmax_element(chart.scores.begin(), chart.scores.end(), byPoints);
        low = minScore->points;
        high = maxScore->points;
    }
    const double pointStep = PointsTickStep(std::max(10.0, high - low));
    const double bottomPoints = std::max(0.0, std::floor(low / pointStep - 0.1) * pointStep);
    const double topPoints = std::ceil(high / pointStep + 0.1) * pointStep;
    auto x = [&](double stars) { return left + std::lround((right - left) * stars / chart.maxStars); };
    auto y = [&](double points) { return bottom + std::lround((top - bottom) * (points - bottomPoints) / (topPoints - bottomPoints)); };
    if (!chart.scores.empty()) {
        // The trend stops at the edges of the observed rating range.
        for (int px = left; px <= right; ++px) {
            const double stars = chart.maxStars * (px - left) / (right - left);
            if (stars < chart.minObservedStars || stars > chart.maxObservedStars)
                for (int py = bottom; py <= top; ++py) canvas.Pixel(px, py, {22, 31, 49, 255});
        }
    }
    const int pointTicks = std::lround((topPoints - bottomPoints) / pointStep);
    for (int tick = 0; tick <= pointTicks; ++tick) {
        const double points = bottomPoints + tick * pointStep;
        const int py = y(points);
        canvas.Line(left, py, right, py, grid);
        const auto label = TickLabel(points);
        canvas.Text(left - 12 - static_cast<int>(label.size()) * 12, py - 7, label, 2);
    }
    const double starStep = std::ceil(chart.maxStars / 12.0);
    for (double stars = 0.0; stars <= chart.maxStars; stars += starStep) {
        const int px = x(stars);
        canvas.Line(px, bottom, px, top, grid);
        const auto label = TickLabel(stars);
        canvas.Text(px - static_cast<int>(label.size()) * 9, bottom - 32, label);
    }
    canvas.Text(left, top + 25, chart.complexityAxis ? "RAW AP" : "RAW PP", 3);
    canvas.Text((left + right) / 2 - (chart.complexityAxis ? 90 : 45), 15,
                chart.complexityAxis ? "COMPLEXITY" : "STARS", 3);
    for (const auto& point : chart.scores) {
        // Fade older scores to communicate their smaller fitting weight.
        const uint8_t shade = static_cast<uint8_t>(100 + 100 * std::clamp(point.weight, 0.0, 1.0));
        canvas.Dot(x(point.stars), y(point.points), 4, {shade, shade, shade, 255});
    }
    for (size_t i = 1; i < chart.curve.size(); ++i) {
        const auto& a = chart.curve[i - 1]; const auto& b = chart.curve[i];
        canvas.Line(x(a.stars), y(a.points), x(b.stars), y(b.points), lineColor, 2);
    }
    if (!chart.curve.empty()) {
        const auto peak = std::max_element(chart.curve.begin(), chart.curve.end(),
            [](const auto& a, const auto& b) { return a.points < b.points; });
        canvas.Dot(x(peak->stars), y(peak->points), 5, peakColor);
        const auto peakLabel = TickLabel(peak->points) + (chart.complexityAxis ? " AP AT " : " PP AT ") +
            TickLabel(peak->stars, 2) + (chart.complexityAxis ? " COMPLEXITY" : " STARS");
        canvas.Text(right - static_cast<int>(peakLabel.size()) * 12, top + 27, peakLabel, 2);
    }
    return std::move(canvas.bitmap);
}
} // namespace rankedpractice
