#include "main.hpp"

#include "bsml/shared/BSML.hpp"
#include "playlist_writer.hpp"
#include "recommendation_api.hpp"
#include "recommendation_view.hpp"
#include "refresh_settings.hpp"
#include "refresh_engine.hpp"
#include "leaderboards.hpp"
#include "account_view.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <iomanip>
#include <sstream>
#include <thread>
#include <utility>

static modloader::ModInfo modInfo{MOD_ID, VERSION, 0};

namespace rankedpractice {

std::atomic<bool> refreshInProgress{false};

static RefreshSettings CaptureRefreshSettings() {
    RefreshSettings settings;
    settings.beatLeaderPlayerId = getModConfig().BeatLeaderPlayerId.GetValue();
    settings.scoreSaberPlayerId = getModConfig().ScoreSaberPlayerId.GetValue();
    settings.scoreSaberRealm = rankedpractice::NormalizeScoreSaberRealm(getModConfig().ScoreSaberRealm.GetValue());
    settings.scoreSaberNativePrediction = getModConfig().ScoreSaberNativePrediction.GetValue();
    settings.accSaberPlayerId = getModConfig().AccSaberPlayerId.GetValue();
    settings.accSaberCategory = NormalizeAccSaberCategory(getModConfig().AccSaberCategory.GetValue());
    settings.requiredSyncScoreboards = NormalizeRequiredSyncScoreboards(getModConfig().RequiredSyncScoreboards.GetValue());
    settings.limit = std::clamp(getModConfig().MaxTracksPerPlaylist.GetValue(), 1, 100);
    settings.minClearRate = NormalizeMinClearRatePercent(getModConfig().MinClearRate.GetValue()) / 100.0;
    settings.replayGracePeriodDays = std::clamp(getModConfig().ReplayGracePeriodDays.GetValue(), 0, kMaxReplayGracePeriodDays);
    settings.separateNewAndRepeatTracks = getModConfig().SeparateNewAndRepeatTracks.GetValue();
    settings.importAttempts = getModConfig().ImportAttemptHistory.GetValue();
    settings.enableBeatLeader = getModConfig().EnableBeatLeader.GetValue();
    settings.beatLeaderModifiers = getModConfig().BeatLeaderModifiers.GetValue();
    settings.enableScoreSaber = getModConfig().EnableScoreSaber.GetValue();
    settings.enableAccSaber = getModConfig().EnableAccSaber.GetValue();
    settings.enableClanPlaylist = getModConfig().EnableClanPlaylist.GetValue();
    settings.enableSyncPlaylist = getModConfig().EnableSyncPlaylist.GetValue();
    settings.legacyClanPlaylists = getModConfig().LegacyClanPlaylists.GetValue();
    settings.allClans = getModConfig().ClanPlaylistAllClans.GetValue();
    return settings;
}

void SetStatus(const std::string& status) {
    SetViewStatus(status);
    PaperLogger.info("{}", status);
}

static void RefreshWorker(const RefreshSettings settings) noexcept {
    try {
        RefreshObserver observer;
        observer.status = SetViewStatus;
        observer.log = [](const std::string& text) { PaperLogger.info("{}", text); };
        observer.playlist = PublishRecommendationPreview;
        observer.clans = PublishClanPreviews;
        observer.ability = PublishAbilityPreview;
        observer.syncError = PublishSyncError;
        observer.playlistError = PublishPlaylistError;
        RunRefresh(settings, observer);
        refreshInProgress.store(false);
    } catch (const std::exception& exception) {
        SetStatus(std::string("Refresh stopped unexpectedly: ") + exception.what());
        refreshInProgress.store(false);
    } catch (...) {
        SetStatus("Refresh stopped unexpectedly due to an unknown error.");
        refreshInProgress.store(false);
    }
}

void StartRefresh() {
    bool expected = false;
    if (!refreshInProgress.compare_exchange_strong(expected, true)) {
        SetStatus("A recommendation refresh is already running.");
        return;
    }
    try {
        auto settings = CaptureRefreshSettings();
        ConfigureRecommendationPreviews(settings.minClearRate, settings.separateNewAndRepeatTracks,
                                         settings.enableBeatLeader, settings.enableScoreSaber, settings.enableClanPlaylist,
                                         settings.enableSyncPlaylist, settings.enableAccSaber, settings.accSaberCategory, settings.requiredSyncScoreboards,
                                         settings.UsesScoreSaberNative());
        SetStatus("Fetching leaderboard data…");
        std::thread(RefreshWorker, std::move(settings)).detach();
    } catch (const std::exception& exception) {
        refreshInProgress.store(false);
        SetStatus(std::string("Could not start refresh: ") + exception.what());
    }
}

} // namespace rankedpractice

static void DidActivate(HMUI::ViewController* self,
                        bool firstActivation,
                        bool addedToHierarchy,
                        bool screenSystemEnabling) {
    (void)addedToHierarchy;
    (void)screenSystemEnabling;
    if (firstActivation) {
        rankedpractice::BuildRecommendationView(self);
    }
    rankedpractice::StartRefresh();
}

namespace {
struct SettingsControls {
    SafePtrUnity<UnityEngine::GameObject> trackLimit, minClearRate, replayGrace, separateTracks, recordAttempts, importAttempts;
    SafePtrUnity<UnityEngine::GameObject> beatLeaderModifiers, scoreSaberRealm, scoreSaberNative, scoreSaberNativeNote;
    SafePtrUnity<UnityEngine::GameObject> accSaberCategory, clanGapOrder, allClans, requiredSync;
};

SettingsControls settingsControls;

UnityEngine::GameObject* DropdownRow(BSML::DropdownListSetting* dropdown, UnityEngine::Transform* container) {
    // BSML attaches the setting to the picker child. The row also contains the label.
    UnityEngine::Transform* row = dropdown->get_transform();
    while (row && row != container) {
        UnityEngine::Transform* parent = row->get_parent();
        if (parent == container) return row->get_gameObject();
        row = parent;
    }
    return dropdown->get_gameObject();
}

void UpdateSettingsVisibility() {
    const auto settings = rankedpractice::CaptureRefreshSettings();
    const auto visible = rankedpractice::VisibleSettings(settings);
    const auto show = [](const auto& object, bool active) { if (object) object->SetActive(active); };
    show(settingsControls.trackLimit, visible.tracks);
    show(settingsControls.minClearRate, visible.minClearRate);
    show(settingsControls.replayGrace, visible.personalPlaylists);
    show(settingsControls.separateTracks, visible.personalPlaylists);
    show(settingsControls.recordAttempts, visible.tracks);
    show(settingsControls.importAttempts, visible.attemptHistory);
    show(settingsControls.beatLeaderModifiers, visible.beatLeaderModifiers);
    show(settingsControls.scoreSaberRealm, visible.scoreSaberRealm);
    show(settingsControls.scoreSaberNative, visible.scoreSaberNative);
    show(settingsControls.scoreSaberNativeNote, visible.scoreSaberNative && settings.UsesScoreSaberNative());
    show(settingsControls.accSaberCategory, settings.enableAccSaber);
    show(settingsControls.clanGapOrder, settings.enableClanPlaylist);
    show(settingsControls.allClans, settings.enableClanPlaylist);
    show(settingsControls.requiredSync, settings.enableSyncPlaylist);
    rankedpractice::RebuildSettingsLayout();
}
} // namespace

static void SettingsDidActivate(HMUI::ViewController* self,
                                bool firstActivation,
                                bool addedToHierarchy,
                                bool screenSystemEnabling) {
    (void)addedToHierarchy;
    (void)screenSystemEnabling;
    if (!firstActivation) {
        rankedpractice::RefreshAccountSettings();
        UpdateSettingsVisibility();
        return;
    }

    auto* container = BSML::Lite::CreateScrollableSettingsContainer(self->get_transform());
    auto parent = container->get_transform();
    rankedpractice::BuildAccountSettings(parent);
    settingsControls.trackLimit = AddConfigValueIncrementInt(parent, getModConfig().MaxTracksPerPlaylist, 1, 1, 100)->get_gameObject();
    auto& clearRate = getModConfig().MinClearRate;
    clearRate.SetValue(rankedpractice::NormalizeMinClearRatePercent(clearRate.GetValue()));
    auto* slider = AddConfigValueSlider(parent, clearRate, 0, 5.0f, 0.0f, 95.0f);
    slider->isInt = true;
    slider->formatter = [](float value) { return StringW(std::to_string(rankedpractice::NormalizeMinClearRatePercent(static_cast<int>(value))) + "%"); };
    slider->set_Value(static_cast<float>(clearRate.GetValue()));
    settingsControls.minClearRate = slider->get_gameObject();
    const auto addVisibilityToggle = [&](ConfigUtils::ConfigValue<bool>& setting, const char* label = nullptr) {
        auto* toggle = BSML::Lite::CreateToggle(parent, label ? label : setting.GetName(), setting.GetValue(), [&setting](bool value) {
            setting.SetValue(value);
            UpdateSettingsVisibility();
        });
        if (!setting.GetHoverHint().empty()) BSML::Lite::AddHoverHint(toggle, setting.GetHoverHint());
        return toggle->get_gameObject();
    };
    auto& replayGrace = getModConfig().ReplayGracePeriodDays;
    replayGrace.SetValue(std::clamp(replayGrace.GetValue(), 0, rankedpractice::kMaxReplayGracePeriodDays));
    auto* replayGraceSlider = BSML::Lite::CreateSliderSetting(parent, replayGrace.GetName(), 1.0f, replayGrace.GetValue(),
        0.0f, rankedpractice::kMaxReplayGracePeriodDays, 0.0f, [&replayGrace](float value) {
            replayGrace.SetValue(static_cast<int>(value));
            UpdateSettingsVisibility();
        });
    replayGraceSlider->get_transform().cast<UnityEngine::RectTransform>()->set_sizeDelta({0, 8});
    BSML::Lite::AddHoverHint(replayGraceSlider, replayGrace.GetHoverHint());
    replayGraceSlider->isInt = true;
    replayGraceSlider->formatter = [](float value) {
        const auto days = static_cast<int>(value);
        return days == 0 ? StringW("Off") : StringW(std::to_string(days) + (days == 1 ? " day" : " days"));
    };
    replayGraceSlider->set_Value(static_cast<float>(replayGrace.GetValue()));
    settingsControls.replayGrace = replayGraceSlider->get_gameObject();
    settingsControls.separateTracks = AddConfigValueToggle(parent, getModConfig().SeparateNewAndRepeatTracks)->get_gameObject();
    settingsControls.recordAttempts = AddConfigValueToggle(parent, getModConfig().RecordLocalAttempts)->get_gameObject();
    settingsControls.importAttempts = AddConfigValueToggle(parent, getModConfig().ImportAttemptHistory)->get_gameObject();
    addVisibilityToggle(getModConfig().EnableBeatLeader);
    settingsControls.beatLeaderModifiers = AddConfigValueToggle(parent, getModConfig().BeatLeaderModifiers)->get_gameObject();
    addVisibilityToggle(getModConfig().EnableScoreSaber);
    std::array<std::string_view, 2> realmLabels{"Main (Default)", "PPv3"};
    const auto scoreSaberRealm = rankedpractice::NormalizeScoreSaberRealm(getModConfig().ScoreSaberRealm.GetValue());
    auto* realmDropdown = BSML::Lite::CreateDropdown(parent, "ScoreSaber Realm",
        StringW(realmLabels[scoreSaberRealm == rankedpractice::ScoreSaberRealm::Ppv3 ? 1 : 0]), realmLabels,
        [realmLabels](StringW value) {
            getModConfig().ScoreSaberRealm.SetValue(value == realmLabels[1] ? 2 : 1);
            UpdateSettingsVisibility();
        });
    BSML::Lite::AddHoverHint(realmDropdown, "Main uses RankedTools predictions. ScoreSaber Native is available in PPv3.");
    settingsControls.scoreSaberRealm = DropdownRow(realmDropdown, parent);
    settingsControls.scoreSaberNative = addVisibilityToggle(getModConfig().ScoreSaberNativePrediction);
    auto* nativeSettingsNote = BSML::Lite::CreateText(parent,
        "Native uses ScoreSaber's suggestions and Replay Grace Period.", TMPro::FontStyles::Normal, 3.0f);
    nativeSettingsNote->set_enableWordWrapping(true);
    settingsControls.scoreSaberNativeNote = nativeSettingsNote->get_gameObject();
    addVisibilityToggle(getModConfig().EnableAccSaber);
    std::array<std::string_view, 4> categoryLabels{"Overall", "True Acc", "Standard Acc", "Tech Acc"};
    auto* accSaberCategory = BSML::Lite::CreateDropdown(parent, "AccSaber Category",
        StringW(rankedpractice::AccSaberCategoryName(getModConfig().AccSaberCategory.GetValue())), categoryLabels,
        [categoryLabels](StringW value) {
            for (size_t i = 0; i < categoryLabels.size(); ++i)
                if (value == categoryLabels[i]) getModConfig().AccSaberCategory.SetValue(std::string(rankedpractice::kAccSaberCategories[i]));
        });
    settingsControls.accSaberCategory = DropdownRow(accSaberCategory, parent);
    addVisibilityToggle(getModConfig().EnableClanPlaylist);
    settingsControls.clanGapOrder = addVisibilityToggle(getModConfig().LegacyClanPlaylists, "Rank Clan Maps by PP Gap");
    settingsControls.allClans = AddConfigValueToggle(parent, getModConfig().ClanPlaylistAllClans)->get_gameObject();
    addVisibilityToggle(getModConfig().EnableSyncPlaylist);
    getModConfig().RequiredSyncScoreboards.SetValue(rankedpractice::NormalizeRequiredSyncScoreboards(getModConfig().RequiredSyncScoreboards.GetValue()));
    settingsControls.requiredSync = AddConfigValueIncrementInt(parent, getModConfig().RequiredSyncScoreboards, 1, 2,
        static_cast<int>(rankedpractice::kLeaderboardServices.size()))->get_gameObject();
    UpdateSettingsVisibility();
}

MOD_EXTERN_FUNC void setup(CModInfo* info) noexcept {
    *info = modInfo.to_c();
    Paper::Logger::RegisterFileContextId(PaperLogger.tag);
    PaperLogger.info("RankedTools loaded.");
}

MOD_EXTERN_FUNC void late_load() noexcept {
    il2cpp_functions::Init();
    getModConfig().Init(modInfo);
    rankedpractice::InstallAttemptRecorder();
    BSML::Init();
    if (!BSML::Register::RegisterSettingsMenu("RankedTools", SettingsDidActivate, false)) {
        PaperLogger.error("Failed to register RankedTools settings menu.");
    }
    BSML::Register::RegisterMainMenuViewControllerMethod(
        "RankedTools", "RankedTools", "Refresh ranked and clan playlists", DidActivate);
    PaperLogger.info("RankedTools menu registered.");
}
