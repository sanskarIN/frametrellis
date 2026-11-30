// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#pragma once

#include "project/bundle_verification_progress.h"
#include "project/project.h"

#include <QStringList>

#include <functional>
#include <vector>

namespace ft::project_bundle {

struct Options
{
    bool usedOnly = false;
    // Re-read staged project and media checksums before the destination is published.
    bool verifyAfterCopy = true;
};

struct File
{
    Id assetId;
    QString sourcePath;
    QString relativePath;
    qint64 bytes = 0;
    QDateTime modified;
};

struct Plan
{
    std::vector<File> files;
    int excludedAssets = 0;
    qint64 bytes = 0;
};

enum class Phase { Planning, Copying, Finalizing, Verifying };

struct Progress
{
    Phase phase = Phase::Planning;
    int filesCompleted = 0;
    int totalFiles = 0;
    qint64 bytesCopied = 0;
    qint64 totalBytes = 0;
    int filesVerified = 0;
    int totalVerificationFiles = 0;
    qint64 bytesVerified = 0;
    qint64 totalVerificationBytes = 0;
};

using Cancel = std::function<bool()>;
using Notify = std::function<void(const Progress&)>;

struct Bundle
{
    QString directory;
    QString projectFile;
    Id projectId;
    int files = 0;
    qint64 bytes = 0;
};

/// Inspect source availability and known import fingerprints. No files are written.
[[nodiscard]] Result<Plan> plan(const Project& project, Options options = {},
                                const Cancel& cancelled = {});

/// Create an independent editable project and copy original media into a fresh folder.
/// Work is staged beside the destination and published only after all files and the
/// project/manifest have been written. The destination must not exist. No original
/// media or project files are modified. Call from a worker for large copies.
[[nodiscard]] Result<Bundle> create(const Project& project, const QString& destination,
                                    Options options = {}, const Cancel& cancelled = {},
                                    const Notify& notify = {});

/// Verify the manifest and every copied file's SHA-256, without opening media decoders.
/// A changed project document is reported separately from missing/changed media.
struct Verification
{
    int files = 0;
    qint64 bytes = 0;
    bool projectMatches = false;
    QStringList problems;
};

using VerifyNotify = std::function<void(const VerificationProgress&)>;

[[nodiscard]] Result<Verification> verify(const QString& directory, const Cancel& cancelled = {},
                                          const VerifyNotify& notify = {});

} // namespace ft::project_bundle
