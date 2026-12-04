// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/mlt_runtime.h"
#include "media/relink_review.h"

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTest>

using namespace ft;
using namespace ft::media::relink_review;

namespace {

bool writeWav(const QString& path, int samples = 4800)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        return false;
    }
    const quint32 bytes = static_cast<quint32>(samples) * 4;
    QDataStream stream(&file);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream.writeRawData("RIFF", 4);
    stream << quint32(36 + bytes);
    stream.writeRawData("WAVEfmt ", 8);
    stream << quint32(16) << quint16(1) << quint16(2) << quint32(48000) << quint32(48000 * 4)
           << quint16(4) << quint16(16);
    stream.writeRawData("data", 4);
    stream << bytes;
    const QByteArray silence(bytes, '\0');
    return stream.writeRawData(silence.constData(), silence.size()) == silence.size() &&
           stream.status() == QDataStream::Ok;
}

MediaAsset offline(const Id& id, const QString& path)
{
    MediaAsset asset;
    asset.id = id;
    asset.name = QFileInfo(path).fileName();
    asset.filePath = path;
    asset.info.kind = MediaKind::Audio;
    asset.info.hasAudio = true;
    asset.info.audioChannels = 2;
    asset.status = MediaStatus::Missing;
    return asset;
}

Project withMissing(const Id& id, const QString& filename)
{
    Project project = Project::createNew(QStringLiteral("Relink test"), {});
    const MediaAsset media = offline(id, QStringLiteral("/moved/offline/") + filename);
    if (!project.addAsset(media)) {
        qFatal("Could not create test asset");
    }
    return project;
}

QStringList entryNames(const Report& report)
{
    QStringList names;
    for (const Entry& entry : report.entries) {
        names << entry.label;
    }
    return names;
}

} // namespace

class RelinkReviewTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { QVERIFY(engine::MltRuntime::initialize()); }

    void scoringIsDeterministicAndConsidersIndependentEvidence()
    {
        MediaAsset asset =
            offline(QStringLiteral("track"), QStringLiteral("/old/sessions/scene.WAV"));
        asset.info.fileSize = 12345;
        const QDateTime modified = QDateTime::fromMSecsSinceEpoch(1'700'000'123'456);
        asset.info.lastModified = modified;
        QStringList evidence;
        const int exact = scoreCandidate(asset, QStringLiteral("/new/sessions/scene.wav"), 12345,
                                         modified, &evidence);
        QCOMPARE(exact, 106);
        QCOMPARE(evidence.size(), 5);
        const int renamed =
            scoreCandidate(asset, QStringLiteral("/different/scene.aif"), 12345, modified);
        QVERIFY(renamed < exact);
        const int different =
            scoreCandidate(asset, QStringLiteral("/other/voice.aif"), 20000, modified.addSecs(2));
        QVERIFY(different < renamed);
        QCOMPARE(scoreCandidate(asset, QString(), 0, {}), 0);
        QCOMPARE(scoreCandidate(asset, QStringLiteral("/new/scene.wav"), 0, {}, nullptr), 68);
    }

    void ignoresUnknownImportFingerprints()
    {
        MediaAsset asset = offline(QStringLiteral("a"), QStringLiteral("/old/scene.wav"));
        const int score = scoreCandidate(asset, QStringLiteral("/new/scene.wav"), 50,
                                         QDateTime::currentDateTimeUtc());
        QCOMPARE(score, 68);
    }

    void wholeSecondTimestampsKeepLegacyPrecision()
    {
        MediaAsset asset = offline(QStringLiteral("a"), QStringLiteral("/old/scene.wav"));
        const auto time = QDateTime::fromMSecsSinceEpoch(1'700'000'000'000);
        asset.info.lastModified = time;
        QCOMPARE(scoreCandidate(asset, QStringLiteral("/new/scene.wav"), 0, time.addMSecs(700)),
                 80);
        QCOMPARE(scoreCandidate(asset, QStringLiteral("/new/scene.wav"), 0, time.addSecs(1)), 68);
    }

    void emptyProjectRequiresNoSearchFolder()
    {
        const Project project = Project::createNew(QStringLiteral("Empty"), {});
        const auto result = scan(project, QStringLiteral("/folder/that/does/not/exist"));
        QVERIFY(result);
        QCOMPARE(result->missingAssets, 0);
        QCOMPARE(result->examinedAssets, 0);
        QVERIFY(result->entries.empty());
        QCOMPARE(summary(*result).value(QStringLiteral("compatibleChoices")).toInt(), 0);
    }

    void unavailableFolderIsRejectedWithoutEditing()
    {
        const Project project = withMissing(QStringLiteral("a"), QStringLiteral("scene.wav"));
        const Project before = project;
        const auto result = scan(project, QStringLiteral("/folder/that/does/not/exist"));
        QVERIFY(!result);
        QCOMPARE(result.error().code, ErrorCode::InvalidArgument);
        QCOMPARE(project, before);
    }

    void knownFileIsSuggestedButNeverAutomaticallyApplied()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString candidate = dir.filePath(QStringLiteral("scene.wav"));
        QVERIFY(writeWav(candidate));
        Project project = withMissing(QStringLiteral("a"), QStringLiteral("scene.wav"));
        const Project before = project;
        const auto result = scan(project, dir.path());
        QVERIFY2(result, qPrintable(result ? QString() : result.error().toString()));
        QCOMPARE(result->missingAssets, 1);
        QCOMPARE(result->examinedAssets, 1);
        QCOMPARE(result->uniquelyMatched, 1);
        QCOMPARE(result->ambiguous, 0);
        QCOMPARE(result->compatibleChoices, 1);
        QCOMPARE(result->probedFiles, 1);
        QCOMPARE(result->entries.size(), size_t{1});
        const Entry& entry = result->entries.front();
        QCOMPARE(entry.state, MatchState::Unique);
        QCOMPARE(entry.candidates.size(), size_t{1});
        const Candidate& file = entry.candidates.front();
        QVERIFY(file.compatible);
        QVERIFY(file.exactFilename);
        QCOMPARE(file.path, candidate);
        QVERIFY(file.score >= 60);
        QCOMPARE(project, before);
        QCOMPARE(project.asset(QStringLiteral("a"))->status, MediaStatus::Missing);
        const auto checked = validateChoice(project, *result, QStringLiteral("a"), candidate);
        QVERIFY2(checked, qPrintable(checked ? QString() : checked.error().toString()));
        QCOMPARE(checked->filePath, candidate);
        QCOMPARE(checked->status, MediaStatus::Online);
        QCOMPARE(project, before);
    }

    void duplicateNamesArePresentedAsAmbiguous()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir root(dir.path());
        QVERIFY(root.mkpath(QStringLiteral("one")));
        QVERIFY(root.mkpath(QStringLiteral("two")));
        QVERIFY(writeWav(root.filePath(QStringLiteral("one/scene.wav"))));
        QVERIFY(writeWav(root.filePath(QStringLiteral("two/scene.wav"))));
        const Project project = withMissing(QStringLiteral("a"), QStringLiteral("scene.wav"));
        const auto result = scan(project, dir.path());
        QVERIFY(result);
        QCOMPARE(result->ambiguous, 1);
        QCOMPARE(result->uniquelyMatched, 0);
        QCOMPARE(result->entries.front().state, MatchState::Ambiguous);
        QCOMPARE(result->entries.front().candidates.size(), size_t{2});
        QVERIFY(result->entries.front().candidates[0].compatible);
        QVERIFY(result->entries.front().candidates[1].compatible);
    }

    void wrongKindIsNotOfferedAsCompatible()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("photo.png"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        // Intentionally invalid bytes; decoding must fail closed.
        QCOMPARE(file.write("not a photo"), qint64{11});
        file.close();
        const Project project = withMissing(QStringLiteral("a"), QStringLiteral("photo.png"));
        const auto result = scan(project, dir.path());
        QVERIFY(result);
        QCOMPARE(result->uniquelyMatched, 0);
        QCOMPARE(result->compatibleChoices, 0);
        QCOMPARE(result->entries.front().state, MatchState::ProbeFailed);
        QCOMPARE(result->probedFiles, 1);
    }

    void cancellationAndLimitsFailClosed()
    {
        const Project project = withMissing(QStringLiteral("a"), QStringLiteral("scene.wav"));
        const auto cancelled = scan(project, QStringLiteral("/unused"), {}, [] { return true; });
        QVERIFY(!cancelled);
        QCOMPARE(cancelled.error().code, ErrorCode::Cancelled);
        Options options;
        options.maxAssets = -1;
        QVERIFY(!scan(project, QStringLiteral("/unused"), options));
        options = Options{};
        options.maxCandidatesPerAsset = kMaxReviewCandidatesPerAsset + 1;
        QVERIFY(!scan(project, QStringLiteral("/unused"), options));
        options = Options{};
        options.maxProbes = kMaxProbes + 1;
        QVERIFY(!scan(project, QStringLiteral("/unused"), options));
    }

    void candidateCannotBeAppliedToAnotherProject()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString candidate = dir.filePath(QStringLiteral("scene.wav"));
        QVERIFY(writeWav(candidate));
        const Project one = withMissing(QStringLiteral("a"), QStringLiteral("scene.wav"));
        const Project two = withMissing(QStringLiteral("a"), QStringLiteral("scene.wav"));
        const auto result = scan(one, dir.path());
        QVERIFY(result);
        QVERIFY(!validateChoice(two, *result, QStringLiteral("a"), candidate));
        QVERIFY(!validateChoice(one, *result, QStringLiteral("b"), candidate));
        QVERIFY(!validateChoice(one, *result, QStringLiteral("a"),
                                dir.filePath(QStringLiteral("other.wav"))));
    }

    void changedFileInvalidatesOldCandidate()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString candidate = dir.filePath(QStringLiteral("scene.wav"));
        QVERIFY(writeWav(candidate));
        const Project project = withMissing(QStringLiteral("a"), QStringLiteral("scene.wav"));
        const auto result = scan(project, dir.path());
        QVERIFY(result);
        QFile file(candidate);
        QVERIFY(file.open(QIODevice::Append));
        QCOMPARE(file.write("mutated"), qint64{7});
        file.close();
        const auto rejected = validateChoice(project, *result, QStringLiteral("a"), candidate);
        QVERIFY(!rejected);
        QCOMPARE(rejected.error().code, ErrorCode::Conflict);
    }

    void reportSupportsPathRedactionAndStableOrdering()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString candidate = dir.filePath(QStringLiteral("scene.wav"));
        QVERIFY(writeWav(candidate));
        const Project project = withMissing(QStringLiteral("a"), QStringLiteral("scene.wav"));
        const auto result = scan(project, dir.path());
        QVERIFY(result);
        const auto full = toJson(*result, true);
        const auto redacted = toJson(*result, false);
        const auto fullRow = full.value(QStringLiteral("entries")).toArray().at(0).toObject();
        const auto safeRow = redacted.value(QStringLiteral("entries")).toArray().at(0).toObject();
        const auto fullChoices = fullRow.value(QStringLiteral("candidates")).toArray();
        const auto safeChoices = safeRow.value(QStringLiteral("candidates")).toArray();
        QCOMPARE(fullChoices.size(), 1);
        QCOMPARE(safeChoices.size(), 1);
        const auto fullChoice = fullChoices.at(0).toObject();
        const auto safeChoice = safeChoices.at(0).toObject();
        QCOMPARE(full.value(QStringLiteral("searchRoot")).toString(),
                 QDir::toNativeSeparators(dir.path()).simplified());
        QCOMPARE(fullChoice.value(QStringLiteral("path")).toString(),
                 QDir::toNativeSeparators(candidate).simplified());
        QVERIFY(fullRow.contains(QStringLiteral("missingPath")));
        QVERIFY(!redacted.contains(QStringLiteral("searchRoot")));
        QVERIFY(!safeRow.contains(QStringLiteral("missingPath")));
        QVERIFY(!safeChoice.contains(QStringLiteral("path")));
        QCOMPARE(safeChoice.value(QStringLiteral("filename")).toString(),
                 QStringLiteral("scene.wav"));
        QCOMPARE(full.value(QStringLiteral("schemaVersion")).toInt(), 1);
        QCOMPARE(redacted.value(QStringLiteral("format")).toString(),
                 QStringLiteral("frametrellis-relink-review"));
        QCOMPARE(entryNames(*result), QStringList{QStringLiteral("scene.wav")});
        const QString description = describe(*result);
        QVERIFY(description.contains(QStringLiteral("1. scene.wav [")));
        QVERIFY(!description.contains(dir.path()));
        QVERIFY(!description.contains(QDir::toNativeSeparators(dir.path())));
        QVERIFY(!description.contains(QStringLiteral("/moved/offline/")));
    }

    void scanIgnoresUnusedWhenRequested()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const Project project = withMissing(QStringLiteral("a"), QStringLiteral("scene.wav"));
        Options options;
        options.includeUnused = false;
        const auto result = scan(project, dir.path(), options);
        QVERIFY(result);
        QCOMPARE(result->missingAssets, 1);
        QCOMPARE(result->examinedAssets, 0);
        QCOMPARE(result->skippedUnused, 1);
    }

    void exactCaseIndependentScoringUsesCanonicalFilenames()
    {
        MediaAsset asset = offline(QStringLiteral("a"), QStringLiteral("/old/PHOTO.WAV"));
        const int score = scoreCandidate(asset, QStringLiteral("/new/photo.wav"), 0, {});
        QCOMPARE(score, 68);
    }
};

QTEST_GUILESS_MAIN(RelinkReviewTest)
#include "tst_relink_review.moc"
