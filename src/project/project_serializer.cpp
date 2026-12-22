// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#include "project/project_serializer.h"

#include "core/logging.h"
#include "core/version.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>

#include <cmath>
#include <limits>

namespace ft::project_format {

namespace {

QString rationalToJson(const Rational& r)
{
    return r.isValid() ? r.toString() : QString();
}

QJsonObject mediaInfoToJson(const MediaInfo& info)
{
    QJsonObject o;
    o[QLatin1String("kind")] = mediaKindToString(info.kind);
    o[QLatin1String("durationUs")] = static_cast<double>(info.durationUs);
    o[QLatin1String("hasVideo")] = info.hasVideo;
    o[QLatin1String("hasAudio")] = info.hasAudio;
    o[QLatin1String("width")] = info.width;
    o[QLatin1String("height")] = info.height;
    o[QLatin1String("frameRate")] = rationalToJson(info.frameRate);
    o[QLatin1String("audioChannels")] = info.audioChannels;
    o[QLatin1String("audioSampleRate")] = info.audioSampleRate;
    o[QLatin1String("container")] = info.container;
    o[QLatin1String("videoCodec")] = info.videoCodec;
    o[QLatin1String("audioCodec")] = info.audioCodec;
    o[QLatin1String("fileSize")] = static_cast<double>(info.fileSize);
    if (info.lastModified.isValid()) {
        o[QLatin1String("lastModified")] = info.lastModified.toUTC().toString(Qt::ISODateWithMs);
    }
    return o;
}

QJsonObject clipToJson(const Clip& c)
{
    QJsonObject o;
    o[QLatin1String("id")] = c.id;
    o[QLatin1String("media")] = c.assetId;
    o[QLatin1String("start")] = static_cast<double>(c.start);
    o[QLatin1String("in")] = static_cast<double>(c.sourceIn);
    o[QLatin1String("duration")] = static_cast<double>(c.duration);
    const ClipProperties& p = c.properties;
    o[QLatin1String("gain")] = p.gain;
    if (p.balance != 0.0) {
        o[QLatin1String("balance")] = p.balance;
    }
    o[QLatin1String("muted")] = p.muted;
    o[QLatin1String("fadeIn")] = static_cast<double>(p.fadeIn);
    o[QLatin1String("fadeOut")] = static_cast<double>(p.fadeOut);
    o[QLatin1String("brightness")] = p.video.brightness;
    o[QLatin1String("contrast")] = p.video.contrast;
    o[QLatin1String("saturation")] = p.video.saturation;
    o[QLatin1String("opacity")] = p.video.opacity;
    if (!c.audioKeyframes.empty()) {
        QJsonArray points;
        for (const AudioKeyframe& point : c.audioKeyframes) {
            points.append(
                QJsonObject{{QStringLiteral("sourceFrame"), static_cast<double>(point.sourceFrame)},
                            {QStringLiteral("decibels"), point.decibels}});
        }
        o[QLatin1String("audioKeyframes")] = points;
    }
    if (!c.opacityKeyframes.empty()) {
        QJsonArray points;
        for (const OpacityKeyframe& point : c.opacityKeyframes) {
            points.append(
                QJsonObject{{QStringLiteral("sourceFrame"), static_cast<double>(point.sourceFrame)},
                            {QStringLiteral("opacity"), point.opacity}});
        }
        o[QLatin1String("opacityKeyframes")] = points;
    }
    if (!c.transformKeyframes.empty()) {
        QJsonArray points;
        for (const TransformKeyframe& point : c.transformKeyframes) {
            points.append(
                QJsonObject{{QStringLiteral("sourceFrame"), static_cast<double>(point.sourceFrame)},
                            {QStringLiteral("x"), point.value.x},
                            {QStringLiteral("y"), point.value.y},
                            {QStringLiteral("scale"), point.value.scale},
                            {QStringLiteral("rotation"), point.value.rotation}});
        }
        o[QLatin1String("transformKeyframes")] = points;
    }
    return o;
}

/// Strict field reader that records the JSON path of the first problem encountered.
class Reader
{
public:
    explicit Reader(QString path)
        : m_path(std::move(path))
    {}

    [[nodiscard]] bool failed() const { return m_error.has_value(); }
    [[nodiscard]] Error error() const { return m_error.value_or(Error{}); }

    void fail(const QString& field, const QString& problem)
    {
        if (!m_error) {
            m_error = makeError(ErrorCode::InvalidDocument,
                                QStringLiteral("The project file is damaged or invalid."),
                                QStringLiteral("%1.%2: %3").arg(m_path, field, problem));
        }
    }

    void adopt(const Reader& child)
    {
        if (!m_error && child.m_error) {
            m_error = child.m_error;
        }
    }

    QString string(const QJsonObject& o, const char* key, bool required, int maxLength = 4096)
    {
        const QJsonValue v = o.value(QLatin1String(key));
        if (v.isUndefined() || v.isNull()) {
            if (required) {
                fail(QLatin1String(key), QStringLiteral("missing"));
            }
            return {};
        }
        if (!v.isString()) {
            fail(QLatin1String(key), QStringLiteral("expected a string"));
            return {};
        }
        QString s = v.toString();
        if (s.size() > maxLength) {
            fail(QLatin1String(key), QStringLiteral("too long"));
            return {};
        }
        return s;
    }

    std::int64_t integer(const QJsonObject& o, const char* key, std::int64_t min, std::int64_t max,
                         std::optional<std::int64_t> fallback = std::nullopt)
    {
        const QJsonValue v = o.value(QLatin1String(key));
        if (v.isUndefined()) {
            if (!fallback) {
                fail(QLatin1String(key), QStringLiteral("missing"));
                return min;
            }
            return *fallback;
        }
        const double d = v.toDouble(std::numeric_limits<double>::quiet_NaN());
        if (!v.isDouble() || !std::isfinite(d) || std::trunc(d) != d ||
            d < static_cast<double>(min) || d > static_cast<double>(max)) {
            fail(QLatin1String(key),
                 QStringLiteral("expected an integer between %1 and %2").arg(min).arg(max));
            return min;
        }
        return static_cast<std::int64_t>(d);
    }

    double number(const QJsonObject& o, const char* key, double min, double max, double fallback)
    {
        const QJsonValue v = o.value(QLatin1String(key));
        if (v.isUndefined()) {
            return fallback;
        }
        const double d = v.toDouble(std::numeric_limits<double>::quiet_NaN());
        if (!v.isDouble() || !std::isfinite(d) || d < min || d > max) {
            fail(QLatin1String(key),
                 QStringLiteral("expected a number between %1 and %2").arg(min).arg(max));
            return fallback;
        }
        return d;
    }

    bool boolean(const QJsonObject& o, const char* key, bool fallback)
    {
        const QJsonValue v = o.value(QLatin1String(key));
        if (v.isUndefined()) {
            return fallback;
        }
        if (!v.isBool()) {
            fail(QLatin1String(key), QStringLiteral("expected true or false"));
            return fallback;
        }
        return v.toBool();
    }

    QJsonObject object(const QJsonObject& o, const char* key)
    {
        const QJsonValue v = o.value(QLatin1String(key));
        if (!v.isObject()) {
            fail(QLatin1String(key), QStringLiteral("expected an object"));
            return {};
        }
        return v.toObject();
    }

    QJsonArray array(const QJsonObject& o, const char* key, qsizetype maxItems)
    {
        const QJsonValue v = o.value(QLatin1String(key));
        if (v.isUndefined()) {
            return {};
        }
        if (!v.isArray()) {
            fail(QLatin1String(key), QStringLiteral("expected an array"));
            return {};
        }
        QJsonArray a = v.toArray();
        if (a.size() > maxItems) {
            fail(QLatin1String(key), QStringLiteral("too many entries"));
            return {};
        }
        return a;
    }

    Id id(const QJsonObject& o, const char* key)
    {
        const QString value = string(o, key, true, 64);
        if (!failed() && !isValidId(value)) {
            fail(QLatin1String(key), QStringLiteral("invalid identifier"));
        }
        return value;
    }

    [[nodiscard]] const QString& path() const { return m_path; }

private:
    QString m_path;
    std::optional<Error> m_error;
};

MediaInfo readMediaInfo(Reader& r, const QJsonObject& o)
{
    MediaInfo info;
    const auto kind = mediaKindFromString(r.string(o, "kind", true, 16));
    if (!kind && !r.failed()) {
        r.fail(QStringLiteral("kind"), QStringLiteral("unknown media kind"));
    }
    info.kind = kind.value_or(MediaKind::Video);
    info.durationUs = r.integer(o, "durationUs", 0, std::int64_t{1} << 52, 0);
    info.hasVideo = r.boolean(o, "hasVideo", info.kind != MediaKind::Audio);
    info.hasAudio = r.boolean(o, "hasAudio", info.kind == MediaKind::Audio);
    info.width = static_cast<int>(r.integer(o, "width", 0, 65536, 0));
    info.height = static_cast<int>(r.integer(o, "height", 0, 65536, 0));
    const QString rate = r.string(o, "frameRate", false, 32);
    if (!rate.isEmpty()) {
        const auto parsed = Rational::fromString(rate);
        if (!parsed || !parsed->isPositive()) {
            r.fail(QStringLiteral("frameRate"), QStringLiteral("invalid rational"));
        } else {
            info.frameRate = *parsed;
        }
    }
    info.audioChannels = static_cast<int>(r.integer(o, "audioChannels", 0, 64, 0));
    info.audioSampleRate = static_cast<int>(r.integer(o, "audioSampleRate", 0, 768000, 0));
    info.container = r.string(o, "container", false, 256);
    info.videoCodec = r.string(o, "videoCodec", false, 128);
    info.audioCodec = r.string(o, "audioCodec", false, 128);
    info.fileSize = r.integer(o, "fileSize", 0, std::int64_t{1} << 52, 0);
    const QString modified = r.string(o, "lastModified", false, 64);
    if (!modified.isEmpty()) {
        info.lastModified = QDateTime::fromString(modified, Qt::ISODate);
    }
    if (info.kind == MediaKind::Audio && info.hasVideo) {
        r.fail(QStringLiteral("hasVideo"), QStringLiteral("audio media cannot have video"));
    }
    return info;
}

QString resolveMediaPath(const QString& storedPath, const QString& relativePath,
                         const QString& projectDir, bool preferRelative)
{
    QString absolute = QDir::cleanPath(QDir::fromNativeSeparators(storedPath));
    // Relative primary paths describe portable projects. Resolve them against
    // the document folder, never the process's current working directory.
    if (preferRelative && QDir::isRelativePath(absolute) && !projectDir.isEmpty()) {
        return QDir::cleanPath(QDir(projectDir).absoluteFilePath(absolute));
    }
    if (QFileInfo::exists(absolute) || relativePath.isEmpty() || projectDir.isEmpty()) {
        return absolute;
    }
    QString candidate = QDir::cleanPath(QDir(projectDir).absoluteFilePath(relativePath));
    if (QFileInfo::exists(candidate)) {
        qCInfo(lcProject) << "Resolved moved media" << absolute << "to" << candidate;
        return candidate;
    }
    return absolute;
}

} // namespace

QJsonObject toJson(const Project& project, const QString& projectDir)
{
    QJsonObject settings;
    const ProjectSettings& s = project.settings();
    settings[QLatin1String("width")] = s.width;
    settings[QLatin1String("height")] = s.height;
    settings[QLatin1String("frameRate")] = s.frameRate.rational().toString();
    settings[QLatin1String("sampleRate")] = s.sampleRate;
    settings[QLatin1String("audioChannels")] = s.audioChannels;

    const QDir dir(projectDir);
    QJsonArray media;
    for (const MediaAsset& a : project.media()) {
        QJsonObject o;
        o[QLatin1String("id")] = a.id;
        o[QLatin1String("name")] = a.name;
        o[QLatin1String("path")] = QDir::fromNativeSeparators(a.filePath);
        if (!projectDir.isEmpty()) {
            const QString relative = dir.relativeFilePath(a.filePath);
            // A valid absolute media path and project directory can generate a
            // relative path longer than the format reader's 4096-char limit,
            // particularly when both paths are deeply nested and unrelated.
            // Omit the optional relocation hint instead of writing a document
            // that cannot be reopened. The original absolute path is retained.
            if (relative.size() <= kMaxMediaPathLength) {
                o[QLatin1String("relativePath")] = relative;
                if (project.relativeMediaPaths() && QDir::isRelativePath(relative) &&
                    relative != QLatin1String(".") && relative != QLatin1String("..") &&
                    !relative.startsWith(QLatin1String("../"))) {
                    o[QLatin1String("path")] = relative;
                }
            }
        }
        o[QLatin1String("info")] = mediaInfoToJson(a.info);
        media.append(o);
    }

    QJsonArray tracks;
    for (const Track& t : project.timeline().tracks()) {
        QJsonObject o;
        o[QLatin1String("id")] = t.id;
        o[QLatin1String("kind")] = trackKindToString(t.kind);
        o[QLatin1String("name")] = t.name;
        o[QLatin1String("muted")] = t.muted;
        o[QLatin1String("hidden")] = t.hidden;
        o[QLatin1String("locked")] = t.locked;
        QJsonArray clips;
        for (const Clip& c : t.clips) {
            clips.append(clipToJson(c));
        }
        o[QLatin1String("clips")] = clips;
        if (!t.transitions.empty()) {
            QJsonArray transitions;
            for (const Transition& tr : t.transitions) {
                QJsonObject to;
                to[QLatin1String("id")] = tr.id;
                to[QLatin1String("from")] = tr.fromClip;
                to[QLatin1String("to")] = tr.toClip;
                to[QLatin1String("duration")] = static_cast<double>(tr.duration);
                transitions.append(to);
            }
            o[QLatin1String("transitions")] = transitions;
        }
        tracks.append(o);
    }

    QJsonObject body;
    body[QLatin1String("id")] = project.id();
    body[QLatin1String("name")] = project.name();
    body[QLatin1String("created")] = project.created().toUTC().toString(Qt::ISODate);
    if (project.relativeMediaPaths()) {
        body[QLatin1String("relativeMediaPaths")] = true;
    }
    body[QLatin1String("settings")] = settings;
    body[QLatin1String("media")] = media;
    body[QLatin1String("tracks")] = tracks;
    QJsonArray markers;
    for (const TimelineMarker& marker : project.markers()) {
        QJsonObject o;
        o[QLatin1String("id")] = marker.id;
        o[QLatin1String("frame")] = static_cast<double>(marker.frame);
        o[QLatin1String("label")] = marker.label;
        markers.append(o);
    }
    if (!markers.isEmpty()) {
        body[QLatin1String("markers")] = markers;
    }

    if (project.subtitles() != SubtitleTrack{}) {
        const SubtitleTrack& track = project.subtitles();
        QJsonArray cues;
        for (const SubtitleCue& cue : track.cues) {
            cues.append(QJsonObject{{QStringLiteral("id"), cue.id},
                                    {QStringLiteral("startMs"), static_cast<double>(cue.startMs)},
                                    {QStringLiteral("endMs"), static_cast<double>(cue.endMs)},
                                    {QStringLiteral("text"), cue.text}});
        }
        body[QStringLiteral("subtitles")] =
            QJsonObject{{QStringLiteral("burnIn"), track.burnIn},
                        {QStringLiteral("fontPercent"), track.fontPercent},
                        {QStringLiteral("background"), track.background},
                        {QStringLiteral("cues"), cues}};
    }

    QJsonObject root;
    root[QLatin1String("format")] = QLatin1String(kFormatName);
    // Choose the oldest development format that can preserve every envelope. Older readers
    // must reject unsupported automation instead of silently discarding it.
    bool hasAudioKeyframes = false;
    bool hasOpacityKeyframes = false;
    bool hasTransformKeyframes = false;
    bool hasStereoBalance = false;
    for (const Track& track : project.timeline().tracks()) {
        for (const Clip& clip : track.clips) {
            hasAudioKeyframes = hasAudioKeyframes || !clip.audioKeyframes.empty();
            hasOpacityKeyframes = hasOpacityKeyframes || !clip.opacityKeyframes.empty();
            hasTransformKeyframes = hasTransformKeyframes || !clip.transformKeyframes.empty();
            hasStereoBalance = hasStereoBalance || clip.properties.balance != 0.0;
        }
    }
    const int legacyVersion =
        project.subtitles() != SubtitleTrack{}
            ? 6
            : (hasTransformKeyframes ? 5 : (hasOpacityKeyframes ? 4 : (hasAudioKeyframes ? 3 : 2)));
    const int automationVersion = hasStereoBalance ? 7 : legacyVersion;
    root[QLatin1String("version")] = project.relativeMediaPaths() ? 8 : automationVersion;
    root[QLatin1String("generator")] = QStringLiteral("%1 %2").arg(
        QLatin1String(version::applicationName), QLatin1String(version::string));
    root[QLatin1String("project")] = body;
    return root;
}

Result<Project> fromJson(const QJsonObject& document, const QString& projectDir)
{
    Reader root(QStringLiteral("$"));
    if (root.string(document, "format", true, 128) != QLatin1String(kFormatName)) {
        return makeError(ErrorCode::InvalidDocument,
                         QStringLiteral("This file is not a FrameTrellis project."));
    }
    const std::int64_t versionNumber = root.integer(document, "version", 1, 1'000'000);
    if (root.failed()) {
        return root.error();
    }
    if (versionNumber > kCurrentVersion) {
        return makeError(ErrorCode::UnsupportedVersion,
                         QStringLiteral("This project was saved by a newer version of FrameTrellis "
                                        "(format %1). Please update FrameTrellis to open it.")
                             .arg(versionNumber));
    }
    // Future format versions add migration steps here, upgrading the JSON in place.

    const QJsonObject body = root.object(document, "project");
    if (root.failed()) {
        return root.error();
    }

    Reader r(QStringLiteral("$.project"));
    Project project;
    project.setId(r.id(body, "id"));
    const QString name = r.string(body, "name", false, 256).trimmed();
    project.setName(name.isEmpty() ? QStringLiteral("Untitled") : name);
    if (versionNumber < 8 && body.contains(QLatin1String("relativeMediaPaths"))) {
        r.fail(QStringLiteral("relativeMediaPaths"),
               QStringLiteral("portable media requires project format 8"));
    }
    project.setRelativeMediaPaths(r.boolean(body, "relativeMediaPaths", false));
    const QString created = r.string(body, "created", false, 64);
    if (!created.isEmpty()) {
        project.setCreated(QDateTime::fromString(created, Qt::ISODate));
    }

    {
        const QJsonObject so = r.object(body, "settings");
        Reader sr(QStringLiteral("$.project.settings"));
        ProjectSettings settings;
        settings.width = static_cast<int>(sr.integer(so, "width", 1, 65536));
        settings.height = static_cast<int>(sr.integer(so, "height", 1, 65536));
        const auto rate = Rational::fromString(sr.string(so, "frameRate", true, 32));
        const auto frameRate = rate ? FrameRate::fromRational(*rate) : std::nullopt;
        if (!frameRate && !sr.failed()) {
            sr.fail(QStringLiteral("frameRate"), QStringLiteral("invalid frame rate"));
        }
        if (frameRate) {
            settings.frameRate = *frameRate;
        }
        settings.sampleRate = static_cast<int>(sr.integer(so, "sampleRate", 1, 768000, 48000));
        settings.audioChannels = static_cast<int>(sr.integer(so, "audioChannels", 1, 64, 2));
        r.adopt(sr);
        if (!r.failed()) {
            if (const Status valid = settings.validate(); !valid) {
                r.fail(QStringLiteral("settings"), valid.error().message);
            } else {
                (void)project.setSettings(settings);
            }
        }
    }

    const QJsonArray media = r.array(body, "media", kMaxMediaAssets);
    for (qsizetype i = 0; i < media.size() && !r.failed(); ++i) {
        Reader mr(QStringLiteral("$.project.media[%1]").arg(i));
        if (!media.at(i).isObject()) {
            mr.fail(QStringLiteral("entry"), QStringLiteral("expected an object"));
            r.adopt(mr);
            break;
        }
        const QJsonObject o = media.at(i).toObject();
        MediaAsset asset;
        asset.id = mr.id(o, "id");
        const QString path = mr.string(o, "path", true, kMaxMediaPathLength);
        const QString relative = mr.string(o, "relativePath", false, kMaxMediaPathLength);
        if (project.relativeMediaPaths() && QDir::isRelativePath(path)) {
            const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(path));
            if (projectDir.isEmpty() || clean == QLatin1String(".") ||
                clean == QLatin1String("..") || clean.startsWith(QLatin1String("../"))) {
                mr.fail(QStringLiteral("path"),
                        QStringLiteral("portable media needs a contained project-relative path"));
            }
        }
        asset.name = mr.string(o, "name", false, kMaxMediaNameLength);
        Reader ir(mr.path() + QStringLiteral(".info"));
        asset.info = readMediaInfo(ir, mr.object(o, "info"));
        mr.adopt(ir);
        if (!mr.failed()) {
            asset.filePath =
                resolveMediaPath(path, relative, projectDir, project.relativeMediaPaths());
            if (asset.name.isEmpty()) {
                asset.name = QFileInfo(asset.filePath).fileName();
            }
            if (const Status added = project.addAsset(asset); !added) {
                mr.fail(QStringLiteral("id"), added.error().message);
            }
        }
        r.adopt(mr);
    }

    std::vector<Track> tracks;
    const QJsonArray trackArray = r.array(body, "tracks", kMaxTracks);
    for (qsizetype i = 0; i < trackArray.size() && !r.failed(); ++i) {
        Reader tr(QStringLiteral("$.project.tracks[%1]").arg(i));
        const QJsonObject o = trackArray.at(i).toObject();
        Track track;
        track.id = tr.id(o, "id");
        const auto kind = trackKindFromString(tr.string(o, "kind", true, 16));
        if (!kind && !tr.failed()) {
            tr.fail(QStringLiteral("kind"), QStringLiteral("unknown track kind"));
        }
        track.kind = kind.value_or(TrackKind::Video);
        track.name = tr.string(o, "name", false, 64);
        if (track.name.isEmpty()) {
            track.name = QStringLiteral("Track %1").arg(i + 1);
        }
        track.muted = tr.boolean(o, "muted", false);
        track.hidden = tr.boolean(o, "hidden", false);
        track.locked = tr.boolean(o, "locked", false);
        const QJsonArray clips = tr.array(o, "clips", 100'000);
        for (qsizetype c = 0; c < clips.size() && !tr.failed(); ++c) {
            Reader cr(tr.path() + QStringLiteral(".clips[%1]").arg(c));
            const QJsonObject co = clips.at(c).toObject();
            Clip clip;
            clip.id = cr.id(co, "id");
            clip.assetId = cr.id(co, "media");
            clip.start = cr.integer(co, "start", 0, kMaxTimelineFrames);
            clip.sourceIn = cr.integer(co, "in", 0, kMaxTimelineFrames);
            clip.duration = cr.integer(co, "duration", 1, kMaxTimelineFrames);
            ClipProperties& p = clip.properties;
            p.gain = cr.number(co, "gain", 0.0, kMaxClipGain, 1.0);
            if (co.contains(QLatin1String("balance")) && versionNumber < 7) {
                cr.fail(QStringLiteral("balance"),
                        QStringLiteral("stereo balance requires project format v7"));
            }
            p.balance = cr.number(co, "balance", -1.0, 1.0, 0.0);
            p.muted = cr.boolean(co, "muted", false);
            p.fadeIn = cr.integer(co, "fadeIn", 0, kMaxTimelineFrames, 0);
            p.fadeOut = cr.integer(co, "fadeOut", 0, kMaxTimelineFrames, 0);
            p.video.brightness = cr.number(co, "brightness", -1.0, 1.0, 0.0);
            p.video.contrast = cr.number(co, "contrast", 0.0, 2.0, 1.0);
            p.video.saturation = cr.number(co, "saturation", 0.0, 3.0, 1.0);
            p.video.opacity = cr.number(co, "opacity", 0.0, 1.0, 1.0);
            const QJsonArray points = cr.array(co, "audioKeyframes", kMaxAudioKeyframes);
            if (!points.isEmpty() && versionNumber < 3) {
                cr.fail(QStringLiteral("audioKeyframes"),
                        QStringLiteral("volume automation requires project format v3"));
            }
            for (qsizetype k = 0; k < points.size() && !cr.failed(); ++k) {
                Reader kr(cr.path() + QStringLiteral(".audioKeyframes[%1]").arg(k));
                if (!points.at(k).isObject()) {
                    kr.fail(QStringLiteral("keyframe"), QStringLiteral("expected an object"));
                }
                const QJsonObject point = points.at(k).toObject();
                AudioKeyframe key;
                key.sourceFrame = kr.integer(point, "sourceFrame", 0, kMaxTimelineFrames);
                if (!point.contains(QLatin1String("decibels"))) {
                    kr.fail(QStringLiteral("decibels"), QStringLiteral("required number"));
                }
                key.decibels =
                    kr.number(point, "decibels", kMinAudioKeyframeDb, kMaxAudioKeyframeDb, 0.0);
                cr.adopt(kr);
                clip.audioKeyframes.push_back(key);
            }
            const QJsonArray opacityPoints = cr.array(co, "opacityKeyframes", kMaxOpacityKeyframes);
            if (!opacityPoints.isEmpty() && versionNumber < 4) {
                cr.fail(QStringLiteral("opacityKeyframes"),
                        QStringLiteral("opacity automation requires project format v4"));
            }
            for (qsizetype k = 0; k < opacityPoints.size() && !cr.failed(); ++k) {
                Reader kr(cr.path() + QStringLiteral(".opacityKeyframes[%1]").arg(k));
                if (!opacityPoints.at(k).isObject()) {
                    kr.fail(QStringLiteral("keyframe"), QStringLiteral("expected an object"));
                }
                const QJsonObject point = opacityPoints.at(k).toObject();
                OpacityKeyframe key;
                key.sourceFrame = kr.integer(point, "sourceFrame", 0, kMaxTimelineFrames);
                if (!point.contains(QLatin1String("opacity"))) {
                    kr.fail(QStringLiteral("opacity"), QStringLiteral("required number"));
                }
                key.opacity = kr.number(point, "opacity", 0.0, 1.0, 1.0);
                cr.adopt(kr);
                clip.opacityKeyframes.push_back(key);
            }
            const QJsonArray transformPoints =
                cr.array(co, "transformKeyframes", kMaxTransformKeyframes);
            if (!transformPoints.isEmpty() && versionNumber < 5) {
                cr.fail(QStringLiteral("transformKeyframes"),
                        QStringLiteral("transform automation requires project format v5"));
            }
            for (qsizetype k = 0; k < transformPoints.size() && !cr.failed(); ++k) {
                Reader kr(cr.path() + QStringLiteral(".transformKeyframes[%1]").arg(k));
                if (!transformPoints.at(k).isObject()) {
                    kr.fail(QStringLiteral("keyframe"), QStringLiteral("expected an object"));
                }
                const QJsonObject point = transformPoints.at(k).toObject();
                for (const char* field : {"x", "y", "scale", "rotation"}) {
                    if (!point.contains(QLatin1String(field))) {
                        kr.fail(QLatin1String(field), QStringLiteral("required number"));
                    }
                }
                TransformKeyframe key;
                key.sourceFrame = kr.integer(point, "sourceFrame", 0, kMaxTimelineFrames);
                key.value.x = kr.number(point, "x", -4.0, 4.0, 0.0);
                key.value.y = kr.number(point, "y", -4.0, 4.0, 0.0);
                key.value.scale = kr.number(point, "scale", 0.01, 10.0, 1.0);
                key.value.rotation = kr.number(point, "rotation", -3600.0, 3600.0, 0.0);
                cr.adopt(kr);
                clip.transformKeyframes.push_back(key);
            }
            tr.adopt(cr);
            track.clips.push_back(std::move(clip));
        }
        // Optional: absent in files without transitions.
        const QJsonArray transitions = tr.array(o, "transitions", 100'000);
        for (qsizetype x = 0; x < transitions.size() && !tr.failed(); ++x) {
            Reader xr(tr.path() + QStringLiteral(".transitions[%1]").arg(x));
            const QJsonObject xo = transitions.at(x).toObject();
            Transition transition;
            transition.id = xr.id(xo, "id");
            transition.fromClip = xr.id(xo, "from");
            transition.toClip = xr.id(xo, "to");
            transition.duration =
                xr.integer(xo, "duration", kMinTransitionFrames, kMaxTimelineFrames);
            tr.adopt(xr);
            track.transitions.push_back(std::move(transition));
        }
        r.adopt(tr);
        tracks.push_back(std::move(track));
    }
    if (r.failed()) {
        return r.error();
    }
    project.timeline().restoreTracks(std::move(tracks));
    // Optional field: legacy v1 projects have no markers. v2 preserves and validates them.
    const QJsonArray markerArray = r.array(body, "markers", kMaxTimelineMarkers);
    std::vector<TimelineMarker> markers;
    for (qsizetype i = 0; i < markerArray.size() && !r.failed(); ++i) {
        Reader mr(QStringLiteral("$.project.markers[%1]").arg(i));
        if (!markerArray.at(i).isObject()) {
            mr.fail(QStringLiteral("marker"), QStringLiteral("expected an object"));
        }
        const QJsonObject o = markerArray.at(i).toObject();
        TimelineMarker marker;
        marker.id = mr.id(o, "id");
        marker.frame = mr.integer(o, "frame", 0, kMaxTimelineFrames);
        marker.label = mr.string(o, "label", true, kMaxMarkerLabelLength);
        if (marker.label.trimmed().isEmpty() && !mr.failed()) {
            mr.fail(QStringLiteral("label"), QStringLiteral("must not be blank"));
        }
        r.adopt(mr);
        markers.push_back(std::move(marker));
    }
    if (!r.failed()) {
        if (const Status checked = project.setMarkers(std::move(markers)); !checked) {
            r.fail(QStringLiteral("markers"), checked.error().message);
        }
    }
    if (r.failed()) {
        return r.error();
    }

    if (body.contains(QStringLiteral("subtitles"))) {
        Reader sr(QStringLiteral("$.project.subtitles"));
        if (versionNumber < 6) {
            sr.fail(QStringLiteral("version"),
                    QStringLiteral("subtitles require project format v6"));
        }
        const QJsonObject object = sr.object(body, "subtitles");
        for (const char* field : {"burnIn", "fontPercent", "background", "cues"}) {
            if (!object.contains(QLatin1String(field))) {
                sr.fail(QLatin1String(field), QStringLiteral("required field"));
            }
        }
        SubtitleTrack track;
        track.burnIn = sr.boolean(object, "burnIn", true);
        track.fontPercent = static_cast<int>(sr.integer(object, "fontPercent", 2, 10));
        track.background = sr.boolean(object, "background", true);
        const QJsonArray cues = sr.array(object, "cues", kMaxSubtitleCues);
        for (qsizetype i = 0; i < cues.size() && !sr.failed(); ++i) {
            Reader cr(QStringLiteral("$.project.subtitles.cues[%1]").arg(i));
            if (!cues.at(i).isObject()) {
                cr.fail(QStringLiteral("cue"), QStringLiteral("expected an object"));
            }
            const QJsonObject cue = cues.at(i).toObject();
            SubtitleCue value;
            value.id = cr.id(cue, "id");
            value.startMs = cr.integer(cue, "startMs", 0, kMaxSubtitleTimeMs);
            value.endMs = cr.integer(cue, "endMs", 1, kMaxSubtitleTimeMs);
            value.text = cr.string(cue, "text", true, kMaxSubtitleTextLength);
            sr.adopt(cr);
            track.cues.push_back(std::move(value));
        }
        if (!sr.failed()) {
            if (const Status checked = project.setSubtitles(std::move(track)); !checked) {
                sr.fail(QStringLiteral("cues"), checked.error().message);
            }
        }
        r.adopt(sr);
    }
    if (r.failed()) {
        return r.error();
    }

    if (const Status valid = project.validate(); !valid) {
        Error error = valid.error();
        error.code = ErrorCode::InvalidDocument;
        error.detail = error.detail.isEmpty() ? error.message
                                              : error.detail + QStringLiteral(": ") + error.message;
        error.message = QStringLiteral("The project file is damaged or invalid.");
        return error;
    }
    return project;
}

QByteArray toBytes(const Project& project, const QString& projectDir)
{
    return QJsonDocument(toJson(project, projectDir)).toJson(QJsonDocument::Indented);
}

Result<Project> fromBytes(const QByteArray& data, const QString& projectDir)
{
    if (data.size() > kMaxDocumentBytes) {
        return makeError(ErrorCode::InvalidDocument,
                         QStringLiteral("The project file is too large."));
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return makeError(
            ErrorCode::Parse, QStringLiteral("The project file could not be read."),
            QStringLiteral("%1 at offset %2").arg(parseError.errorString()).arg(parseError.offset));
    }
    if (!document.isObject()) {
        return makeError(ErrorCode::InvalidDocument,
                         QStringLiteral("This file is not a FrameTrellis project."));
    }
    return fromJson(document.object(), projectDir);
}

Status saveToFile(const Project& project, const QString& filePath, QByteArray* publishedDigest)
{
    // Refuse to replace an existing project with invalid in-memory state.
    // This guard also covers non-GUI callers that bypass editor command validation.
    if (const Status valid = project.validate(); !valid) {
        return valid;
    }
    const QFileInfo info(filePath);
    // Never overwrite a media source with a project document, even when the chosen
    // target reaches it through a symbolic link or a different spelling of its path.
    const QString targetKey = canonicalMediaKey(info.absoluteFilePath());
    for (const MediaAsset& asset : project.media()) {
        if (canonicalMediaKey(asset.filePath) == targetKey) {
            return makeError(ErrorCode::Conflict,
                             QStringLiteral("The project file would overwrite source media."),
                             asset.filePath);
        }
    }
    // Use the same field limits and rational checks as the reader. In-memory
    // callers can otherwise save probe metadata that cannot be loaded again.
    for (const MediaAsset& asset : project.media()) {
        Reader reader(QStringLiteral("$.project.media[%1].info").arg(asset.id));
        (void)readMediaInfo(reader, mediaInfoToJson(asset.info));
        if (reader.failed()) {
            return reader.error();
        }
    }
    const QString directory = info.absolutePath();
    const QByteArray bytes = toBytes(project, directory);
    if (bytes.size() > kMaxDocumentBytes) {
        return makeError(
            ErrorCode::OutOfRange,
            QStringLiteral("The project is too large to save in the supported format."));
    }
    QSaveFile file(info.absoluteFilePath());
    if (!file.open(QIODevice::WriteOnly)) {
        return makeError(ErrorCode::Io, QStringLiteral("Could not write the project file."),
                         QStringLiteral("%1: %2").arg(filePath, file.errorString()));
    }
    if (file.write(bytes) != bytes.size()) {
        const QString reason = file.errorString();
        file.cancelWriting();
        return makeError(ErrorCode::Io, QStringLiteral("Could not write the project file."),
                         QStringLiteral("%1: %2").arg(filePath, reason));
    }
    if (!file.commit()) {
        return makeError(
            ErrorCode::Io,
            QStringLiteral("Saving failed. The previous version of the file was kept."),
            QStringLiteral("%1: %2").arg(filePath, file.errorString()));
    }
    if (publishedDigest) {
        *publishedDigest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    }
    qCInfo(lcProject) << "Saved project to" << filePath;
    return {};
}

Result<Project> loadFromFile(const QString& filePath)
{
    QFile file(filePath);
    if (!file.exists()) {
        return makeError(ErrorCode::NotFound, QStringLiteral("The project file does not exist."),
                         filePath);
    }
    // Avoid opening directories, pipes or device nodes as project documents.
    if (!QFileInfo(filePath).isFile()) {
        return makeError(ErrorCode::InvalidDocument,
                         QStringLiteral("The project path is not a regular file."), filePath);
    }
    if (file.size() > kMaxDocumentBytes) {
        return makeError(ErrorCode::InvalidDocument,
                         QStringLiteral("The project file is too large."), filePath);
    }
    if (!file.open(QIODevice::ReadOnly)) {
        return makeError(ErrorCode::Io, QStringLiteral("The project file could not be opened."),
                         QStringLiteral("%1: %2").arg(filePath, file.errorString()));
    }
    const QByteArray data = file.read(kMaxDocumentBytes + 1);
    if (file.error() != QFileDevice::NoError) {
        return makeError(ErrorCode::Io, QStringLiteral("The project file could not be read."),
                         file.errorString());
    }
    Result<Project> project = fromBytes(data, QFileInfo(filePath).absolutePath());
    if (!project) {
        qCWarning(lcProject) << "Failed to load" << filePath << project.error().toString();
    }
    return project;
}

} // namespace ft::project_format
