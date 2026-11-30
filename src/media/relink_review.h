// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/result.h"
#include "project/project.h"

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <vector>

namespace ft::media::relink_review {

// The scanner intentionally shares the existing folder-discovery budget.
// No directory or file symlink is followed. Every suggestion is advisory;
// selecting a candidate is an explicit user operation, never automatic.
inline constexpr int kMaxReviewCandidatesPerAsset = 12;
inline constexpr int kMaxReviewAssets = 500;
inline constexpr int kMaxProbes = 256;

enum class MatchState {
    NoMatch,
    Review,
    Unique,
    Ambiguous,
    ProbeFailed,
    Unreadable,
    Truncated
};

struct Candidate
{
    QString path;
    QString filename;
    QString parentFolder;
    qint64 bytes = 0;
    QDateTime modified;
    MediaInfo probed;
    int score = 0;
    bool exactFilename = false;
    bool matchingStem = false;
    bool matchingSize = false;
    bool matchingTimestamp = false;
    bool compatible = false;
    bool sharedWithAnotherAsset = false;
    QStringList reasons;
    QStringList warnings;

    friend bool operator==(const Candidate&, const Candidate&) = default;
};

struct Entry
{
    Id assetId;
    QString label;
    QString missingPath;
    MediaKind kind = MediaKind::Video;
    MediaInfo expected;
    int clipUses = 0;
    MatchState state = MatchState::NoMatch;
    QString message;
    std::vector<Candidate> candidates;

    friend bool operator==(const Entry&, const Entry&) = default;
};

struct Options
{
    int maxAssets = kMaxReviewAssets;
    int maxCandidatesPerAsset = kMaxReviewCandidatesPerAsset;
    int maxProbes = kMaxProbes;
    bool includeSameStem = true;
    bool validateTimeline = true;
    bool includeUnused = true;
};

struct Report
{
    Id projectId;
    QString projectName;
    QString searchRoot;
    int missingAssets = 0;
    int examinedAssets = 0;
    int scannedFiles = 0;
    int scannedEntries = 0;
    int probedFiles = 0;
    int compatibleChoices = 0;
    int noMatch = 0;
    int ambiguous = 0;
    int uniquelyMatched = 0;
    int incompatible = 0;
    int skippedUnused = 0;
    int skippedBudget = 0;
    bool truncated = false;
    bool cancelled = false;
    QStringList warnings;
    std::vector<Entry> entries;
};

using Cancel = std::function<bool()>;

// Bounded discovery and codec probing are performed by the caller's worker.
// Neither project metadata nor source media are modified by this function.
[[nodiscard]] Result<Report> scan(const Project& project, const QString& directory,
                                  const Options& options = {}, const Cancel& cancel = {});

// Safe conversions for QML; integer byte counts are decimal strings, so JS
// does not silently round 64-bit file sizes.
[[nodiscard]] QString stateName(MatchState state);
[[nodiscard]] QJsonObject toJson(const Report& report, bool includePaths = true);
[[nodiscard]] QJsonObject summary(const Report& report);
[[nodiscard]] std::optional<Candidate> findCandidate(const Report& report, const Id& assetId,
                                                     const QString& path);

// Validate one explicit choice against current editable project state.
// Repeat this at apply time: a worker's old snapshot is not a permit to edit
// a newer document. The returned replacement may be passed to an undo command.
[[nodiscard]] Result<MediaAsset> validateChoice(const Project& current, const Report& report,
                                                const Id& assetId, const QString& path);

// Deterministic candidate scoring also used by unit tests. Scoring alone is
// never enough to cause a relink: ambiguity is always presented to the user.
[[nodiscard]] int scoreCandidate(const MediaAsset& missing, const QString& candidatePath,
                                 qint64 bytes, const QDateTime& modified,
                                 QStringList* evidence = nullptr);

// Return a bounded, escape-safe, human-readable summary of decisions.
[[nodiscard]] QString describe(const Report& report, int maxEntries = 100);

} // namespace ft::media::relink_review
