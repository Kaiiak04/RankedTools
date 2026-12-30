#include "beatleader_pp.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace rankedpractice {
namespace {
// PPv4.1 reference: BeatLeader/beatleader-website, commit
// 12415e959374f1813120fd67b9889ee3054e715e, src/utils/beatleader/rebalanced-pp.js.
// Keep the sampled curve (including six-decimal knot rounding) consistent with
// upstream: evaluating the analytic curve directly changes interpolated PP.
constexpr std::pair<double, double> v4Base[] = {
    {0, 0},         {.6, .297},     {.65, .343},    {.7, .4},      {.75, .469},    {.8, .549},     {.825, .584},
    {.85, .627},    {.875, .675},   {.9, .727},     {.91, .76},    {.92, .804},    {.93, .861},    {.94, .926},
    {.95, 1},       {.955, 1.039},  {.96, 1.094},   {.965, 1.167}, {.97, 1.256},   {.9725, 1.315}, {.975, 1.392},
    {.9775, 1.490}, {.98, 1.618},   {.9825, 1.786}, {.985, 2.007}, {.9875, 2.303}, {.99, 2.7},     {.9925, 3.241},
    {.995, 4.01},   {.9975, 5.158}, {.999, 6.241},  {1, 7.2}};

double V4BaseValue(double x, bool smooth) {
    constexpr size_t n = std::size(v4Base);
    static const auto slopes = [] {
        std::array<double, n> result{};
        std::array<double, n - 1> h{}, d{};
        for (size_t i = 0; i + 1 < n; ++i) {
            h[i] = v4Base[i + 1].first - v4Base[i].first;
            d[i] = (v4Base[i + 1].second - v4Base[i].second) / h[i];
        }
        result.front() = d.front();
        result.back() = d.back();
        for (size_t i = 1; i + 1 < n; ++i) {
            if (d[i - 1] * d[i] <= 0)
                continue;
            const double w1 = 2 * h[i] + h[i - 1], w2 = h[i] + 2 * h[i - 1];
            result[i] = (w1 + w2) / (w1 / d[i - 1] + w2 / d[i]);
        }
        return result;
    }();
    if (x <= 0)
        return 0;
    if (x >= 1)
        return v4Base[n - 1].second;
    size_t i = 0;
    while (v4Base[i + 1].first < x)
        ++i;
    const auto [left, y0] = v4Base[i];
    const auto [right, y1] = v4Base[i + 1];
    const double h = right - left, t = (x - left) / h;
    if (!smooth)
        return y0 + t * (y1 - y0);
    const double t2 = t * t, t3 = t2 * t;
    return (2 * t3 - 3 * t2 + 1) * y0 + (t3 - 2 * t2 + t) * h * slopes[i] + (-2 * t3 + 3 * t2) * y1 +
           (t3 - t2) * h * slopes[i + 1];
}

struct V4Parameters {
    double predictedAcc, a, c, k, w, k2, p2;
};
constexpr V4Parameters v4Parameters[] = {
    {.955, 1, -5.3, 4.86, .6, 2.88, 2.46},    {.960, .99, -3, 4.3, .66, 4.8, 1.85},
    {.965, .988, -2.4, 4.5, .64, 4.5, 1.95},  {.970, .986, -2.2, 4.7, .62, 4.2, 2.05},
    {.975, .983, 0, 4.86, .6, 3.8, 2.15},     {.980, .983, 0, 4.86, .6, 3.35, 2.3},
    {.985, .985, -.6, 4.86, .6, 2.88, 2.46},  {.990, .990, 0, 4.86, .6, 2.88, 2.46},
    {.995, .990, 0, 4.86, .6, 2.88, 2.46}};
V4Parameters V4ParamsAt(double predictedAcc) {
    if (predictedAcc <= v4Parameters[0].predictedAcc)
        return v4Parameters[0];
    for (size_t i = 1; i < std::size(v4Parameters); ++i) {
        const auto &p = v4Parameters[i - 1];
        const auto &q = v4Parameters[i];
        if (predictedAcc > q.predictedAcc)
            continue;
        const double t = (predictedAcc - p.predictedAcc) / (q.predictedAcc - p.predictedAcc);
        auto mix = [t](double x, double y) { return x + t * (y - x); };
        return {predictedAcc,  mix(p.a, q.a),   mix(p.c, q.c),  mix(p.k, q.k),
                mix(p.w, q.w), mix(p.k2, q.k2), mix(p.p2, q.p2)};
    }
    return v4Parameters[std::size(v4Parameters) - 1];
}

double V4ModifiableValue(double x, const V4Parameters &p) {
    constexpr double y0 = .256;
    const double m = (1 - y0) / .35 * (1 - p.w + p.w * p.k * std::exp(p.k) / (std::exp(p.k) - 1));
    auto f2 = [&](double v) {
        return 1 + m * (v - .95) +
               (6.424 - .05 * m) * (std::exp(p.k2 * std::pow((v - .95) / .05, p.p2)) - 1) / (std::exp(p.k2) - 1);
    };
    if (x <= .6)
        return y0 / .6 * x;
    if (x <= .95) {
        const double u = (x - .6) / .35;
        return y0 + (1 - y0) * ((1 - p.w) * u + p.w * (std::exp(p.k * u) - 1) / (std::exp(p.k) - 1));
    }
    if (x <= p.a)
        return f2(x);
    const double u = (p.a - .95) / .05;
    const double s = m + (6.424 - .05 * m) * std::exp(p.k2 * std::pow(u, p.p2)) / (std::exp(p.k2) - 1) * p.k2 * p.p2 /
                             .05 * std::pow(u, p.p2 - 1);
    const double s1 = s * (1 - p.c);
    if (std::abs(p.a - 1) < 1e-9)
        return f2(p.a) + s1 * (x - p.a);
    return f2(p.a) + s1 * (x - p.a) + (s - s1) * (1 - p.a) * (1 - std::exp(-(x - p.a) / (1 - p.a)));
}

double V4Nerf(double value, double start, double reference, double minimum) {
    if (value <= 0 || value >= start)
        return 1;
    return std::clamp(1 - (1 - minimum) * std::log(start / value) / std::log(start / reference), minimum, 1.0);
}

class V4Curve {
  public:
    explicit V4Curve(const Difficulty &d) : prediction_(d.predictedAcc), params_(V4ParamsAt(prediction_)) {
        const bool active = prediction_ > .6 && prediction_ < .9995;
        modified_ = active && !(params_.a >= .9995 && params_.k == 4.86 && params_.w == .6 && params_.k2 == 2.88 &&
                                params_.p2 == 2.46);
        tilt_ = active ? .2 * d.sliderPercentage : 0;
        nerf_ = V4Nerf(d.notes, 115, 20, .8031) * V4Nerf(d.noteSpan.value_or(0), 75, 12, .9);
    }

    double Value(double x) const {
        if (!modified_ && tilt_ == 0)
            return V4BaseValue(x, false) * nerf_;
        // Only evaluate the two knots surrounding the requested accuracy. This
        // is identical to building upstream's full curve, without a per-map cache.
        double left = 0, right = 1;
        auto consider = [&](double knot) {
            if (knot <= x)
                left = std::max(left, knot);
            if (knot >= x)
                right = std::min(right, knot);
        };
        auto round6 = [](double v) { return std::round(v * 1e6) / 1e6; };
        for (const auto &point : v4Base)
            consider(round6(point.first));
        for (int i = 0; i < 71; ++i)
            consider(round6(.6 + i * .005));
        for (int i = 0; i < 101; ++i)
            consider(round6(.95 + i * .0005));
        consider(round6(modified_ ? params_.a : 1));
        const double lo = Raw(left);
        return (left == right ? lo : lo + (x - left) / (right - left) * (Raw(right) - lo)) * nerf_;
    }

  private:
    double Raw(double x) const {
        double value = V4BaseValue(x, modified_);
        if (modified_) {
            const V4Parameters standard{0, 1, 1, 4.86, .6, 2.88, 2.46};
            auto tableFactor = [&](double at) {
                const double reference = V4ModifiableValue(at, standard);
                return reference > 0 ? V4BaseValue(at, true) / reference : 0;
            };
            double factor = tableFactor(x);
            if (params_.a < .9995 && x > params_.a) {
                constexpr double h = 1e-5;
                const double atA = tableFactor(params_.a);
                const double slope = (atA - tableFactor(params_.a - h)) / h;
                factor = atA + slope * (x - params_.a);
            }
            if (factor > 0)
                value = std::min(value, V4ModifiableValue(x, params_) * factor);
        }
        return value * std::exp(tilt_ * std::clamp(x - prediction_, -.015, .015) * 100);
    }
    double prediction_, tilt_{0}, nerf_{1};
    V4Parameters params_;
    bool modified_{false};
};

double V4LowStarMultiplier(double stars) {
    return stars >= 8.8584 ? 1 : 1 + .007593 * std::pow(8.8584 - std::max(stars, 0.0), 1.98);
}
double V4Stars(double ppAt96) {
    auto fromPp = [](double pp) { return pp / 52; };
    const double stars = fromPp(ppAt96);
    if (ppAt96 <= 0 || stars >= 8.8584)
        return stars;
    double lo = stars, hi = 8.8584;
    while (hi - lo > 1e-6) {
        const double mid = (lo + hi) / 2;
        if (mid < fromPp(ppAt96 * V4LowStarMultiplier(mid)))
            lo = mid;
        else
            hi = mid;
    }
    return (lo + hi) / 2;
}
double V4CurvePower(double stars) {
    if (stars < 5.3718) {
        if (stars <= 3.478)
            return 1.08;
        return 1.08 + (1 - 1.08) * (stars - 3.478) / (5.3718 - 3.478);
    }
    if (stars >= 9.6894)
        return .9;
    if (stars <= 7.1529)
        return 1;
    return 1 + (.9 - 1) * (stars - 7.1529) / (9.6894 - 7.1529);
}

double V4PassAccMultiplier(double accuracy, double predictedAcc) {
    if (predictedAcc <= 0)
        return 1;
    return std::clamp(std::exp(6 * (accuracy - (predictedAcc - (1 - predictedAcc)))), .8, 3.0);
}

double V4MidStarMultiplier(double stars, double accuracy, double predictedAcc) {
    if (predictedAcc <= 0 || accuracy <= predictedAcc - .03 || stars <= 4.2508 || stars >= 10.5)
        return 1;
    auto ease = [](double t) {
        t = std::clamp(t, 0.0, 1.0);
        return t * t * (3 - 2 * t);
    };
    double bump = 1;
    if (stars < 6.3762)
        bump = ease((stars - 4.2508) / (6.3762 - 4.2508));
    else if (stars > 8)
        bump = ease((10.5 - stars) / (10.5 - 8));
    return 1 + .05 * bump * ease((accuracy - (predictedAcc - .03)) / .03);
}

double V4PassPp(double rating) {
    const double pass = rating > 13 ? 13 + (rating - 13) * .5 : rating;
    return std::max(0.0, 12.3 * std::exp(.85966 * std::pow(pass, 1 / 2.62)) - 30);
}

double V4TechPp(double rating) {
    const double tech = rating > 6.2754 ? 6.2754 + (rating - 6.2754) * .7 : rating;
    return 5.7887 * tech;
}
} // namespace

std::optional<Difficulty> BeatLeaderDifficultyAtSpeed(const Difficulty& difficulty, BeatLeaderSpeed speed) {
    const auto index = static_cast<size_t>(speed);
    if (index == 0 || index >= kBeatLeaderSpeedOptions.size()) return std::nullopt;
    const auto& rating = difficulty.speedRatings[index - 1];
    auto rated = difficulty;
    if (!difficulty.hasSpeedRatings && !difficulty.noteSpan && rating.legacyAdjustment != 0.0) {
        const double multiplier = 1.0 + rating.legacyAdjustment;
        if (!std::isfinite(multiplier) || multiplier <= 0) return std::nullopt;
        rated.stars *= multiplier;
        rated.accRating *= multiplier;
        rated.passRating *= multiplier;
        rated.techRating *= multiplier;
        return rated;
    }
    if (!std::isfinite(rating.stars) || rating.stars <= 0 || !std::isfinite(rating.accRating) ||
        rating.accRating < 0 || !std::isfinite(rating.passRating) || rating.passRating < 0 ||
        !std::isfinite(rating.techRating) || rating.techRating < 0) return std::nullopt;

    rated.stars = rating.stars;
    rated.accRating = rating.accRating;
    rated.passRating = rating.passRating;
    rated.techRating = rating.techRating;
    if (rated.noteSpan) {
        if (!std::isfinite(rating.predictedAcc) || rating.predictedAcc < 0 || rating.predictedAcc > 1 ||
            !std::isfinite(*rated.noteSpan) || *rated.noteSpan < 0) return std::nullopt;
        rated.predictedAcc = rating.predictedAcc;
        rated.sliderPercentage = rating.sliderPercentage.value_or(difficulty.sliderPercentage);
        *rated.noteSpan /= kBeatLeaderSpeedOptions[index].multiplier;
    }
    return rated;
}

namespace {
bool HasV4Ratings(const Difficulty& d) {
    return std::isfinite(d.accRating) && d.accRating >= 0.0 && std::isfinite(d.passRating) && d.passRating >= 0.0 &&
        std::isfinite(d.techRating) && d.techRating >= 0.0 && std::isfinite(d.predictedAcc) &&
        std::isfinite(d.sliderPercentage) && std::isfinite(d.notes) && d.noteSpan &&
        std::isfinite(*d.noteSpan) && *d.noteSpan >= 0.0;
}

// Prepare a chart once so an inverse accuracy lookup can reuse its curve.
class V4Scoring {
public:
    V4Scoring(const Difficulty& d, double multiplier)
        : curve_(d), predictedAcc_(d.predictedAcc), at96_(curve_.Value(.96)),
          passPp_(V4PassPp(d.passRating)), techPp_(V4TechPp(d.techRating)), accFactor_(34.519 * d.accRating),
          stars_(V4Stars(passPp_ * V4PassAccMultiplier(.96, predictedAcc_) + at96_ * accFactor_ + techPp_)),
          power_(V4CurvePower(stars_)), lowStarMultiplier_(V4LowStarMultiplier(stars_)) {
        // Scoring modifiers adjust the components while the chosen speed supplies the stars.
        if (multiplier != 1.0) {
            passPp_ = V4PassPp(d.passRating * multiplier);
            techPp_ = V4TechPp(d.techRating * multiplier);
            accFactor_ *= multiplier;
        }
    }

    double Points(double accuracy) const {
        double value = curve_.Value(accuracy);
        if (value > 0 && at96_ > 0) value = at96_ * std::pow(value / at96_, power_);
        const double total =
            1.0128 * (passPp_ * V4PassAccMultiplier(accuracy, predictedAcc_) +
                      value * accFactor_ * V4MidStarMultiplier(stars_, accuracy, predictedAcc_) + techPp_) *
            lowStarMultiplier_;
        return std::isfinite(total) ? total : 0.0;
    }

private:
    V4Curve curve_;
    double predictedAcc_, at96_, passPp_, techPp_, accFactor_, stars_, power_, lowStarMultiplier_;
};
} // namespace

double BeatLeaderPpv4(double accuracy, const Difficulty& d, double scoringMultiplier) {
    if (!std::isfinite(accuracy) || accuracy <= 0 || accuracy > 1 || !HasV4Ratings(d) ||
        !std::isfinite(scoringMultiplier) || scoringMultiplier <= 0) return 0.0;
    return V4Scoring(d, scoringMultiplier).Points(accuracy);
}

ProjectedScore ProjectBeatLeaderPpv4(const Difficulty& d, double fallbackAccuracy, PointsForecast forecast) {
    if (!HasV4Ratings(d)) return {};
    const V4Scoring scoring(d, 1.0);
    return ProjectPoints([&](double accuracy) { return scoring.Points(accuracy); }, fallbackAccuracy, forecast);
}
} // namespace rankedpractice
