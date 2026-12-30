# Personal accuracy models

These are the RankedTools forecasting models. ScoreSaber Native obtains its predictions and profile gains from ScoreSaber's Suggestions API.

BeatLeader, ScoreSaber and AccSaber use a sigmoid with a **30-day exponential age-decay time constant** for the accuracy forecast. This supplies personal estimates when points history is sparse or outside the supported rating range, and BeatLeader uses it for clan performance projections. Parameters are fixed to the model evaluated in the recommendation studies.

An observation aged `a` days receives weight `exp(-a / 30)`. Each additional 30 days multiplies its weight by about 0.368; the half-life is about 20.8 days. This is a time constant, not a history cutoff. Missing dates retain weight 0.65; future dates are treated as age zero.

The model regresses logit accuracy against recency-weighted standardized effective stars for BeatLeader/ScoreSaber, or complexity for AccSaber. Each selected account has its own fit. AccSaber fits True Acc, Standard Acc and Tech Acc independently, including valid zero complexity. Overall compares category-specific gains. The intercept is unpenalized and the slope uses a fixed ridge penalty of `0.05 * sum(weights)`. Positive slopes are projected to zero, so harder charts cannot increase predicted accuracy. Single-score and equal-rating histories produce a flat fit. Accuracy is clipped to 0.0001–0.9999 before its logit transform and predictions are bounded to 55–99.9%. The sigmoid continues smoothly outside the observed range.

Weights are rescaled together for the numerical fit, including its ridge penalty, to avoid underflow after long inactivity. Absolute age weights still control score-dot opacity and nearby support. With no new observations, advancing time alone leaves a fit with entirely past dated observations unchanged.

BeatLeader fits one curve from eligible ranked Standard and OneSaber PBs. ScoreSaber and AccSaber use ranked Standard PBs. Training deduplicates exact charts and applies effective modifier stars where available. No Fail and sub-55% scores are excluded. AccSaber also excludes speed-modified plays from accuracy fitting. The star-based selectors use an internal 85% fallback for an empty history. AccSaber categories without eligible observations produce guidance and preserve the existing playlist when no selected category has evidence.

The same 30-day sigmoid applies to every provider and AccSaber category. Clearability retains its separate evidence model and 365-day weighting. PP/AP calculations, category position weighting, strict AccSaber PB replacement rules and posted-score baselines are separate from the accuracy fit.

Quest and PCVR use the same C++ implementation and provider selection. Regression fixtures in `tests/fixtures/beatleader-sigmoid30.json`, originally added for BeatLeader, contain frozen predictions from the evaluated Python model and are checked against all three providers. Additional tests cover zero complexity, category isolation and sparse histories.

## Points chart

The in-game chart uses posted raw PP or AP from the same eligible best scores. Its trend takes a local average with the same 30-day age weighting and a Gaussian rating bandwidth of 0.75 stars or complexity. It stops at the observed rating range and marks its highest sampled value. A history with one distinct rating shows score dots.

Personal playlists forecast raw points from samples of this trend. BeatLeader and ScoreSaber also use it, together with estimated clear chance and weighted profile gain, to choose their unplayed search range. AccSaber uses separate trends for each category. Beyond the observed range, the nearest endpoint fades into the score predicted by the accuracy model over one bandwidth. Sparse profiles with a single rating use the accuracy forecast.

The selected chart's scoring rule converts the points forecast into an equivalent accuracy within the forecast's 55–99.9% accuracy range. The forecast is capped at the upper end and skipped when the points fall below what the chart pays at the lower end. AccSaber rounds down to a whole score and applies its existing best-score replacement rule. BeatLeader can still evaluate eligible speeds and scoring modifiers when enabled. Personal playlists rank by estimated weighted gain with the configured clear-rate threshold and replay grace period.

ScoreSaber fits its profile using the selected realm's stars, posted accuracies and raw PP. Main uses the Default realm's shared accuracy curve. PPv3 uses the leaderboard-specific curve and maximum PP from ScoreSaber for the displayed accuracy and score forecast. The PPv3 star search uses observed PP from that realm to choose a band.
