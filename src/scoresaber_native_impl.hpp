// Included inside recommendation_api.cpp's private namespace.
bool ReadSuggestionValue(const rapidjson::Value& object, const char* key, double& value,
                         double maximum = std::numeric_limits<double>::max()) {
    return object.IsObject() && object.HasMember(key) && object[key].IsNumber() &&
        ReadNumber(object, key, value) && std::isfinite(value) && value >= 0.0 && value <= maximum;
}

bool ParseScoreSaberSuggestions(const std::string& body, ScoreSaberRealm realm,
                               ScoreSaberNativeLists& lists, std::string& error) {
    rapidjson::Document document;
    document.Parse(body.c_str());
    if (document.HasParseError() || !document.IsObject() || !document.HasMember("playNext") ||
        !document["playNext"].IsArray() || !document.HasMember("improve") || !document["improve"].IsArray()) {
        error = "ScoreSaber Native returned an invalid suggestions response.";
        return false;
    }

    const auto parse = [&](const char* name, bool improvement, std::vector<MapEntry>& entries) {
        for (const auto& row : document[name].GetArray()) {
            error = std::string("ScoreSaber Native returned an invalid ") + name + " suggestion.";
            if (!row.IsObject() || !row.HasMember("leaderboard") || !row["leaderboard"].IsObject() ||
                !row.HasMember("current")) return false;
            const auto& leaderboard = row["leaderboard"];
            if (!HasScoreSaberRealm(leaderboard, realm)) {
                error = "ScoreSaber Native returned a chart from a different realm.";
                return false;
            }
            std::string mode;
            if (!leaderboard.HasMember("difficulty") || !ReadString(leaderboard["difficulty"], "gameMode", mode) ||
                NormalizeCharacteristic(mode).empty()) return false;

            std::vector<MapEntry> charts;
            VisitJson(leaderboard, Context{}, charts);
            if (charts.size() != 1 || charts.front().difficulties.size() != 1) return false;
            auto entry = std::move(charts.front());
            const auto& difficulty = entry.difficulties.front();
            Context identity;
            identity.hash = entry.hash;
            identity.characteristic = difficulty.characteristic;
            identity.difficulty = difficulty.name;
            if (!entry.ranked || !IsDigits(entry.leaderboardId) || !SyncIdentity(identity) ||
                !ReadSuggestionValue(row, "accuracy", entry.predictedAccuracy, 1.0) ||
                !ReadSuggestionValue(row, "pp", entry.predictedPp) ||
                !ReadSuggestionValue(row, "gain", entry.weightedPpGain)) return false;
            if (improvement) {
                if (!ReadSuggestionValue(row["current"], "accuracy", entry.accuracy, 1.0) ||
                    !ReadSuggestionValue(row["current"], "pp", entry.currentPp)) return false;
            } else if (!row["current"].IsNull()) return false;
            entry.isImprovement = improvement;
            entry.priority = entry.weightedPpGain;
            entries.push_back(std::move(entry));
        }
        return true;
    };
    if (!parse("playNext", false, lists.playNext) || !parse("improve", true, lists.improve)) return false;
    error.clear();
    return true;
}

void LoadScoreSaberNativeGrace(const std::string& playerUrl, ScoreSaberRealm realm, ScoreHistory& history,
                              ScoreSaberNativeLists& lists, const HttpGetter& get, bool pace) {
    std::vector<Attempt> attempts;
    std::string warning;
    const auto warn = [&history](const std::string& message) {
        if (!history.attemptWarning.empty()) history.attemptWarning += " ";
        history.attemptWarning += message;
    };
    if (!ReadAttemptHistory("scoresaber", lists.playerId, attempts, warning)) warn(warning);
    warning.clear();
    const double now = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto recent = [&](int page) {
        return playerUrl + "/scores?personalBest=" + (lists.importAttempts ? "all" : "true") +
            "&sort=recent&realmId=" + ScoreSaberRealmQuery(realm) + "&limit=100&from=" +
            AttemptUtcDate(now - 86400.0 * lists.graceDays) + "&page=" + std::to_string(page);
    };
    std::vector<MapEntry> scores;
    bool complete;
    if (lists.importAttempts) {
        std::vector<Attempt> fetched;
        complete = FetchPages<Attempt>(recent, fetched, warning, [realm](const auto& body, auto& rows, auto& error, auto* page) {
            return ParseAttemptPage(body, rows, error, page, RatingSystem::ScoreSaber, realm);
        }, get, pace, 200);
        if (complete && !fetched.empty()) {
            std::vector<Attempt> merged;
            if (SaveAttemptHistory("scoresaber", lists.playerId, fetched, merged, warning)) attempts = std::move(merged);
            else {
                MergeAttempts(attempts, fetched);
                warn(warning);
            }
        }
    } else {
        complete = FetchPages<MapEntry>(recent, scores, warning, [realm](const auto& body, auto& rows, auto& error, auto* page) {
            return ParseScoreSaberEntries(body, rows, error, page, realm, true);
        }, get, pace, 200);
    }
    if (!complete) {
        scores.clear();
        warn("ScoreSaber Native grace history unavailable. " + warning + " Using cached and local attempts.");
    }
    FilterRecentRecommendations(lists.playNext, scores, attempts, lists.graceDays);
    FilterRecentRecommendations(lists.improve, scores, attempts, lists.graceDays);
}

bool FetchScoreSaberNative(const std::string& playerId, ListKind kind, int limit, std::vector<MapEntry>& entries,
                           std::string& error, ScoreHistory& history, int replayGracePeriodDays, ScoreSaberRealm realm,
                           const HttpGetter& get = HttpGet, bool pace = true) {
    entries.clear();
    error.clear();
    if (!IsDigits(playerId)) { error = "Enter a numeric ScoreSaber player ID in Mod Settings."; return false; }
    if (kind == ListKind::Sync) { error = "ScoreSaber Native provides personal playlists."; return false; }
    if (realm != ScoreSaberRealm::Ppv3) {
        error = "ScoreSaber Native suggestions require the PPv3 realm. Select PPv3 or turn off ScoreSaber Native PP Prediction to use Main.";
        return false;
    }
    const int days = std::clamp(replayGracePeriodDays, 0, kMaxReplayGracePeriodDays);
    auto& cached = history.scoreSaberNativeLists;
    if (!cached || cached->playerId != playerId || cached->graceDays != days || cached->importAttempts != history.importAttempts) {
        cached.reset();
        history.attemptWarning.clear();
        const auto playerUrl = "https://scoresaber.com/api/v2/players/" + playerId;
        std::string body, failure;
        if (!get(playerUrl + "/suggestions?realmId=" + ScoreSaberRealmQuery(realm), body, failure)) {
            error = "ScoreSaber Native suggestions unavailable. " + failure;
            return false;
        }
        ScoreSaberNativeLists lists{playerId, days, history.importAttempts};
        if (!ParseScoreSaberSuggestions(body, realm, lists, error)) return false;
        if (days > 0 && (!lists.playNext.empty() || !lists.improve.empty()))
            LoadScoreSaberNativeGrace(playerUrl, realm, history, lists, get, pace);
        cached = std::move(lists);
    }

    std::vector<MapEntry> ordered = kind == ListKind::ToImprove ? cached->improve : cached->playNext;
    if (kind == ListKind::Combined) {
        ordered.insert(ordered.end(), cached->improve.begin(), cached->improve.end());
        std::stable_sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
            return a.weightedPpGain > b.weightedPpGain;
        });
    }
    std::unordered_set<std::string> songs;
    for (auto& entry : ordered) {
        if (limit >= 0 && entries.size() >= static_cast<size_t>(limit)) break;
        if (songs.insert(Lower(entry.hash)).second) entries.push_back(std::move(entry));
    }
    return true;
}
