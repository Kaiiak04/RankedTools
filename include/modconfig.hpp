#pragma once

#include "config-utils/shared/config-utils.hpp"

#include <string>

DECLARE_CONFIG(ModConfig) {
    CONFIG_VALUE(BeatLeaderPlayerId, std::string, "BeatLeader player ID", "");
    CONFIG_VALUE(ScoreSaberPlayerId, std::string, "ScoreSaber player ID", "");
    CONFIG_VALUE(ScoreSaberRealm, int, "ScoreSaber Realm", 2);
    CONFIG_VALUE(ScoreSaberNativePrediction, bool, "ScoreSaber Native PP Prediction", true,
                 "Use ScoreSaber's PPv3 suggestions. Replay Grace Period still applies. Turn this off to use the RankedTools model.");
    CONFIG_VALUE(AccSaberPlayerId, std::string, "AccSaber player ID", "");
    CONFIG_VALUE(BeatLeaderPlayerName, std::string, "Selected BeatLeader account", "");
    CONFIG_VALUE(ScoreSaberPlayerName, std::string, "Selected ScoreSaber account", "");
    CONFIG_VALUE(AccSaberPlayerName, std::string, "Selected AccSaber account", "");
    CONFIG_VALUE(AccSaberCategory, std::string, "AccSaber Category", "overall");
    CONFIG_VALUE(RequiredSyncScoreboards, int, "Required Sync Scoreboards", 2,
                 "Minimum selected scoreboards a chart must be ranked on for Sync. Applies on refresh.");
    CONFIG_VALUE(MaxTracksPerPlaylist, int, "Tracks per playlist", 16);
    CONFIG_VALUE(MinClearRate, int, "Min Clear Rate", 50,
                 "Minimum rough clear estimate for unplayed personal charts, BeatLeader modifier replays that raise the chart's stars, and personalized clan suggestions. Clan PP gap ranking uses a star cap based on this estimate. At 0%, the threshold, chance adjustment, and star cap are disabled.");
    CONFIG_VALUE(ReplayGracePeriodDays, int, "Replay Grace Period", 1,
                 "On refresh, hide recently failed charts and recently cleared replays from personal playlists.");
    CONFIG_VALUE(SeparateNewAndRepeatTracks, bool, "Separate New and Repeat Tracks", false,
                 "Create separate Not Played and To Improve playlists per leaderboard. Off combines both into one PP Gain playlist. Applies on refresh.");
    CONFIG_VALUE(RecordLocalAttempts, bool, "Record local attempts", true,
                 "Log solo results under the configured player IDs. Use your own IDs; disable when viewing another player.");
    CONFIG_VALUE(ImportAttemptHistory, bool, "Import attempt history", true,
                 "Use available BeatLeader and ScoreSaber clear/failure history. Cached and local evidence remains available if an API fails.");
    CONFIG_VALUE(EnableBeatLeader, bool, "Create BeatLeader playlists", true);
    CONFIG_VALUE(BeatLeaderModifiers, bool, "BeatLeader Modifiers", false,
                 "Compare unmodified plays and ranked modifier options for BeatLeader personal and clan playlists.");
    CONFIG_VALUE(EnableScoreSaber, bool, "Create ScoreSaber playlists", true);
    CONFIG_VALUE(EnableAccSaber, bool, "Create AccSaber playlists", false);
    CONFIG_VALUE(EnableClanPlaylist, bool, "Create BeatLeader clan playlist", true);
    CONFIG_VALUE(EnableSyncPlaylist, bool, "Create Sync playlist", false);
    CONFIG_VALUE(LegacyClanPlaylists, bool, "Legacy Clan Playlists", false,
                 "Sort by the clan's PP gap. Min Clear Rate sets the maximum stars. Turn this off to prioritize estimated captures and personal clan impact.");
    CONFIG_VALUE(ClanPlaylistAllClans, bool, "Include all clans (off = main clan)", false);
};
