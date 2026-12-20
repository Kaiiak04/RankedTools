#pragma once

#include "recommendation.hpp"
#include <cstdint>

namespace rankedpractice {

struct AbilityPoint {
    double stars{}, points{}, weight{};
};

struct AbilityChart {
    std::vector<AbilityPoint> scores;
    std::vector<AbilityPoint> curve;
    double minObservedStars{}, maxObservedStars{}, maxStars{4.0};
    bool complexityAxis{false};
};

// Shows posted raw PP or AP with a recency-weighted trend over the observed range.
AbilityChart BuildAbilityChart(const std::vector<MapEntry>& scores, bool complexityAxis = false,
                              RatingSystem system = RatingSystem::BeatLeader);

struct ChartBitmap {
    int width{1024}, height{576};
    // RGBA, bottom row first, matching Unity's texture upload order.
    std::vector<uint8_t> pixels;
};
ChartBitmap RenderAbilityChart(const AbilityChart& chart);

} // namespace rankedpractice
