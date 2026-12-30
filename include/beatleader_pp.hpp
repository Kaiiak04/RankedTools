#pragma once
#include "points_forecast.hpp"
#include "recommendation.hpp"

namespace rankedpractice {
// Current PPv4.1 formula, for difficulties carrying BeatLeader's noteSpan marker.
double BeatLeaderPpv4(double accuracy, const Difficulty& difficulty, double scoringMultiplier = 1.0);
ProjectedScore ProjectBeatLeaderPpv4(const Difficulty& difficulty, double fallbackAccuracy, PointsForecast forecast);
std::optional<Difficulty> BeatLeaderDifficultyAtSpeed(const Difficulty& difficulty, BeatLeaderSpeed speed);
}
