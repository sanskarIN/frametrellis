// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#include "rendering/export_file.h"

#include "core/logging.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <filesystem>
#include <system_error>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <cerrno>
#if defined(Q_OS_LINUX)
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(Q_OS_MACOS)
#include <stdio.h>
#endif
#endif

namespace ft::rendering {

#ifndef Q_OS_WIN
namespace {

int exclusiveRename(const std::filesystem::path& source, const std::filesystem::path& target)
{
#if defined(Q_OS_LINUX) && defined(SYS_renameat2) && defined(RENAME_NOREPLACE)
    return ::syscall(SYS_renameat2, AT_FDCWD, source.c_str(), AT_FDCWD, target.c_str(),
                     RENAME_NOREPLACE) == 0
               ? 0
               : errno;
#elif defined(Q_OS_MACOS) && defined(RENAME_EXCL)
    return ::renamex_np(source.c_str(), target.c_str(), RENAME_EXCL) == 0 ? 0 : errno;
#else
    Q_UNUSED(source);
    Q_UNUSED(target);
    return ENOSYS;
#endif
}

std::error_code publishWithoutReplacement(const std::filesystem::path& source,
                                          const std::filesystem::path& target)
{
    // Prefer an atomic rename: some filesystems support it but cannot create
    // hard links. Never fall back to a replacement rename or a file copy.
    const int renameError = exclusiveRename(source, target);
    if (renameError == 0) {
        return {};
    }
    if (renameError != ENOSYS && renameError != EINVAL && renameError != ENOTSUP) {
        return {renameError, std::generic_category()};
    }

    std::error_code error;
    std::filesystem::create_hard_link(source, target, error);
    if (!error) {
        // The verified bytes are already published. Failure to remove the
        // additional name cannot safely be reported as failure or rolled back.
        std::error_code cleanup;
        std::filesystem::remove(source, cleanup);
        if (cleanup) {
            qCWarning(lcRender) << "Could not remove published export temporary file:"
                                << QString::fromStdString(source.string())
                                << QString::fromStdString(cleanup.message());
        }
    }
    return error;
}

} // namespace
#endif

Status reserveRenderedFile(const QString& partPath)
{
    const QFileInfo info(partPath);
    if (!info.isAbsolute() || info.exists() || info.isSymLink()) {
        return makeError(ErrorCode::Conflict,
                         QStringLiteral("The temporary export file already exists or is invalid."));
    }
    QFile file(partPath);
    // NewOnly performs the existence test and creation atomically. A dangling
    // symlink or a file created after the QFileInfo check cannot be followed.
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        const QFileInfo current(partPath);
        return makeError(
            current.exists() || current.isSymLink() ? ErrorCode::Conflict : ErrorCode::Io,
            QStringLiteral("Could not reserve the temporary export file."), file.errorString());
    }
    file.close();
    return {};
}

Status publishRenderedFile(const QString& partPath, const QString& destinationPath,
                           bool replaceExisting)
{
    const QFileInfo part(partPath);
    const QFileInfo destination(destinationPath);
    if (!part.isAbsolute() || !destination.isAbsolute() || !part.isFile() || part.isSymLink() ||
        part.size() <= 0 ||
        part.absoluteDir().canonicalPath() != destination.absoluteDir().canonicalPath() ||
        part.absoluteFilePath() == destination.absoluteFilePath()) {
        return makeError(ErrorCode::InvalidArgument,
                         QStringLiteral("The verified temporary output is invalid."));
    }
    if (destination.isSymLink() || (destination.exists() && !destination.isFile())) {
        return makeError(ErrorCode::Conflict,
                         QStringLiteral("The export destination is not a regular file."));
    }
    const QString alreadyExists =
        QStringLiteral("The output already exists. Nothing was replaced.");
    if (!replaceExisting && destination.exists()) {
        return makeError(ErrorCode::Conflict, alreadyExists);
    }
#ifdef Q_OS_WIN
    const std::wstring source = QDir::toNativeSeparators(partPath).toStdWString();
    const std::wstring target = QDir::toNativeSeparators(destinationPath).toStdWString();
    const DWORD flags = MOVEFILE_WRITE_THROUGH | (replaceExisting ? MOVEFILE_REPLACE_EXISTING : 0);
    if (!MoveFileExW(source.c_str(), target.c_str(), flags)) {
        const DWORD error = GetLastError();
        if (!replaceExisting && (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS)) {
            return makeError(ErrorCode::Conflict, alreadyExists);
        }
        return makeError(ErrorCode::Io,
                         QStringLiteral("The exported file could not be moved into place."),
                         QStringLiteral("Windows error %1").arg(error));
    }
#else
    const std::filesystem::path source(partPath.toStdString());
    const std::filesystem::path target(destinationPath.toStdString());
    std::error_code error;
    if (replaceExisting) {
        std::filesystem::rename(source, target, error);
    } else {
        // Refuse a destination created between preflight and publication.
        error = publishWithoutReplacement(source, target);
    }
    if (error) {
        if (!replaceExisting && error == std::errc::file_exists) {
            return makeError(ErrorCode::Conflict, alreadyExists);
        }
        return makeError(ErrorCode::Io,
                         QStringLiteral("The exported file could not be moved into place."),
                         QString::fromStdString(error.message()));
    }
#endif
    return {};
}

} // namespace ft::rendering
