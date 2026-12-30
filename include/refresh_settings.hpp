#pragma once

#include "recommendation.hpp"
#include <string>

namespace rankedpractice {

// Capture on the main thread. The refresh worker owns its copy for the whole run.
struct RefreshSettings {
    std::string beatLeaderPlayerId;
    std::string scoreSaberPlayerId;
    std::string accSaberPlayerId;
    std::string accSaberCategory{"overall"};
    int requiredSyncScoreboards{2};
    int limit{16};
    double minClearRate{0.50};
    int replayGracePeriodDays{kDefaultReplayGracePeriodDays};
    bool separateNewAndRepeatTracks{false};
    bool importAttempts{true};
    bool enableBeatLeader{true};
    bool enableScoreSaber{true};
    bool enableAccSaber{false};
    bool enableClanPlaylist{true};
    bool enableSyncPlaylist{false};
    bool legacyClanPlaylists{false};
    bool allClans{false};
    bool beatLeaderModifiers{false};
    ScoreSaberRealm scoreSaberRealm{ScoreSaberRealm::Ppv3};
    bool scoreSaberNativePrediction{true};

    bool UsesScoreSaberNative() const {
        return UsesScoreSaberNativePrediction(scoreSaberRealm, scoreSaberNativePrediction);
    }
};

struct SettingsVisibility {
    bool personalPlaylists, tracks, minClearRate, attemptHistory;
    bool beatLeaderModifiers, scoreSaberRealm, scoreSaberNative;
};

inline SettingsVisibility VisibleSettings(const RefreshSettings& settings) {
    const bool personal = settings.enableBeatLeader || settings.enableScoreSaber || settings.enableAccSaber;
    const bool native = settings.enableScoreSaber && settings.UsesScoreSaberNative();
    const bool local = settings.enableBeatLeader || settings.enableClanPlaylist || settings.enableAccSaber ||
        (settings.enableScoreSaber && !native);
    return {
        personal, personal || settings.enableClanPlaylist, local,
        local || (native && settings.replayGracePeriodDays > 0),
        settings.enableBeatLeader || settings.enableClanPlaylist,
        settings.enableScoreSaber || settings.enableSyncPlaylist,
        settings.enableScoreSaber && settings.scoreSaberRealm == ScoreSaberRealm::Ppv3
    };
}

} // namespace rankedpractice
