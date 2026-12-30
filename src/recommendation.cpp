#include "recommendation.hpp"
#include "ability_chart.hpp"
#include "beatleader_pp.hpp"
#include "accsaber.hpp"
#include "leaderboards.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <iterator>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace rankedpractice {
namespace {

std::string Canonical(const std::string& value) {
    std::string result = value;
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}

std::string ScoreKey(const MapEntry& entry, const Difficulty& difficulty) {
    return Canonical(entry.hash) + "|" + Canonical(difficulty.characteristic) + "|" + Canonical(difficulty.name);
}

struct GracePeriodCharts {
    std::unordered_set<std::string> cleared;
    std::unordered_set<std::string> failed;

    bool Hides(const std::string& key, bool isReplay) const {
        return failed.contains(key) || (isReplay && cleared.contains(key));
    }
};

GracePeriodCharts BuildGracePeriodCharts(const std::vector<MapEntry>& scores,
                                         const std::vector<Attempt>& attempts, int days) {
    GracePeriodCharts charts;
    if (days <= 0) return charts;
    const double now = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    const double cutoff = now - 86400.0 * std::min(days, kMaxReplayGracePeriodDays);
    const auto recent = [=](double timestamp) { return timestamp > 0.0 && timestamp > cutoff && timestamp <= now; };
    for (const auto& score : scores) {
        if (!score.ranked || score.noFail || !recent(score.timepost)) continue;
        for (const auto& difficulty : score.difficulties) charts.cleared.insert(ScoreKey(score, difficulty));
    }
    for (const auto& attempt : attempts) {
        if (attempt.practice || !recent(attempt.timestamp)) continue;
        if (attempt.outcome == AttemptOutcome::Clear) charts.cleared.insert(AttemptChartKey(attempt));
        if (attempt.outcome == AttemptOutcome::Fail) charts.failed.insert(AttemptChartKey(attempt));
    }
    return charts;
}

bool IsValidSongHash(const std::string& value) {
    return value.size() == 40 && std::all_of(value.begin(), value.end(),
        [](unsigned char c) { return std::isxdigit(c) != 0; });
}

constexpr double kMinimumTrainingAccuracy = 0.55;
constexpr double kWeightDecay = 0.965;

struct ProfileObservation {
    double stars;
    double accuracy;
    double weight;
    double logWeight;
    double points;
};

double ObservationWeight(const MapEntry& entry, double now) {
    if (entry.timepost <= 0.0) return 0.65;
    const double ageDays = std::max(0.0, (now - entry.timepost) / 86400.0);
    return std::exp(-ageDays / 365.0);
}

std::vector<ProfileObservation> CollectProfileObservations(const std::vector<MapEntry>& scores,
        RatingSystem system, bool allowZero = false, double now = 0.0) {
    if (now <= 0.0) now = std::chrono::duration<double>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const bool zeroComplexity = allowZero || system == RatingSystem::AccSaber;
    std::unordered_map<std::string, const MapEntry*> uniqueScores;
    for (const auto& entry : scores) {
        if (entry.noFail || !entry.ranked) continue;
        const auto chart = std::find_if(entry.difficulties.begin(), entry.difficulties.end(),
            [system](const Difficulty& difficulty) { return IsRecommendationCharacteristic(difficulty.characteristic, system); });
        if (entry.hash.empty() || chart == entry.difficulties.end()) continue;
        const auto key = ScoreKey(entry, *chart);
        auto found = uniqueScores.find(key);
        if (found == uniqueScores.end() || entry.pp > found->second->pp) uniqueScores[key] = &entry;
    }
    std::vector<ProfileObservation> observations;
    observations.reserve(uniqueScores.size());
    for (const auto& [_, score] : uniqueScores) {
        const auto& entry = *score;
        const double profileStars = entry.modifiedStars > 0.0 ? entry.modifiedStars : entry.stars;
        if (!std::isfinite(profileStars) || !std::isfinite(entry.accuracy) || !std::isfinite(entry.pp) ||
            (zeroComplexity ? profileStars < 0.0 : profileStars <= 0.0) || entry.accuracy < kMinimumTrainingAccuracy ||
            entry.accuracy > 1.0 || entry.pp <= 0.0) continue;
        // The accuracy model and points chart use the same age decay.
        const double logWeight = !std::isfinite(entry.timepost) || entry.timepost <= 0.0
            ? std::log(0.65)
            : -std::max(0.0, (now - entry.timepost) / 86400.0) / 30.0;
        const double weight = std::exp(logWeight);
        if (!std::isfinite(weight)) continue;
        observations.push_back({profileStars, entry.accuracy, weight, logWeight, entry.pp});
    }
    std::sort(observations.begin(), observations.end(), [](const auto& a, const auto& b) {
        if (a.stars != b.stars) return a.stars < b.stars;
        if (a.accuracy != b.accuracy) return a.accuracy < b.accuracy;
        if (a.weight != b.weight) return a.weight < b.weight;
        return a.points < b.points;
    });
    return observations;
}

class AccuracyCurve {
public:
    explicit AccuracyCurve(const std::vector<MapEntry>& scores,
                           RatingSystem system = RatingSystem::BeatLeader,
                           bool allowZero = false, double now = 0.0)
        : observations_(CollectProfileObservations(scores, system, allowZero, now)) {
        if (!observations_.empty()) FitSigmoid();
    }

    double Predict(double stars) const {
        if (!HasObservations()) return 0.85;
        // The tested curve continues smoothly outside the observed range.
        const double logit = std::clamp(intercept_ + slope_ * (stars - meanStars_) / starScale_, -40.0, 40.0);
        return std::clamp(1.0 / (1.0 + std::exp(-logit)), 0.55, 0.999);
    }

    bool HasObservations() const { return !observations_.empty(); }
    double MinStars() const { return observations_.empty() ? std::numeric_limits<double>::max() : observations_.front().stars; }
    double MaxStars() const { return observations_.empty() ? 0.0 : observations_.back().stars; }
    const auto& Observations() const { return observations_; }
    double LocalSupport(double stars) const {
        double support = 0.0;
        for (const auto& observation : observations_) {
            const double distance = (observation.stars - stars) / 0.8;
            support += observation.weight * std::exp(-0.5 * distance * distance);
        }
        return support;
    }

private:
    void FitSigmoid() {
        double maxLogWeight = -std::numeric_limits<double>::infinity();
        for (const auto& point : observations_) maxLogWeight = std::max(maxLogWeight, point.logWeight);
        // Rescaling all weights also rescales the ridge penalty, preserving the
        // research model even after a long inactive period or very old imports.
        double total = 0.0;
        for (const auto& point : observations_) {
            const double weight = std::exp(point.logWeight - maxLogWeight);
            const double accuracy = std::clamp(point.accuracy, 0.0001, 0.9999);
            total += weight;
            meanStars_ += weight * point.stars;
            intercept_ += weight * std::log(accuracy / (1.0 - accuracy));
        }
        meanStars_ /= total;
        intercept_ /= total;
        double variance = 0.0, covariance = 0.0;
        for (const auto& point : observations_) {
            const double weight = std::exp(point.logWeight - maxLogWeight);
            const double accuracy = std::clamp(point.accuracy, 0.0001, 0.9999);
            const double dx = point.stars - meanStars_;
            variance += weight * dx * dx;
            covariance += weight * dx * (std::log(accuracy / (1.0 - accuracy)) - intercept_);
        }
        variance /= total;
        covariance /= total;
        starScale_ = std::max(1e-6, std::sqrt(variance));
        // Fixed 0.05 ridge on standardized stars, with an unpenalized intercept.
        // Positive slopes project to a flat fit rather than predicting that
        // harder charts improve accuracy. One/equal-star observations are flat.
        slope_ = std::min(0.0, (covariance / starScale_) /
            (variance / (starScale_ * starScale_) + 0.05));
    }

    std::vector<ProfileObservation> observations_;
    double meanStars_{}, starScale_{1.0}, intercept_{}, slope_{};
};

struct ClearObservation {
    double stars;
    double accuracy;
    double weight;
    bool cleared;
    bool realFailure{false};
    std::string chartKey;
};

class ClearabilityModel {
public:
    explicit ClearabilityModel(const std::vector<MapEntry>& scores, const std::vector<Attempt>& attempts = {},
                               RatingSystem system = RatingSystem::BeatLeader) {
        const double now = std::chrono::duration<double>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        std::unordered_map<std::string, const MapEntry*> clears;
        std::unordered_map<std::string, const MapEntry*> noFailAttempts;
        std::unordered_map<std::string, std::vector<const Attempt*>> actual;
        for (const auto& attempt : attempts) {
            if (IsTrainingAttempt(attempt) && IsRecommendationCharacteristic(attempt.characteristic, system))
                actual[AttemptChartKey(attempt)].push_back(&attempt);
        }
        for (const auto& entry : scores) {
            const auto chart = std::find_if(entry.difficulties.begin(), entry.difficulties.end(),
                [system](const Difficulty& difficulty) { return IsRecommendationCharacteristic(difficulty.characteristic, system); });
            if (!entry.ranked || entry.hash.empty() || chart == entry.difficulties.end() || entry.stars <= 0.0) continue;
            const auto key = ScoreKey(entry, *chart);
            if (entry.noFail) {
                auto found = noFailAttempts.find(key);
                const double accuracy = entry.baseAccuracy > 0.0 ? entry.baseAccuracy : entry.accuracy;
                if (found == noFailAttempts.end() || accuracy >
                    (found->second->baseAccuracy > 0.0 ? found->second->baseAccuracy : found->second->accuracy)) {
                    noFailAttempts[key] = &entry;
                }
            } else if (entry.accuracy > 0.0) {
                auto found = clears.find(key);
                if (found == clears.end() || entry.pp > found->second->pp) clears[key] = &entry;
            }
        }
        std::vector<double> clearStars;
        clearStars.reserve(clears.size());
        for (const auto& [key, runs] : actual) {
            const auto completion = std::find_if(runs.begin(), runs.end(), [](const Attempt* a) {
                return a->outcome == AttemptOutcome::Clear;
            });
            if (completion != runs.end() && !clears.contains(key)) clearStars.push_back((*completion)->stars);
            double support = 0.0;
            for (const auto* a : runs) support += std::exp(-std::max(0.0, now - a->timestamp) / (86400.0 * 365.0));
            const double cap = support > 4.0 ? 4.0 / support : 1.0;
            for (const auto* a : runs) {
                const double weight = cap * std::exp(-std::max(0.0, now - a->timestamp) / (86400.0 * 365.0));
                observations_.push_back({a->stars, 0.0, weight, a->outcome == AttemptOutcome::Clear,
                                         a->outcome == AttemptOutcome::Fail, key});
            }
        }
        for (const auto& [_, entry] : clears) {
            const double stars = entry->modifiedStars > 0.0 ? entry->modifiedStars : entry->stars;
            clearStars.push_back(stars);
            // A leaderboard PB is fallback evidence, never an extra attempt
            // alongside observed completions of that chart.
            const auto found = actual.find(_);
            if (found != actual.end() && std::any_of(found->second.begin(), found->second.end(),
                [](const Attempt* a) { return a->outcome == AttemptOutcome::Clear; })) continue;
            observations_.push_back({stars, entry->accuracy, ObservationWeight(*entry, now), true, false, _});
        }
        for (const auto& [key, entry] : noFailAttempts) {
            if (clears.contains(key) || actual.contains(key)) continue;
            const double stars = entry->modifiedStars > 0.0 ? entry->modifiedStars : entry->stars;
            const double accuracy = entry->baseAccuracy > 0.0 ? entry->baseAccuracy : entry->accuracy;
            observations_.push_back({stars, accuracy, ObservationWeight(*entry, now), false, false, key});
        }
        if (!clearStars.empty()) {
            std::sort(clearStars.begin(), clearStars.end());
            const auto index = static_cast<size_t>(std::floor(0.9 * (clearStars.size() - 1)));
            supportedStars_ = clearStars[index];
        }
    }

    double Predict(double stars, const std::string& chartKey = {}) const {
        double clears = 0.0;
        double noFails = 0.0;
        double chartClears = 0.0, chartFailures = 0.0;
        for (const auto& observation : observations_) {
            const double distance = (observation.stars - stars) / 0.8;
            double weight = observation.weight * std::exp(-0.5 * distance * distance);
            if (observation.cleared) {
                clears += weight;
            } else {
                // A high-accuracy NF practice run is weaker evidence of an
                // unplayable chart than one with many misses.
                if (!observation.realFailure) weight *= std::clamp((0.75 - observation.accuracy) / 0.4, 0.4, 1.4);
                noFails += weight;
            }
            if (!chartKey.empty() && observation.chartKey == chartKey) {
                if (observation.cleared) chartClears += observation.weight;
                else if (observation.realFailure) chartFailures += observation.weight;
            }
        }
        const double offset = std::clamp((stars - supportedStars_) / 0.7, -30.0, 30.0);
        const double prior = 1.0 / (1.0 + std::exp(offset));
        double chance = (clears + 2.0 * prior) / (clears + noFails + 2.0);
        if (chartClears + chartFailures > 0.0)
            chance = (chartClears + 2.0 * chance) / (chartClears + chartFailures + 2.0);
        return std::clamp(chance, 0.02, 0.98);
    }

    double LocalSupport(double stars) const {
        double support = 0.0;
        for (const auto& observation : observations_) {
            const double distance = (observation.stars - stars) / 0.8;
            support += observation.weight * std::exp(-0.5 * distance * distance);
        }
        return support;
    }

    std::pair<int, int> NearbyCounts(double stars) const {
        int clears = 0;
        int noFails = 0;
        for (const auto& observation : observations_) {
            if (std::abs(observation.stars - stars) > 1.0) continue;
            if (observation.cleared) ++clears;
            else if (!observation.realFailure) ++noFails;
        }
        return {clears, noFails};
    }
    int NearbyFailures(double stars) const {
        return std::count_if(observations_.begin(), observations_.end(), [stars](const auto& a) {
            return a.realFailure && std::abs(a.stars - stars) <= 1.0;
        });
    }

    double MaximumStars(double minClearRate) const {
        // Predict clamps its lower tail to 2%. At 0% (the UI's disabled
        // setting), or any threshold below that floor, there is no upper cap.
        if (minClearRate<=.02) return std::numeric_limits<double>::infinity();
        double maxClearStars=supportedStars_, clearWeight=0;
        for (const auto& observation:observations_) if (observation.cleared) {
            maxClearStars=std::max(maxClearStars,observation.stars);
            clearWeight+=observation.weight;
        }
        // Beyond this evidence-derived tail, clear weight <= threshold/2
        // and the prior <= threshold/4, so Predict must be below threshold.
        const double gaussianTail=.8*std::sqrt(2*std::log(std::max(1.0,2*clearWeight/minClearRate)));
        const double priorTail=.7*std::log((4-minClearRate)/minClearRate);
        const double upper=maxClearStars+std::max(gaussianTail,priorTail)+.05;
        double next=upper;
        // The local model needn't be monotonic. Search from the upper tail
        // to find the highest qualifying region, then refine its boundary.
        for (double stars=upper;stars>=0;stars-=.05) {
            if (Predict(stars)>=minClearRate) {
                double low=stars,high=next;
                for (int i=0;i<32;++i) {
                    const double mid=(low+high)/2;
                    if (Predict(mid)>=minClearRate) low=mid;
                    else high=mid;
                }
                return low;
            }
            next=stars;
        }
        if (Predict(0)>=minClearRate) {
            double low=0,high=next;
            for (int i=0;i<32;++i) {
                const double mid=(low+high)/2;
                if (Predict(mid)>=minClearRate) low=mid;
                else high=mid;
            }
            return low;
        }
        return 0;
    }

private:
    std::vector<ClearObservation> observations_;
    double supportedStars_{7.0};
};

double RecommendationPriority(double weightedGain, double clearChance, double minClearRate,
                               bool rankByWeightedGain = false) {
    if (weightedGain <= 0.0 || clearChance < minClearRate) return 0.0;
    return minClearRate == 0.0 || rankByWeightedGain ? weightedGain : weightedGain * clearChance;
}

double InterpolateCurve(double accuracy,
                        const std::pair<double, double>* points,
                        size_t count) {
    accuracy = std::clamp(accuracy, points[0].first, points[count - 1].first);
    auto upper = std::lower_bound(points, points + count, accuracy,
        [](const auto& point, double value) { return point.first < value; });
    if (upper == points) return upper->second;
    if (upper == points + count) return points[count - 1].second;
    const auto& right = *upper;
    const auto& left = *(upper - 1);
    const double fraction = (accuracy - left.first) / (right.first - left.first);
    return left.second + fraction * (right.second - left.second);
}

double ScoreSaberPp(double stars, double accuracy) {
    // ScoreSaber's Default realm curve, relative to 95% accuracy.
    static constexpr std::pair<double, double> points[] = {
        {0.00000, 0.000000}, {0.60000, 0.182232}, {0.65000, 0.586601},
        {0.70000, 0.612557}, {0.75000, 0.645181}, {0.80000, 0.687227},
        {0.82500, 0.715047}, {0.85000, 0.746229}, {0.87500, 0.781693},
        {0.90000, 0.825756}, {0.91000, 0.848838}, {0.92000, 0.872871},
        {0.93000, 0.904000}, {0.94000, 0.941736}, {0.95000, 1.000000},
        {0.95500, 1.038863}, {0.96000, 1.087188}, {0.96500, 1.155212},
        {0.97000, 1.248581}, {0.97250, 1.309033}, {0.97500, 1.380710},
        {0.97750, 1.466473}, {0.98000, 1.570241}, {0.98250, 1.697536},
        {0.98500, 1.856389}, {0.98750, 2.058948}, {0.99000, 2.324507},
        {0.99125, 2.490291}, {0.99250, 2.685668}, {0.99375, 2.919016},
        {0.99500, 3.202202}, {0.99625, 3.552614}, {0.99750, 3.996794},
        {0.99825, 4.325027}, {0.99900, 4.715471}, {0.99950, 5.019544},
        {1.00000, 5.367394}
    };
    return 42.1168 * stars * InterpolateCurve(accuracy, points, std::size(points));
}

double BeatLeaderPp(double accuracy, const Difficulty& difficulty, double scoringMultiplier = 1.0) {
    if (difficulty.noteSpan) return BeatLeaderPpv4(accuracy, difficulty, scoringMultiplier);
    if (!std::isfinite(scoringMultiplier) || scoringMultiplier <= 0.0) return 0.0;
    if (difficulty.accRating <= 0.0 || difficulty.passRating <= 0.0 || difficulty.techRating < 0.0) return 0.0;
    static constexpr std::pair<double, double> points[] = {
        {0.00, 0.000}, {0.60, 0.256}, {0.65, 0.296}, {0.70, 0.345},
        {0.75, 0.404}, {0.80, 0.473}, {0.825, 0.522}, {0.85, 0.581},
        {0.875, 0.650}, {0.90, 0.729}, {0.91, 0.768}, {0.92, 0.813},
        {0.93, 0.867}, {0.94, 0.931}, {0.95, 1.000}, {0.955, 1.039},
        {0.96, 1.094}, {0.965, 1.167}, {0.97, 1.256}, {0.9725, 1.315},
        {0.975, 1.392}, {0.9775, 1.490}, {0.98, 1.618}, {0.9825, 1.786},
        {0.985, 2.007}, {0.9875, 2.303}, {0.99, 2.700}, {0.9925, 3.241},
        {0.995, 4.010}, {0.9975, 5.158}, {0.999, 6.241}, {1.00, 7.424}
    };
    const double passPp = std::max(0.0, 15.2 * std::exp(std::pow(difficulty.passRating * scoringMultiplier, 1.0 / 2.62)) - 30.0);
    const double accPp = InterpolateCurve(accuracy, points, std::size(points)) * difficulty.accRating * scoringMultiplier * 34.0;
    const double techPp = std::exp(1.9 * accuracy) * 1.08 * difficulty.techRating * scoringMultiplier;
    const double raw = passPp + accPp + techPp;
    return std::isfinite(raw) && raw > 0.0 ? std::pow(raw / 650.0, 1.3) * 650.0 : 0.0;
}

struct WeightedProfile {
    std::vector<std::pair<std::string, double>> scores;
    double total{0.0};
};

WeightedProfile MakeWeightedProfile(const std::vector<MapEntry>& profile) {
    std::unordered_map<std::string, double> bestScores;
    for (const auto& score : profile) {
        if (score.noFail || !score.ranked || score.pp <= 0.0) continue;
        for (const auto& difficulty : score.difficulties) {
            const auto key = ScoreKey(score, difficulty);
            bestScores[key] = std::max(bestScores[key], score.pp);
        }
    }
    WeightedProfile result;
    result.scores.reserve(bestScores.size());
    for (const auto& item : bestScores) result.scores.push_back(item);
    std::sort(result.scores.begin(), result.scores.end(), [](const auto& left, const auto& right) {
        return left.second > right.second;
    });
    double weight = 1.0;
    for (const auto& score : result.scores) {
        result.total += score.second * weight;
        weight *= kWeightDecay;
    }
    return result;
}

double WeightedProfileChange(const WeightedProfile& profile,
                             const std::string& key,
                             double newPp,
                             bool insert) {
    std::vector<double> changed;
    changed.reserve(profile.scores.size() + (insert ? 1 : 0));
    bool foundExisting = false;
    double oldPp = 0.0;
    for (const auto& score : profile.scores) {
        if (score.first == key) {
            foundExisting = true;
            oldPp = score.second;
            if (!insert) continue;
        }
        changed.push_back(score.second);
    }
    if (insert && foundExisting) return 0.0;
    if (!insert && foundExisting && newPp <= oldPp) return 0.0;
    const auto position = std::lower_bound(changed.begin(), changed.end(), newPp, std::greater<double>());
    changed.insert(position, newPp);
    double after = 0.0;
    double weight = 1.0;
    for (const double pp : changed) {
        after += pp * weight;
        weight *= kWeightDecay;
    }
    return after - profile.total;
}

double CurrentProfilePp(const WeightedProfile& profile, const std::string& key) {
    const auto found = std::find_if(profile.scores.begin(), profile.scores.end(),
        [&key](const auto& score) { return score.first == key; });
    return found == profile.scores.end() ? 0.0 : found->second;
}

constexpr double kPointsBandwidth = 0.75;
std::vector<AbilityPoint> FitPointsTrend(const std::vector<ProfileObservation>& observations) {
    if (observations.empty() || observations.front().stars == observations.back().stars) return {};
    // Normalize each sample's log weights so very old histories remain usable.
    constexpr int intervals = 256;
    std::vector<AbilityPoint> curve;
    curve.reserve(intervals + 1);
    std::vector<double> logWeights(observations.size());
    for (int i = 0; i <= intervals; ++i) {
        const double stars = std::lerp(observations.front().stars, observations.back().stars,
                                       static_cast<double>(i) / intervals);
        for (size_t j = 0; j < observations.size(); ++j) {
            const double distance = (observations[j].stars - stars) / kPointsBandwidth;
            logWeights[j] = observations[j].logWeight - 0.5 * distance * distance;
        }
        const double maxLogWeight = *std::max_element(logWeights.begin(), logWeights.end());
        double weightedMean = 0.0, totalWeight = 0.0;
        for (size_t j = 0; j < observations.size(); ++j) {
            const double weight = std::exp(logWeights[j] - maxLogWeight);
            if (weight == 0.0) continue;
            totalWeight += weight;
            weightedMean = std::lerp(weightedMean, observations[j].points, weight / totalWeight);
        }
        curve.push_back({stars, weightedMean, 0.0});
    }
    return curve;
}

PointsForecast ForecastPoints(const std::vector<AbilityPoint>& curve, double stars) {
    if (curve.empty() || !std::isfinite(stars)) return {};
    const auto upper = std::lower_bound(curve.begin(), curve.end(), stars,
        [](const auto& point, double rating) { return point.stars < rating; });
    if (upper == curve.begin() || upper == curve.end()) {
        const auto& edge = upper == curve.begin() ? curve.front() : curve.back();
        // Fade toward the accuracy forecast one bandwidth beyond the played range.
        const double weight = std::max(0.0, 1.0 - std::abs(edge.stars - stars) / kPointsBandwidth);
        return {edge.points, weight};
    }
    const auto& lower = *std::prev(upper);
    return {std::lerp(lower.points, upper->points, (stars - lower.stars) / (upper->stars - lower.stars)), 1.0};
}

} // namespace

double ScoreSaberPpCurve::PpAt(double accuracy) const {
    if (accuracy <= 0.0 || maxPp <= 0.0 || points.empty() || accuracy < points.front().first) return 0.0;
    return maxPp * InterpolateCurve(accuracy, points.data(), points.size());
}

bool IsRecommendationCharacteristic(const std::string& characteristic, RatingSystem system) {
    const auto mode = Canonical(characteristic);
    return mode == "standard" || (system == RatingSystem::BeatLeader && mode == "onesaber");
}

void FilterRecentRecommendations(std::vector<MapEntry>& entries, const std::vector<MapEntry>& scores,
                                 const std::vector<Attempt>& attempts, int replayGracePeriodDays) {
    const auto grace = BuildGracePeriodCharts(scores, attempts, replayGracePeriodDays);
    std::erase_if(entries, [&](const auto& entry) {
        return !entry.difficulties.empty() && grace.Hides(ScoreKey(entry, entry.difficulties.front()), entry.isImprovement);
    });
}

bool HasRankedProfileEvidence(const std::vector<MapEntry>& scores, RatingSystem system) {
    return !CollectProfileObservations(scores, system).empty();
}

AbilityChart BuildAbilityChart(const std::vector<MapEntry>& scores, bool complexityAxis, RatingSystem system) {
    const auto observations = CollectProfileObservations(scores, system, complexityAxis);
    AbilityChart chart;
    chart.complexityAxis = complexityAxis;
    if (observations.empty()) return chart;
    chart.minObservedStars = observations.front().stars;
    chart.maxObservedStars = observations.back().stars;
    chart.maxStars = std::max(4.0, std::ceil(chart.maxObservedStars + 2.0));
    chart.scores.reserve(observations.size());
    for (const auto& point : observations) chart.scores.push_back({point.stars, point.points, point.weight});

    chart.curve = FitPointsTrend(observations);
    return chart;
}

void ResolveAttemptRatings(std::vector<Attempt>& attempts, const std::vector<MapEntry>& charts, int ratingEpoch) {
    const double now = std::chrono::duration<double>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::unordered_map<std::string, double> ratings;
    for (const auto& chart : charts) {
        if (!chart.ranked) continue;
        for (const auto& difficulty : chart.difficulties) {
            if (difficulty.stars > 0.0) ratings[Canonical(chart.hash) + "|" +
                Canonical(difficulty.characteristic) + "|" + Canonical(difficulty.name)] = difficulty.stars;
        }
    }
    for (auto& a : attempts) {
        if (const auto found = ratings.find(AttemptChartKey(a)); found != ratings.end() && a.normal) {
            a.stars = found->second;
            a.ratingChecked = now;
            if (ratingEpoch) a.ratingEpoch = ratingEpoch;
        }
    }
}

int NormalizeMinClearRatePercent(int percent) {
    return (std::clamp(percent, 0, 95) + 2) / 5 * 5;
}

namespace {
std::string BeatLeaderSpeedDescription(const BeatLeaderSpeedOption& option) {
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text << option.label << " (" << std::fixed << std::setprecision(2) << option.multiplier << "×)";
    return text.str();
}

struct BeatLeaderScoringAdjustment {
    double multiplier{1.0};
    std::string description;
    bool changesArrows{false};
};

std::vector<BeatLeaderScoringAdjustment> BeatLeaderScoringAdjustments(const Difficulty& difficulty) {
    std::vector<BeatLeaderScoringAdjustment> combinations(1);
    for (size_t i = 0; i < difficulty.modifierValues.size(); ++i) {
        const double value = difficulty.modifierValues[i];
        // A neutral modifier has the same PP and the same available forecast.
        if (!std::isfinite(value) || value == 0.0) continue;
        const auto& modifier = kBeatLeaderStandardModifiers[i];
        const size_t count = combinations.size();
        for (size_t j = 0; j < count; ++j) {
            auto next = combinations[j];
            if (next.changesArrows && modifier.changesArrows) continue;
            next.changesArrows |= modifier.changesArrows;
            next.multiplier += value;
            if (!next.description.empty()) next.description += " + ";
            next.description += modifier.label;
            combinations.push_back(std::move(next));
        }
    }
    combinations.erase(combinations.begin()); // The base variant is evaluated first.
    return combinations;
}

template<class Evaluate>
void EvaluateBeatLeaderSpeeds(const Difficulty& difficulty, bool compareModifiers, Evaluate evaluate) {
    const auto adjustments = compareModifiers ? BeatLeaderScoringAdjustments(difficulty)
        : std::vector<BeatLeaderScoringAdjustment>{};
    evaluate(difficulty, std::string_view{}, 1.0, adjustments);
    if (!compareModifiers) return;
    for (size_t i = 1; i < kBeatLeaderSpeedOptions.size(); ++i) {
        if (const auto rated = BeatLeaderDifficultyAtSpeed(difficulty, static_cast<BeatLeaderSpeed>(i))) {
            const double legacyScale = !difficulty.hasSpeedRatings && !difficulty.noteSpan
                ? 1.0 + difficulty.speedRatings[i - 1].legacyAdjustment : 1.0;
            evaluate(*rated, BeatLeaderSpeedDescription(kBeatLeaderSpeedOptions[i]), legacyScale, adjustments);
        }
    }
}

void ApplyPerformance(MapEntry& entry, const Difficulty& difficulty, RatingSystem system,
                      const AccuracyCurve& accuracy, const ClearabilityModel& clearability,
                      bool includeClearSupport, bool speedModified = false, PointsForecast points = {},
                      const ScoreSaberPpCurve* scoreSaberCurve = nullptr) {
    const double fallbackAccuracy = accuracy.Predict(difficulty.stars);
    const auto scoreAt = [&](double acc) {
        if (scoreSaberCurve) return scoreSaberCurve->PpAt(acc);
        return system == RatingSystem::BeatLeader ? BeatLeaderPp(acc, difficulty) : ScoreSaberPp(difficulty.stars, acc);
    };
    const auto performance = system == RatingSystem::BeatLeader && difficulty.noteSpan && points.weight > 0.0
        ? ProjectBeatLeaderPpv4(difficulty, fallbackAccuracy, points) : ProjectPoints(scoreAt, fallbackAccuracy, points);
    entry.predictedAccuracy = performance.accuracy;
    entry.predictedPp = performance.points;
    // Existing chart-specific attempts do not identify the outcome at another speed.
    entry.clearChance = speedModified ? clearability.Predict(difficulty.stars)
        : clearability.Predict(difficulty.stars, ScoreKey(entry, difficulty));
    entry.confidence = std::clamp(accuracy.LocalSupport(difficulty.stars) / 3.0, 0.0, 1.0);
    if (includeClearSupport) entry.confidence = std::min(entry.confidence,
        std::clamp(clearability.LocalSupport(difficulty.stars) / 4.0, 0.0, 1.0));
    const auto [clears, noFail] = clearability.NearbyCounts(difficulty.stars);
    entry.nearbyClears = clears; entry.nearbyNoFail = noFail;
    entry.nearbyFailures = clearability.NearbyFailures(difficulty.stars);
}

void ApplyBeatLeaderScoringAdjustments(MapEntry& entry, const Difficulty& difficulty, std::string_view speedName,
                                      double legacyScale, const std::vector<BeatLeaderScoringAdjustment>& adjustments) {
    entry.recommendedModifier = speedName;
    entry.beatLeaderScoringMultiplier = 1.0;
    const BeatLeaderScoringAdjustment* best = nullptr;
    for (const auto& adjustment : adjustments) {
        // A legacy speed multiplier is already baked into the effective difficulty.
        const double multiplier = 1.0 + (adjustment.multiplier - 1.0) / legacyScale;
        const double pp = BeatLeaderPp(entry.predictedAccuracy, difficulty, multiplier);
        if (pp <= entry.predictedPp) continue;
        entry.predictedPp = pp;
        entry.beatLeaderScoringMultiplier = multiplier;
        best = &adjustment;
    }
    if (best) {
        if (!speedName.empty()) entry.recommendedModifier += " + ";
        entry.recommendedModifier += best->description;
    }
}
}
double PredictBeatLeaderPp(double accuracy, const Difficulty& difficulty, double scoringMultiplier) {
    return BeatLeaderPp(accuracy, difficulty, scoringMultiplier);
}
double EstimateClanMaxStars(const std::vector<MapEntry>& scores, double minClearRate,
                            const std::vector<Attempt>& attempts) {
    minClearRate=std::isfinite(minClearRate)?std::clamp(minClearRate,0.0,.95):.5;
    auto resolved=attempts;
    ResolveAttemptRatings(resolved,scores);
    return ClearabilityModel(scores,resolved).MaximumStars(minClearRate);
}
std::vector<MapEntry> EvaluatePlayerPerformance(const std::vector<MapEntry>& charts,
                                               const std::vector<MapEntry>& scores,
                                               const std::vector<Attempt>& attempts,
                                               bool beatLeaderModifiers) {
    const AccuracyCurve accuracy(scores);
    if (!accuracy.HasObservations()) return {};
    auto resolved = attempts;
    ResolveAttemptRatings(resolved, scores);
    ResolveAttemptRatings(resolved, charts);
    const ClearabilityModel clearability(scores, resolved);
    const auto profile = MakeWeightedProfile(scores);
    std::unordered_map<std::string, double> currentPp;
    for (const auto& [key, pp] : profile.scores) currentPp.emplace(key, pp);
    std::vector<MapEntry> result;
    for (const auto& chart : charts) {
        if (!chart.ranked || !IsValidSongHash(chart.hash) || chart.songName.empty()) continue;
        for (const auto& difficulty : chart.difficulties) {
            if (!IsRecommendationCharacteristic(difficulty.characteristic, RatingSystem::BeatLeader) ||
                !std::isfinite(difficulty.stars) || difficulty.stars <= 0) continue;
            const auto current = currentPp.find(ScoreKey(chart, difficulty));
            EvaluateBeatLeaderSpeeds(difficulty, beatLeaderModifiers,
                [&](const Difficulty& rated, std::string_view speedName, double legacyScale, const auto& adjustments) {
                    MapEntry entry = chart;
                    entry.difficulties = {rated};
                    entry.stars = rated.stars;
                    ApplyPerformance(entry, rated, RatingSystem::BeatLeader, accuracy, clearability, true, !speedName.empty());
                    ApplyBeatLeaderScoringAdjustments(entry, rated, speedName, legacyScale, adjustments);
                    entry.currentPp = current == currentPp.end() ? 0.0 : current->second;
                    entry.isImprovement = entry.currentPp > 0;
                    if (std::isfinite(entry.predictedPp) && entry.predictedPp > 0) result.push_back(std::move(entry));
                });
        }
    }
    return result;
}

std::vector<MapEntry> SelectRecommendations(std::vector<MapEntry> entries,
                                            ListKind kind,
                                            int limit,
                                            double targetStars,
                                            const std::vector<MapEntry>& profileScores,
                                            RatingSystem system,
                                            double minClearRate,
                                            bool rankByWeightedGain,
                                            const std::vector<Attempt>& attempts,
                                            bool beatLeaderModifiers,
                                            int replayGracePeriodDays,
                                            const ScoreSaberCurveLookup& scoreSaberCurve) {
    // AccSaber needs category curves and uses its dedicated selector.
    if (system == RatingSystem::AccSaber) return {};
    minClearRate = std::isfinite(minClearRate) ? std::clamp(minClearRate, 0.0, 0.95) : 0.50;
    AccuracyCurve accuracyCurve(profileScores.empty() ? entries : profileScores, system);
    const auto pointsTrend = FitPointsTrend(accuracyCurve.Observations());
    const bool modifiersEnabled = system == RatingSystem::BeatLeader && beatLeaderModifiers;
    const bool compareModifiers = modifiersEnabled && accuracyCurve.HasObservations();
    const bool filterByStars = modifiersEnabled && kind == ListKind::NotPlayed && targetStars > 0.0;
    auto resolvedAttempts = attempts;
    ResolveAttemptRatings(resolvedAttempts, profileScores);
    ResolveAttemptRatings(resolvedAttempts, entries);
    const ClearabilityModel clearability(profileScores.empty() ? entries : profileScores, resolvedAttempts, system);
    const auto weightedProfile = MakeWeightedProfile(profileScores.empty() ? entries : profileScores);
    const auto gracePeriod = BuildGracePeriodCharts(profileScores.empty() ? entries : profileScores, attempts,
                                                   replayGracePeriodDays);
    std::unordered_map<std::string, MapEntry> unique;
    const auto keep = [&unique](MapEntry selected) {
        const auto key = Canonical(selected.hash);
        auto [found, inserted] = unique.try_emplace(key, std::move(selected));
        if (!inserted && selected.priority > found->second.priority) found->second = std::move(selected);
    };
    const bool ppv3 = system == RatingSystem::ScoreSaber && static_cast<bool>(scoreSaberCurve);
    struct CurveCandidate {
        const MapEntry* entry;
        const Difficulty* difficulty;
        std::string scoreKey;
        PointsForecast forecast;
        double upperPriority;
    };
    std::vector<CurveCandidate> curveCandidates;
    const bool unplayed = kind == ListKind::NotPlayed;
    const auto priorityFor = [&](double gain, double chance) {
        return unplayed ? RecommendationPriority(gain, chance, minClearRate, rankByWeightedGain) : gain;
    };
    for (auto& entry : entries) {
        if (kind == ListKind::ToImprove && (entry.noFail || !entry.ranked)) continue;
        if (!IsValidSongHash(entry.hash) || entry.songName.empty() || entry.difficulties.empty()) continue;
        entry.difficulties.erase(std::remove_if(entry.difficulties.begin(), entry.difficulties.end(),
            [system](const Difficulty& difficulty) {
                return !IsRecommendationCharacteristic(difficulty.characteristic, system) || difficulty.stars <= 0.0;
            }), entry.difficulties.end());
        if (entry.difficulties.empty()) continue;
        if (entry.accuracy > 1.0) entry.accuracy /= 100.0;

        bool hasRecommendation = false;
        MapEntry selected = entry;
        double bestPriority = 0.0;
        for (const auto& difficulty : entry.difficulties) {
            const auto scoreKey = ScoreKey(entry, difficulty);
            if (gracePeriod.Hides(scoreKey, kind == ListKind::ToImprove)) continue;
            if (ppv3) {
                const double chance = clearability.Predict(difficulty.stars, scoreKey);
                if (unplayed && chance < minClearRate) continue;
                const auto forecast = ForecastPoints(pointsTrend, difficulty.stars);
                // Inside the points trend, the chart curve can reduce the
                // forecast at the accuracy bounds but cannot raise it.
                const double upper = forecast.weight == 1.0
                    ? priorityFor(WeightedProfileChange(weightedProfile, scoreKey, forecast.points, unplayed), chance)
                    : std::numeric_limits<double>::infinity();
                if (upper > 0.0) curveCandidates.push_back({&entry, &difficulty, scoreKey, forecast, upper});
                continue;
            }
            EvaluateBeatLeaderSpeeds(difficulty, compareModifiers,
             [&](const Difficulty& rated, std::string_view speedName, double legacyScale, const auto& adjustments) {
                if (filterByStars && (rated.stars < std::max(1.0, targetStars - kTargetWindowStars) ||
                    rated.stars > targetStars + kTargetWindowStars)) return;

                const bool harderReplay = kind == ListKind::ToImprove && rated.stars > difficulty.stars;
                MapEntry performance = entry;
                ApplyPerformance(performance, rated, system, accuracyCurve, clearability,
                                 kind == ListKind::NotPlayed || harderReplay, !speedName.empty(),
                                 ForecastPoints(pointsTrend, rated.stars));
                if (performance.predictedPp <= 0.0) return;
                // A PB on the chart does not establish a clear at higher stars.
                if (harderReplay && performance.clearChance < minClearRate) return;
                ApplyBeatLeaderScoringAdjustments(performance, rated, speedName, legacyScale, adjustments);
                if (performance.predictedPp <= 0.0) return;
                const double weightedGain = WeightedProfileChange(
                    weightedProfile, scoreKey, performance.predictedPp, kind == ListKind::NotPlayed);
                const double priority = priorityFor(weightedGain, performance.clearChance);
                if (priority <= bestPriority) return;

                hasRecommendation = true;
                bestPriority = priority;
                selected = std::move(performance);
                selected.difficulties = {difficulty};
                selected.stars = rated.stars;
                selected.priority = priority;
                selected.currentPp = CurrentProfilePp(weightedProfile, scoreKey);
                selected.isImprovement = kind == ListKind::ToImprove;
                selected.weightedPpGain = weightedGain;
            });
        }
        if (hasRecommendation) keep(std::move(selected));
    }
    std::stable_sort(curveCandidates.begin(), curveCandidates.end(), [](const auto& a, const auto& b) {
        return a.upperPriority > b.upperPriority;
    });
    for (const auto& candidate : curveCandidates) {
        if (limit >= 0 && unique.size() >= static_cast<size_t>(limit) &&
            std::count_if(unique.begin(), unique.end(), [&](const auto& item) {
                return item.second.priority > candidate.upperPriority;
            }) >= limit) break;
        const auto* curve = scoreSaberCurve(*candidate.entry);
        if (!curve) return {}; // The caller preserves its previous playlists on a curve lookup failure.
        auto selected = *candidate.entry;
        const auto& difficulty = *candidate.difficulty;
        ApplyPerformance(selected, difficulty, system, accuracyCurve, clearability, unplayed, false,
                         candidate.forecast, curve);
        if (selected.predictedPp <= 0.0) continue;
        const double gain = WeightedProfileChange(weightedProfile, candidate.scoreKey, selected.predictedPp, unplayed);
        const double priority = priorityFor(gain, selected.clearChance);
        if (priority <= 0.0) continue;
        selected.difficulties = {difficulty};
        selected.stars = difficulty.stars;
        selected.priority = priority;
        selected.currentPp = CurrentProfilePp(weightedProfile, candidate.scoreKey);
        selected.isImprovement = !unplayed;
        selected.weightedPpGain = gain;
        keep(std::move(selected));
    }

    std::vector<MapEntry> result;
    result.reserve(unique.size());
    for (auto& [_, entry] : unique) result.push_back(std::move(entry));
    std::sort(result.begin(), result.end(), [](const MapEntry& left, const MapEntry& right) {
        if (left.priority != right.priority) return left.priority > right.priority;
        if (left.songName != right.songName) return left.songName < right.songName;
        return left.hash < right.hash;
    });
    if (limit >= 0 && result.size() > static_cast<size_t>(limit)) result.resize(static_cast<size_t>(limit));
    return result;
}

double EstimateRecommendationTargetStars(const std::vector<MapEntry>& profileScores,
                                         RatingSystem system,
                                         double minClearRate,
                                         const std::vector<Attempt>& attempts,
                                         ScoreSaberRealm scoreSaberRealm) {
    minClearRate = std::isfinite(minClearRate) ? std::clamp(minClearRate, 0.0, 0.95) : 0.50;
    const AccuracyCurve accuracyCurve(profileScores, system);
    auto resolvedAttempts = attempts;
    ResolveAttemptRatings(resolvedAttempts, profileScores);
    const ClearabilityModel clearability(profileScores, resolvedAttempts, system);
    const auto weightedProfile = MakeWeightedProfile(profileScores);
    auto cautiousTarget = [&clearability, minClearRate](double stars) {
        // High thresholds may be above every observed clear estimate. Move the
        // search band lower instead of silently reverting to a fixed 7-star band.
        while (stars > 1.0 && clearability.Predict(stars) < minClearRate) {
            stars = std::max(1.0, stars - 0.05);
        }
        return stars;
    };
    if (!accuracyCurve.HasObservations() || weightedProfile.scores.empty()) return cautiousTarget(7.0);

    double targetStars = 0.0;
    double bestGain = 0.0;
    const std::string newChartKey = "rankedtools-target";
    const auto consider = [&](double stars, double pp) {
        if (pp <= 0.0) return;
        const double weightedGain = WeightedProfileChange(weightedProfile, newChartKey, pp, true);
        const double gain = RecommendationPriority(weightedGain, clearability.Predict(stars), minClearRate);
        if (gain <= bestGain) return;
        bestGain = gain;
        targetStars = stars;
    };
    const auto pointsTrend = FitPointsTrend(accuracyCurve.Observations());
    const bool scoreSaberPpv3 = system == RatingSystem::ScoreSaber && scoreSaberRealm == ScoreSaberRealm::Ppv3;
    if (!pointsTrend.empty()) {
        for (const auto& point : pointsTrend) {
            if (point.stars < 1.0 || (system == RatingSystem::ScoreSaber && !scoreSaberPpv3 && point.stars > 20.0)) continue;
            const double pp = system == RatingSystem::ScoreSaber && !scoreSaberPpv3
                ? std::min(point.points, ScoreSaberPp(point.stars, .999)) : point.points;
            consider(point.stars, pp);
        }
    } else if (scoreSaberPpv3) {
        // A per-chart scoring curve has no equivalent for a synthetic star rating.
        return cautiousTarget(std::max(1.0, accuracyCurve.MinStars()));
    } else if (system == RatingSystem::ScoreSaber) {
        const double minStars = std::max(1.0, accuracyCurve.MinStars());
        const double maxStars = std::min(20.0, accuracyCurve.MaxStars());
        if (minStars <= maxStars + 1e-6) consider(minStars, ScoreSaberPp(minStars, accuracyCurve.Predict(minStars)));
    } else {
        std::unordered_map<std::string, bool> seen;
        for (const auto& entry : profileScores) {
            if (entry.noFail || !entry.ranked) continue;
            for (const auto& difficulty : entry.difficulties) {
                if (!IsRecommendationCharacteristic(difficulty.characteristic, system) || difficulty.stars <= 0.0) continue;
                const auto scoreKey = ScoreKey(entry, difficulty);
                if (seen.contains(scoreKey)) continue;
                seen[scoreKey] = true;
                consider(difficulty.stars, BeatLeaderPp(accuracyCurve.Predict(difficulty.stars), difficulty));
            }
        }
    }
    return cautiousTarget(targetStars > 0.0 ? targetStars : 7.0);
}

std::vector<MapEntry> MergeRecommendations(std::vector<MapEntry> notPlayed,
                                           std::vector<MapEntry> toImprove,
                                           int limit) {
    std::unordered_map<std::string, MapEntry> unique;
    auto collect = [&unique](std::vector<MapEntry>& entries, bool improvement) {
        for (auto& entry : entries) {
            if (!IsValidSongHash(entry.hash) || entry.difficulties.empty() ||
                !std::isfinite(entry.weightedPpGain) || entry.weightedPpGain <= 0.0) continue;
            entry.priority = entry.weightedPpGain;
            entry.isImprovement = improvement;
            const auto key = Canonical(entry.hash);
            auto found = unique.find(key);
            if (found == unique.end() || entry.priority > found->second.priority ||
                (entry.priority == found->second.priority && improvement)) unique[key] = std::move(entry);
        }
    };
    collect(notPlayed, false);
    collect(toImprove, true);
    std::vector<MapEntry> result;
    result.reserve(unique.size());
    for (auto& [_, entry] : unique) result.push_back(std::move(entry));
    std::sort(result.begin(), result.end(), [](const MapEntry& left, const MapEntry& right) {
        if (left.priority != right.priority) return left.priority > right.priority;
        if (left.songName != right.songName) return left.songName < right.songName;
        return left.hash < right.hash;
    });
    if (limit >= 0 && result.size() > static_cast<size_t>(limit)) result.resize(static_cast<size_t>(limit));
    return result;
}

std::string PlaylistFileName(const std::string& service, ListKind kind) {
    if (kind == ListKind::Sync) return "RankedPractice_Sync.bplist";
    const auto provider = Canonical(service) == "accsaber" ? "AccSaber" : Canonical(service) == "scoresaber" ? "ScoreSaber" : "BeatLeader";
    return std::string("RankedPractice_") + provider +
           (kind == ListKind::Combined ? (Canonical(service) == "accsaber" ? "_APGain.bplist" : "_PPGain.bplist") :
            kind == ListKind::NotPlayed ? "_NotPlayed.bplist" : "_ToImprove.bplist");
}

std::string PlaylistTitle(const std::string& service, ListKind kind) {
    if (kind == ListKind::Sync) return "Sync";
    const auto provider = Canonical(service) == "accsaber" ? "AccSaber" : Canonical(service) == "scoresaber" ? "ScoreSaber" : "BeatLeader";
    return std::string(provider) + (kind == ListKind::Combined ? (Canonical(service) == "accsaber" ? " - AP Gain" : " - PP Gain") :
                                  kind == ListKind::NotPlayed ? " - Not Played" : " - To Improve");
}

std::string ClanPlaylistFileName(const std::string& clanTag, bool perClan) {
    const std::string base = "RankedPractice_BeatLeader_Clan_ToConquer";
    if (!perClan) return base + ".bplist";

    std::string safeTag;
    safeTag.reserve(clanTag.size());
    for (unsigned char character : clanTag) {
        safeTag.push_back(std::isalnum(character) || character == '-' || character == '_'
                              ? static_cast<char>(character)
                              : '_');
    }
    if (safeTag.empty()) safeTag = "clan";
    return base + "_" + safeTag + ".bplist";
}

std::string ClanPlaylistTitle(const std::string& clanScope) {
    return "BeatLeader - Maps to Conquer (" + clanScope + ")";
}

#include "accsaber_model_impl.hpp"

} // namespace rankedpractice
