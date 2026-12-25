// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#include "media/folder_relink.h"

#include "media/folder_import.h"
#include "media/media_probe.h"

#include <QFileInfo>
#include <QHash>
#include <QStringList>

namespace ft::media {

bool folderRelinkProbeStillMatches(const MediaAsset& candidate)
{
    const QFileInfo file(candidate.filePath);
    const MediaInfo& probe = candidate.info;
    return file.isFile() && !file.isSymLink() && probe.fileSize > 0 &&
           probe.lastModified.isValid() && file.size() == probe.fileSize &&
           file.lastModified() == probe.lastModified;
}

Result<FolderRelinkScan> discoverRelinkCandidates(const QString& directory,
                                                  const std::vector<MediaAsset>& missingAssets)
{
    const auto discovered = discoverImportableFiles(directory);
    if (!discovered) {
        return discovered.error();
    }

    QHash<QString, QStringList> pathsByName;
    for (const QString& path : discovered->files) {
        pathsByName[QFileInfo(path).fileName().toCaseFolded()].append(path);
    }
    QHash<QString, int> neededByName;
    for (const MediaAsset& asset : missingAssets) {
        if (asset.status == MediaStatus::Missing) {
            ++neededByName[QFileInfo(asset.filePath).fileName().toCaseFolded()];
        }
    }

    FolderRelinkScan result;
    result.truncated = discovered->truncated;
    // Incomplete searches cannot prove a filename is unique: a second
    // matching source may lie beyond the 500 candidate / 10,000 file cap.
    // Reject the whole scan rather than silently relinking to a guess.
    if (result.truncated) {
        for (const MediaAsset& asset : missingAssets) {
            if (asset.status == MediaStatus::Missing) {
                ++result.missingSearched;
                ++result.skippedTruncated;
            }
        }
        return result;
    }
    for (const MediaAsset& asset : missingAssets) {
        if (asset.status != MediaStatus::Missing) {
            continue;
        }
        ++result.missingSearched;
        const QString filename = QFileInfo(asset.filePath).fileName().toCaseFolded();
        if (filename.isEmpty() || pathsByName.value(filename).isEmpty()) {
            ++result.unmatched;
            continue;
        }
        const QStringList matches = pathsByName.value(filename);
        if (matches.size() != 1 || neededByName.value(filename) != 1) {
            ++result.ambiguous;
            continue;
        }

        const QString& path = matches.front();
        const QFileInfo before(path);
        const qint64 bytes = before.size();
        const QDateTime modified = before.lastModified();
        if (!before.isFile() || before.isSymLink() || bytes <= 0 || !modified.isValid()) {
            ++result.changedWhileProbing;
            continue;
        }
        const auto info = probeMedia(path);
        if (!info) {
            ++result.probeFailed;
            continue;
        }
        if (info->kind != asset.info.kind) {
            ++result.wrongKind;
            continue;
        }

        MediaAsset updated = asset;
        updated.filePath = path;
        updated.info = *info;
        updated.status = MediaStatus::Online;
        if (info->fileSize != bytes || info->lastModified != modified ||
            !folderRelinkProbeStillMatches(updated)) {
            ++result.changedWhileProbing;
            continue;
        }
        result.candidates.push_back(std::move(updated));
    }
    return result;
}

} // namespace ft::media
