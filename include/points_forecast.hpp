#pragma once

#include <cmath>

namespace rankedpractice {

struct PointsForecast {
    double points{};
    double weight{};
};

struct ProjectedScore {
    double accuracy{};
    double points{};
};

template<class ScoreAtAccuracy>
ProjectedScore ProjectPoints(ScoreAtAccuracy scoreAt, double fallbackAccuracy, PointsForecast forecast) {
    if (forecast.weight <= 0.0) return {fallbackAccuracy, scoreAt(fallbackAccuracy)};
    const double desired = forecast.weight >= 1.0 ? forecast.points
        : std::lerp(scoreAt(fallbackAccuracy), forecast.points, forecast.weight);
    constexpr double minAccuracy = 0.55, maxAccuracy = 0.999;
    const double maximum = scoreAt(maxAccuracy);
    if (maximum <= 0.0 || desired < scoreAt(minAccuracy)) return {};
    if (desired >= maximum) return {maxAccuracy, maximum};

    // Invert the chart's scoring rule so the displayed accuracy and points agree.
    double low = minAccuracy, high = maxAccuracy;
    for (int i = 0; i < 26; ++i) {
        const double middle = (low + high) * 0.5;
        if (scoreAt(middle) <= desired) low = middle;
        else high = middle;
    }
    return {low, scoreAt(low)};
}

} // namespace rankedpractice
