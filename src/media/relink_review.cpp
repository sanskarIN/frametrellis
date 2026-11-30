// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/relink_review.h"

#include "media/folder_import.h"
#include "media/media_probe.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <limits>
#include <tuple>
#include <utility>

namespace ft::media::relink_review {

namespace {

bool cancelled(const Cancel& cancel)
{
    return cancel && cancel();
}

QString normalizedName(const QString& path)
{
    return QFileInfo(path).fileName().normalized(QString::NormalizationForm_C).toCaseFolded();
}

QString normalizedStem(const QString& path)
{
    return QFileInfo(path).completeBaseName().normalized(QString::NormalizationForm_C).toCaseFolded();
}

QString normalizedSuffix(const QString& path)
{
    return QFileInfo(path).suffix().toCaseFolded();
}

QString normalizedParent(const QString& path)
{
    return QFileInfo(path).dir().dirName().normalized(QString::NormalizationForm_C).toCaseFolded();
}

QString sizeText(qint64 value)
{
    return value >= 0 ? QString::number(value) : QStringLiteral("unknown");
}

QString safeName(const QString& input, int limit = 200)
{
    QString result;
    result.reserve(std::min<qsizetype>(limit, input.size()));
    for (const QChar character : input) {
        if (result.size() >= limit) {
            break;
        }
        if (character.isNull() || character.category() == QChar::Other_Control ||
            character == QLatin1Char('\n') || character == QLatin1Char('\r') ||
            character == QLatin1Char('\t')) {
            result += QLatin1Char(' ');
        } else {
            result += character;
        }
    }
    return result.simplified();
}

bool timestampMatches(const QDateTime& earlier, const QDateTime& later)
{
    if (!earlier.isValid() || !later.isValid()) {
        return false;
    }
    if (earlier.time().msec() == 0) {
        return earlier.toSecsSinceEpoch() == later.toSecsSinceEpoch();
    }
    return earlier.toMSecsSinceEpoch() == later.toMSecsSinceEpoch();
}

bool isCurrentlyOffline(const MediaAsset& asset)
{
    if (asset.status == MediaStatus::Missing) {
        return true;
    }
    const QFileInfo file(asset.filePath);
    return !file.isFile() || file.isSymLink();
}

QString clippedPath(const QString& path)
{
    // Do not leak arbitrary control characters into reports or console output.
    return safeName(QDir::toNativeSeparators(path), kMaxMediaPathLength);
}

QString stateMessage(MatchState state)
{
    switch (state) {
    case MatchState::NoMatch:
        return QStringLiteral("No matching filenames were found in this folder.");
    case MatchState::Review:
        return QStringLiteral("Review the possible replacements and choose one explicitly.");
    case MatchState::Unique:
        return QStringLiteral("One compatible candidate was found; confirm it before relinking.");
    case MatchState::Ambiguous:
        return QStringLiteral("Several possible replacements exist; no automatic choice is safe.");
    case MatchState::ProbeFailed:
        return QStringLiteral("Possible files could not be decoded or did not match media type.");
    case MatchState::Unreadable:
        return QStringLiteral("No compatible replacement could preserve the current edits.");
    case MatchState::Truncated:
        return QStringLiteral("The search limit was reached; results cannot prove uniqueness.");
    }
    return QStringLiteral("Unknown match state.");
}

int uses(const Project& project, const Id& id)
{
    int count = 0;
    for (const Track& track : project.timeline().tracks()) {
        for (const Clip& clip : track.clips) {
            if (clip.assetId == id) {
                ++count;
            }
        }
    }
    return count;
}

bool validOptions(const Options& options)
{
    return options.maxAssets > 0 && options.maxAssets <= kMaxReviewAssets &&
           options.maxCandidatesPerAsset > 0 &&
           options.maxCandidatesPerAsset <= kMaxReviewCandidatesPerAsset &&
           options.maxProbes > 0 && options.maxProbes <= kMaxProbes;
}

struct FileRecord
{
    QString path;
    QString name;
    QString stem;
    QString suffix;
    QString parent;
    qint64 bytes = 0;
    QDateTime modified;
    QString identity;
};

FileRecord record(const QString& path)
{
    const QFileInfo info(path);
    FileRecord result;
    result.path = info.absoluteFilePath();
    result.name = normalizedName(path);
    result.stem = normalizedStem(path);
    result.suffix = normalizedSuffix(path);
    result.parent = normalizedParent(path);
    result.bytes = info.size();
    result.modified = info.lastModified();
    result.identity = canonicalMediaKey(result.path);
    return result;
}

bool candidateLess(const Candidate& left, const Candidate& right)
{
    if (left.compatible != right.compatible) {
        return left.compatible;
    }
    if (left.score != right.score) {
        return left.score > right.score;
    }
    const int byPath = QString::compare(left.path, right.path, Qt::CaseInsensitive);
    if (byPath != 0) {
        return byPath < 0;
    }
    return left.path < right.path;
}

bool recordLess(const FileRecord& left, const FileRecord& right)
{
    const int compare = QString::compare(left.path, right.path, Qt::CaseInsensitive);
    if (compare) {
        return compare < 0;
    }
    return left.path < right.path;
}

QStringList independentWarnings(const MediaAsset& missing, const MediaInfo& info,
                                const FileRecord& file)
{
    QStringList warnings;
    if (missing.info.fileSize > 0 && info.fileSize > 0 &&
        missing.info.fileSize != info.fileSize) {
        warnings << QStringLiteral("File size differs from the imported source.");
    }
    if (missing.info.lastModified.isValid() &&
        !timestampMatches(missing.info.lastModified, file.modified)) {
        warnings << QStringLiteral("Modification time differs from the imported source.");
    }
    if (missing.info.width > 0 && info.width > 0 && missing.info.width != info.width) {
        warnings << QStringLiteral("Source width has changed.");
    }
    if (missing.info.height > 0 && info.height > 0 && missing.info.height != info.height) {
        warnings << QStringLiteral("Source height has changed.");
    }
    if (missing.info.audioChannels > 0 && info.audioChannels > 0 &&
        missing.info.audioChannels != info.audioChannels) {
        warnings << QStringLiteral("Audio channel count has changed.");
    }
    if (missing.info.audioSampleRate > 0 && info.audioSampleRate > 0 &&
        missing.info.audioSampleRate != info.audioSampleRate) {
        warnings << QStringLiteral("Audio sample rate has changed.");
    }
    if (missing.info.kind == MediaKind::Video &&
        missing.info.frameRate.isPositive() && info.frameRate.isPositive() &&
        !(missing.info.frameRate == info.frameRate)) {
        warnings << QStringLiteral("Native frame rate differs from the imported source.");
    }
    if (missing.info.durationUs > 0 && info.durationUs > 0 &&
        missing.info.durationUs != info.durationUs) {
        warnings << QStringLiteral("Source duration has changed.");
    }
    if (missing.info.videoCodec != info.videoCodec &&
        !missing.info.videoCodec.isEmpty() && !info.videoCodec.isEmpty()) {
        warnings << QStringLiteral("Video codec has changed.");
    }
    if (missing.info.audioCodec != info.audioCodec &&
        !missing.info.audioCodec.isEmpty() && !info.audioCodec.isEmpty()) {
        warnings << QStringLiteral("Audio codec has changed.");
    }
    return warnings;
}

bool validateAgainstTimeline(const Project& project, const MediaAsset& original,
                             const FileRecord& file, const MediaInfo& info,
                             QStringList* warnings)
{
    if (info.kind != original.info.kind) {
        warnings->append(QStringLiteral("The file has a different media kind."));
        return false;
    }
    // A replacement must not introduce duplicate source identities in the media bin.
    if (const MediaAsset* other = project.assetByPath(file.path);
        other && other->id != original.id) {
        warnings->append(QStringLiteral("This file is already a different media-bin entry."));
        return false;
    }
    MediaAsset replacement = original;
    replacement.filePath = file.path;
    replacement.info = info;
    replacement.status = MediaStatus::Online;

    Project trial = project;
    if (!trial.replaceAsset(replacement)) {
        warnings->append(QStringLiteral("The replacement could not be assigned to this project."));
        return false;
    }
    if (!trial.validate()) {
        warnings->append(
            QStringLiteral("The replacement is incompatible with existing timeline edits."));
        return false;
    }
    return true;
}

QJsonObject candidateToJson(const Candidate& candidate, bool includePaths)
{
    QJsonObject object{
        {QStringLiteral("filename"), candidate.filename},
        {QStringLiteral("parentFolder"), safeName(candidate.parentFolder)},
        {QStringLiteral("score"), candidate.score},
        {QStringLiteral("bytes"), sizeText(candidate.bytes)},
        {QStringLiteral("kind"), mediaKindToString(candidate.probed.kind)},
        {QStringLiteral("compatible"), candidate.compatible},
        {QStringLiteral("exactFilename"), candidate.exactFilename},
        {QStringLiteral("matchingStem"), candidate.matchingStem},
        {QStringLiteral("matchingSize"), candidate.matchingSize},
        {QStringLiteral("matchingTimestamp"), candidate.matchingTimestamp},
        {QStringLiteral("sharedWithAnotherAsset"), candidate.sharedWithAnotherAsset},
        {QStringLiteral("width"), candidate.probed.width},
        {QStringLiteral("height"), candidate.probed.height},
        {QStringLiteral("hasVideo"), candidate.probed.hasVideo},
        {QStringLiteral("hasAudio"), candidate.probed.hasAudio},
        {QStringLiteral("audioChannels"), candidate.probed.audioChannels},
        {QStringLiteral("audioSampleRate"), candidate.probed.audioSampleRate},
        {QStringLiteral("durationUs"), QString::number(candidate.probed.durationUs)},
        {QStringLiteral("videoCodec"), candidate.probed.videoCodec},
        {QStringLiteral("audioCodec"), candidate.probed.audioCodec},
    };
    if (includePaths) {
        object.insert(QStringLiteral("path"), clippedPath(candidate.path));
    }
    if (candidate.modified.isValid()) {
        object.insert(QStringLiteral("modified"),
                      candidate.modified.toUTC().toString(Qt::ISODateWithMs));
    }
    QJsonArray evidence;
    for (const QString& reason : candidate.reasons) {
        evidence.append(reason);
    }
    QJsonArray warnings;
    for (const QString& message : candidate.warnings) {
        warnings.append(message);
    }
    object.insert(QStringLiteral("evidence"), evidence);
    object.insert(QStringLiteral("warnings"), warnings);
    return object;
}

QJsonObject entryToJson(const Entry& entry, bool includePaths)
{
    QJsonObject object{
        {QStringLiteral("assetId"), entry.assetId},
        {QStringLiteral("name"), safeName(entry.label)},
        {QStringLiteral("kind"), mediaKindToString(entry.kind)},
        {QStringLiteral("clipUses"), entry.clipUses},
        {QStringLiteral("state"), stateName(entry.state)},
        {QStringLiteral("message"), entry.message},
        {QStringLiteral("candidateCount"), static_cast<int>(entry.candidates.size())},
    };
    if (includePaths) {
        object.insert(QStringLiteral("missingPath"), clippedPath(entry.missingPath));
    }
    QJsonArray choices;
    for (const Candidate& candidate : entry.candidates) {
        choices.append(candidateToJson(candidate, includePaths));
    }
    object.insert(QStringLiteral("candidates"), choices);
    return object;
}

int maxCount(int number, int cap)
{
    return std::min(std::max(0, number), cap);
}

} // namespace

int scoreCandidate(const MediaAsset& missing, const QString& candidatePath, qint64 bytes,
                   const QDateTime& modified, QStringList* evidence)
{
    if (candidatePath.isEmpty()) {
        return 0;
    }
    int score = 0;
    const QString missingName = normalizedName(missing.filePath);
    const QString candidateName = normalizedName(candidatePath);
    const QString missingStem = normalizedStem(missing.filePath);
    const QString candidateStem = normalizedStem(candidatePath);
    if (!missingName.isEmpty() && missingName == candidateName) {
        score += 60;
        if (evidence) {
            evidence->append(QStringLiteral("Filename matches the missing source."));
        }
    } else if (!missingStem.isEmpty() && missingStem == candidateStem) {
        score += 30;
        if (evidence) {
            evidence->append(QStringLiteral("Base filename matches; extension differs."));
        }
    }
    if (normalizedSuffix(missing.filePath) == normalizedSuffix(candidatePath)) {
        score += 8;
        if (evidence) {
            evidence->append(QStringLiteral("File extension matches."));
        }
    }
    if (missing.info.fileSize > 0 && bytes == missing.info.fileSize) {
        score += 20;
        if (evidence) {
            evidence->append(QStringLiteral("Recorded byte size matches."));
        }
    }
    if (timestampMatches(missing.info.lastModified, modified)) {
        score += 12;
        if (evidence) {
            evidence->append(QStringLiteral("Recorded modification time matches."));
        }
    }
    if (!normalizedParent(missing.filePath).isEmpty() &&
        normalizedParent(missing.filePath) == normalizedParent(candidatePath)) {
        score += 6;
        if (evidence) {
            evidence->append(QStringLiteral("Containing folder name matches."));
        }
    }
    return score;
}

Result<Report> scan(const Project& project, const QString& directory, const Options& options,
                    const Cancel& cancel)
{
    if (!validOptions(options)) {
        return makeError(ErrorCode::OutOfRange, QStringLiteral("Invalid relink review limits."));
    }
    if (cancelled(cancel)) {
        return makeError(ErrorCode::Cancelled, QStringLiteral("Relink review cancelled."));
    }
    Report result;
    result.projectId = project.id();
    result.projectName = project.name();
    result.searchRoot = QDir::cleanPath(QFileInfo(directory).absoluteFilePath());

    std::vector<std::pair<MediaAsset, int>> missing;
    for (const MediaAsset& asset : project.media()) {
        if (!isCurrentlyOffline(asset)) {
            continue;
        }
        ++result.missingAssets;
        const int count = uses(project, asset.id);
        if (!options.includeUnused && count == 0) {
            ++result.skippedUnused;
            continue;
        }
        if (static_cast<int>(missing.size()) >= options.maxAssets) {
            ++result.skippedBudget;
            continue;
        }
        missing.emplace_back(asset, count);
    }
    if (missing.empty()) {
        if (result.skippedBudget > 0) {
            result.truncated = true;
        }
        return result;
    }
    const auto discovered = discoverImportableFiles(result.searchRoot);
    if (!discovered) {
        return discovered.error();
    }
    if (cancelled(cancel)) {
        return makeError(ErrorCode::Cancelled, QStringLiteral("Relink review cancelled."));
    }
    result.scannedEntries = discovered->visitedEntries;
    result.scannedFiles = static_cast<int>(discovered->files.size());
    result.truncated = discovered->truncated || result.skippedBudget > 0;
    if (result.truncated) {
        result.warnings << QStringLiteral(
            "The search was truncated; a second matching file might exist outside the scan.");
    }
    std::vector<FileRecord> records;
    records.reserve(discovered->files.size());
    QHash<QString, std::vector<int>> byName;
    QHash<QString, std::vector<int>> byStem;
    for (const QString& path : discovered->files) {
        const QFileInfo info(path);
        if (!info.isFile() || info.isSymLink() || !info.isReadable()) {
            continue;
        }
        const int index = static_cast<int>(records.size());
        records.emplace_back(record(path));
        byName[records.back().name].push_back(index);
        byStem[records.back().stem].push_back(index);
    }
    // Repeated missing-source names can map to one physical file. Never auto-pick
    // them based on scan order: present the collision in every affected row.
    QHash<QString, int> originalNameCounts;
    for (const auto& [asset, count] : missing) {
        Q_UNUSED(count);
        ++originalNameCounts[normalizedName(asset.filePath)];
    }
    QHash<QString, MediaInfo> probeCache;
    QSet<QString> failedProbes;
    QHash<QString, int> candidatePathUses;

    for (const auto& [asset, clipUses] : missing) {
        if (cancelled(cancel)) {
            return makeError(ErrorCode::Cancelled, QStringLiteral("Relink review cancelled."));
        }
        Entry entry;
        entry.assetId = asset.id;
        entry.label = asset.name.isEmpty() ? QFileInfo(asset.filePath).fileName() : asset.name;
        entry.missingPath = asset.filePath;
        entry.kind = asset.info.kind;
        entry.expected = asset.info;
        entry.clipUses = clipUses;
        const QString name = normalizedName(asset.filePath);
        const QString stem = normalizedStem(asset.filePath);

        QSet<int> eligible;
        for (const int index : byName.value(name)) {
            eligible.insert(index);
        }
        if (options.includeSameStem && !stem.isEmpty()) {
            for (const int index : byStem.value(stem)) {
                eligible.insert(index);
            }
        }
        std::vector<int> sorted(eligible.cbegin(), eligible.cend());
        std::sort(sorted.begin(), sorted.end(), [&](int left, int right) {
            const FileRecord& a = records.at(static_cast<std::size_t>(left));
            const FileRecord& b = records.at(static_cast<std::size_t>(right));
            const int scoreA = scoreCandidate(asset, a.path, a.bytes, a.modified);
            const int scoreB = scoreCandidate(asset, b.path, b.bytes, b.modified);
            return scoreA == scoreB ? recordLess(a, b) : scoreA > scoreB;
        });

        int failed = 0;
        int wrongKind = 0;
        int unsuitable = 0;
        const int visible = maxCount(options.maxCandidatesPerAsset,
                                     static_cast<int>(sorted.size()));
        for (int i = 0; i < visible; ++i) {
            if (cancelled(cancel)) {
                return makeError(ErrorCode::Cancelled, QStringLiteral("Relink review cancelled."));
            }
            const FileRecord& file = records.at(static_cast<std::size_t>(sorted.at(i)));
            if (file.identity == canonicalMediaKey(asset.filePath)) {
                continue;
            }
            if (failedProbes.contains(file.identity)) {
                ++failed;
                continue;
            }
            if (!probeCache.contains(file.identity)) {
                if (result.probedFiles >= options.maxProbes) {
                    ++result.skippedBudget;
                    continue;
                }
                ++result.probedFiles;
                const auto inspected = probeMedia(file.path);
                if (!inspected) {
                    failedProbes.insert(file.identity);
                    ++failed;
                    continue;
                }
                probeCache.insert(file.identity, *inspected);
            }
            const MediaInfo& info = probeCache[file.identity];
            Candidate candidate;
            candidate.path = file.path;
            candidate.filename = QFileInfo(file.path).fileName();
            candidate.parentFolder = file.parent;
            candidate.modified = file.modified;
            candidate.bytes = file.bytes;
            candidate.probed = info;
            candidate.score = scoreCandidate(asset, file.path, file.bytes,
                                             file.modified, &candidate.reasons);
            candidate.exactFilename = file.name == name;
            candidate.matchingStem = file.stem == stem;
            candidate.matchingSize = asset.info.fileSize > 0 &&
                                     asset.info.fileSize == file.bytes;
            candidate.matchingTimestamp = timestampMatches(asset.info.lastModified,
                                                            file.modified);
            candidate.warnings = independentWarnings(asset, info, file);
            if (info.kind != asset.info.kind) {
                candidate.warnings.prepend(QStringLiteral("Media kind is incompatible."));
                ++wrongKind;
            } else if (options.validateTimeline) {
                candidate.compatible =
                    validateAgainstTimeline(project, asset, file, info, &candidate.warnings);
                if (!candidate.compatible) {
                    ++unsuitable;
                }
            } else {
                candidate.compatible = true;
            }
            entry.candidates.push_back(std::move(candidate));
            ++candidatePathUses[file.identity];
        }
        if (static_cast<int>(sorted.size()) > visible) {
            result.truncated = true;
            entry.message = QStringLiteral("Additional matches were hidden by the candidate limit.");
        }
        std::sort(entry.candidates.begin(), entry.candidates.end(), candidateLess);
        int good = 0;
        for (const Candidate& candidate : entry.candidates) {
            good += candidate.compatible ? 1 : 0;
        }
        result.compatibleChoices += good;
        if (entry.candidates.empty()) {
            if (failed > 0 || wrongKind > 0) {
                entry.state = MatchState::ProbeFailed;
            } else if (result.truncated) {
                entry.state = MatchState::Truncated;
            } else {
                entry.state = MatchState::NoMatch;
            }
            ++result.noMatch;
        } else if (good == 0) {
            entry.state = MatchState::Unreadable;
            ++result.incompatible;
        } else if (good > 1 || originalNameCounts.value(name) > 1) {
            entry.state = MatchState::Ambiguous;
            ++result.ambiguous;
        } else if (result.truncated) {
            entry.state = MatchState::Review;
        } else {
            entry.state = MatchState::Unique;
            ++result.uniquelyMatched;
        }
        if (entry.message.isEmpty()) {
            entry.message = stateMessage(entry.state);
        }
        if (unsuitable > 0) {
            entry.message += QStringLiteral(" %1 failed timeline compatibility checks.")
                                 .arg(unsuitable);
        }
        result.entries.push_back(std::move(entry));
        ++result.examinedAssets;
    }

    // A candidate shared between missing assets must be labelled for review.
    // This information is advisory: the apply-time validator rejects duplicate
    // project identities and re-probes every selected path.
    for (Entry& entry : result.entries) {
        for (Candidate& candidate : entry.candidates) {
            if (candidatePathUses.value(canonicalMediaKey(candidate.path)) <= 1) {
                continue;
            }
            candidate.sharedWithAnotherAsset = true;
            candidate.warnings.append(
                QStringLiteral("Another missing source also proposes this file."));
            if (entry.state == MatchState::Unique) {
                --result.uniquelyMatched;
                ++result.ambiguous;
                entry.state = MatchState::Ambiguous;
                entry.message = stateMessage(entry.state);
            }
        }
    }
    if (result.skippedBudget > 0) {
        result.truncated = true;
        result.warnings.append(QStringLiteral(
            "Probe, candidate or asset budget reached; try a smaller folder."));
    }
    return result;
}

QString stateName(MatchState state)
{
    switch (state) {
    case MatchState::NoMatch:
        return QStringLiteral("no-match");
    case MatchState::Review:
        return QStringLiteral("review");
    case MatchState::Unique:
        return QStringLiteral("unique");
    case MatchState::Ambiguous:
        return QStringLiteral("ambiguous");
    case MatchState::ProbeFailed:
        return QStringLiteral("probe-failed");
    case MatchState::Unreadable:
        return QStringLiteral("incompatible");
    case MatchState::Truncated:
        return QStringLiteral("truncated");
    }
    return QStringLiteral("unknown");
}

QJsonObject summary(const Report& report)
{
    return {
        {QStringLiteral("projectId"), report.projectId},
        {QStringLiteral("projectName"), safeName(report.projectName)},
        {QStringLiteral("missingAssets"), report.missingAssets},
        {QStringLiteral("examinedAssets"), report.examinedAssets},
        {QStringLiteral("scannedFiles"), report.scannedFiles},
        {QStringLiteral("scannedEntries"), report.scannedEntries},
        {QStringLiteral("probedFiles"), report.probedFiles},
        {QStringLiteral("compatibleChoices"), report.compatibleChoices},
        {QStringLiteral("noMatch"), report.noMatch},
        {QStringLiteral("ambiguous"), report.ambiguous},
        {QStringLiteral("uniquelyMatched"), report.uniquelyMatched},
        {QStringLiteral("incompatible"), report.incompatible},
        {QStringLiteral("skippedUnused"), report.skippedUnused},
        {QStringLiteral("skippedBudget"), report.skippedBudget},
        {QStringLiteral("truncated"), report.truncated},
    };
}

QJsonObject toJson(const Report& report, bool includePaths)
{
    QJsonObject root{
        {QStringLiteral("format"), QStringLiteral("frametrellis-relink-review")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("summary"), summary(report)},
    };
    if (includePaths) {
        root.insert(QStringLiteral("searchRoot"), clippedPath(report.searchRoot));
    }
    QJsonArray warnings;
    for (const QString& warning : report.warnings) {
        warnings.append(safeName(warning));
    }
    root.insert(QStringLiteral("warnings"), warnings);
    QJsonArray rows;
    for (const Entry& entry : report.entries) {
        rows.append(entryToJson(entry, includePaths));
    }
    root.insert(QStringLiteral("entries"), rows);
    return root;
}

std::optional<Candidate> findCandidate(const Report& report, const Id& assetId,
                                       const QString& path)
{
    const QString wanted = canonicalMediaKey(path);
    for (const Entry& entry : report.entries) {
        if (entry.assetId != assetId) {
            continue;
        }
        for (const Candidate& candidate : entry.candidates) {
            if (canonicalMediaKey(candidate.path) == wanted) {
                return candidate;
            }
        }
        break;
    }
    return std::nullopt;
}

Result<MediaAsset> validateChoice(const Project& current, const Report& report,
                                  const Id& assetId, const QString& path)
{
    if (current.id() != report.projectId) {
        return makeError(ErrorCode::Conflict,
                         QStringLiteral("Project changed while reviewing missing sources."));
    }
    const MediaAsset* original = current.asset(assetId);
    if (!original || !isCurrentlyOffline(*original)) {
        return makeError(ErrorCode::Conflict,
                         QStringLiteral("That media is no longer offline."));
    }
    const Entry* entry = nullptr;
    for (const Entry& item : report.entries) {
        if (item.assetId == assetId) {
            entry = &item;
            break;
        }
    }
    if (!entry || original->filePath != entry->missingPath ||
        original->info != entry->expected) {
        return makeError(ErrorCode::Conflict,
                         QStringLiteral("Media metadata changed; scan again before relinking."));
    }
    const auto candidate = findCandidate(report, assetId, path);
    if (!candidate || !candidate->compatible) {
        return makeError(ErrorCode::InvalidArgument,
                         QStringLiteral("Choose a compatible candidate from the review."));
    }
    const QFileInfo info(candidate->path);
    if (!info.isFile() || info.isSymLink() || !info.isReadable() ||
        info.size() != candidate->bytes ||
        !timestampMatches(info.lastModified(), candidate->modified)) {
        return makeError(ErrorCode::Conflict,
                         QStringLiteral("Replacement file changed; scan the folder again."));
    }
    const auto refreshed = probeMedia(candidate->path);
    if (!refreshed) {
        return refreshed.error();
    }
    if (refreshed->kind != original->info.kind ||
        refreshed->fileSize != candidate->probed.fileSize) {
        return makeError(ErrorCode::Conflict,
                         QStringLiteral("Replacement media properties changed after review."));
    }
    MediaAsset updated = *original;
    updated.filePath = info.absoluteFilePath();
    updated.info = *refreshed;
    updated.status = MediaStatus::Online;
    Project trial = current;
    if (!trial.replaceAsset(updated) || !trial.validate()) {
        return makeError(ErrorCode::Conflict,
                         QStringLiteral("Selected replacement would invalidate the timeline."));
    }
    return updated;
}

QString describe(const Report& report, int maxEntries)
{
    QStringList lines;
    lines << QStringLiteral("FrameTrellis media relink review");
    lines << QStringLiteral("Project: %1").arg(safeName(report.projectName));
    lines << QStringLiteral("Missing: %1; examined: %2; files scanned: %3; probed: %4")
                 .arg(report.missingAssets)
                 .arg(report.examinedAssets)
                 .arg(report.scannedFiles)
                 .arg(report.probedFiles);
    lines << QStringLiteral("Compatible choices: %1; unique: %2; ambiguous: %3")
                 .arg(report.compatibleChoices)
                 .arg(report.uniquelyMatched)
                 .arg(report.ambiguous);
    if (report.truncated) {
        lines << QStringLiteral("WARNING: discovery was truncated. Do not infer uniqueness.");
    }
    lines << QString();
    const int count = std::min(maxCount(maxEntries, kMaxReviewAssets),
                               static_cast<int>(report.entries.size()));
    for (int i = 0; i < count; ++i) {
        const Entry& entry = report.entries.at(static_cast<std::size_t>(i));
        lines << QStringLiteral("%1. %2 [%3; %4 clip uses]")
                     .arg(i + 1)
                     .arg(safeName(entry.label), stateName(entry.state))
                     .arg(entry.clipUses);
        for (const Candidate& candidate : entry.candidates) {
            const QString compatibility =
                candidate.compatible ? QStringLiteral("compatible") : QStringLiteral("incompatible");
            lines << QStringLiteral("    %1 [%2; score %3; %4 bytes]")
                         .arg(safeName(candidate.filename), compatibility)
                         .arg(candidate.score)
                         .arg(candidate.bytes);
            for (const QString& warning : candidate.warnings) {
                lines << QStringLiteral("      - %1").arg(safeName(warning));
            }
        }
        if (entry.candidates.empty()) {
            lines << QStringLiteral("    %1").arg(safeName(entry.message));
        }
    }
    if (count < static_cast<int>(report.entries.size())) {
        lines << QStringLiteral("Additional rows omitted from the text summary.");
    }
    return lines.join(QLatin1Char('\n'));
}

} // namespace ft::media::relink_review
