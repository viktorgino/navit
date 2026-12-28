#include <functional>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include "core/voice_catalog.h"
#include "core/voice_engine.h"
#include "core/voice_package.h"
#include "sanitizers.h"
#include "tiny_voice.h"

using TinyVoice::Package;

Q_DECLARE_METATYPE(std::function<void(Package &)>)
Q_DECLARE_METATYPE(std::function<void(QJsonObject &)>)

/** Voices from anybody, and the list of them. Nothing here makes a sound or starts a program. */
class TestVoicePackage : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_folders = 0;

    /** Another one with each call */
    QString folder() { return m_dir.filePath(QString("folder %1").arg(++m_folders)); }
    static void write(const QString &path, const QByteArray &data) {
        QVERIFY(QDir().mkpath(QFileInfo(path).path()));
        QFile file(path);
        QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(path));
        QCOMPARE(file.write(data), data.size());
    }
    static void writeProgram(const QString &path) {
        write(path, "nobody starts it");
        QVERIFY(QFile::setPermissions(path, QFile::permissions(path) | QFile::ExeOwner));
    }
    static QString programName(const QString &name) {
#ifdef Q_OS_WIN
        return name + ".exe";
#else
        return name;
#endif
    }

    static std::optional<VoiceCatalog> readList(const QJsonObject &json, QString *error = nullptr) {
        QString message;
        const auto ret =
            VoiceCatalog::read(QJsonDocument(json).toJson(), QUrl("https://example.org/voices/list.json"), message);
        if (error) *error = message;
        return ret;
    }

   private slots:
    void initTestCase() { QVERIFY(m_dir.isValid()); }

    void ids_data() {
        QTest::addColumn<QString>("id");
        QTest::addColumn<bool>("is_good");
        for (const char *id :
             {"en_GB-cori-high", "es_419-one-low", "nl_BE-a_b-x_low", "cy-two", "en_GB-vctk-medium-p226"})
            QTest::newRow(id) << id << true;
        for (const char *id :
             {"", "en_GB", "en_GB-", "../en_GB-one-low", "en_GB-../one", "en_GB-one/low", "en_GB-one\\low",
              "en_GB-One-low", "en_GB-one low", "en_GB-one.", "EN-one", "en_GB-one-low\n", "con", "-one-low",
              "en_GB-a-b-c-d", "C:one"})
            QTest::newRow(id) << id << false;
        QTest::newRow("long") << "en_GB-" + QString(80, 'a') << false;
    }
    void ids() {
        QFETCH(const QString, id);
        QFETCH(const bool, is_good);
        QCOMPARE(VoiceDescription::isId(id), is_good);
    }

    void readsPackage() {
        Package package("en_GB-tiny-low", 7);
        package.manifest["speaker"] = "two";
        const QString place = folder();
        QVERIFY(package.write(place));
        QString error;
        const std::optional<VoicePackage> voice = VoicePackage::open(place, error);
        QVERIFY2(voice, qPrintable(error));
        QCOMPARE(voice->id, "en_GB-tiny-low");
        QCOMPARE(voice->build, 7);
        QCOMPARE(voice->name, "Tiny");
        QCOMPARE(voice->language, "en_GB");
        QCOMPARE(voice->quality, "low");
        QCOMPARE(voice->author, "Nobody");
        QCOMPARE(voice->licence, "Public domain");
        QCOMPARE(voice->speaker, "two");
        QCOMPARE(voice->size(), package.size());
        QCOMPARE(voice->pathOf(VoicePackage::modelFile), place + "/voice.onnx");
        QVERIFY(voice->isUsable());
        QCOMPARE(voice->checkContent(), QString());

        /* and it writes the same */
        const std::optional<VoicePackage> again = VoicePackage::describe(voice->manifest(), error);
        QVERIFY2(again, qPrintable(error));
        QCOMPARE(static_cast<const VoiceDescription &>(*again), static_cast<const VoiceDescription &>(*voice));
        QCOMPARE(again->files, voice->files);
        QCOMPARE(again->speaker, voice->speaker);
    }

    void refusesDescription_data() {
        using Change = std::function<void(QJsonObject &)>;
        QTest::addColumn<Change>("change");
        QTest::addColumn<QString>("wrong");
        const auto row = [](const char *name, const char *wrong, const Change &change) {
            QTest::newRow(name) << change << wrong;
        };
        const auto file = [](int number, const char *field, const QJsonValue &value) {
            return [=](QJsonObject &json) {
                QJsonArray files = json["files"].toArray();
                QJsonObject entry = files[number].toObject();
                entry[QLatin1String(field)] = value;
                files[number] = entry;
                json["files"] = files;
            };
        };
        row("something else", "format", [](auto &json) { json["format"] = "waypack"; });
        row("newer", "version", [](auto &json) { json["version"] = "2.0"; });
        row("no name", "name", [](auto &json) { json.remove("name"); });
        row("two lines", "name", [](auto &json) { json["name"] = "One\nTwo"; });
        row("other folder", "voice", [](auto &json) { json["voice"] = "../../en_GB-tiny-low"; });
        row("no build", "build", [](auto &json) { json["build"] = 0; });
        row("half a build", "build", [](auto &json) { json["build"] = 1.5; });
        row("large build", "build", [](auto &json) { json["build"] = 1e18; });
        row("other language", "language", [](auto &json) { json["language"] = "de_DE"; });
        row("quality", "quality", [](auto &json) { json["quality"] = "best"; });
        row("page", "source", [](auto &json) { json["source"] = "file:///etc/passwd"; });
        row("password", "source", [](auto &json) { json["source"] = "https://me:secret@example.org"; });
        row("licence", "licence", [](auto &json) { json["licence"] = "MIT"; });
        row("licence page", "licence",
            [](auto &json) { json["licence"] = QJsonObject{{"name", "MIT"}, {"url", "javascript:alert(1)"}}; });
        row("option", "speaker", [](auto &json) { json["speaker"] = "--output=x"; });
        row("path as a speaker", "speaker", [](auto &json) { json["speaker"] = "../one"; });
        row("no files", "files", [](auto &json) { json["files"] = QJsonArray(); });
        row("files are a number", "files", [](auto &json) { json["files"] = 3; });
        row("only one file", "files", [](auto &json) {
            QJsonArray files = json["files"].toArray();
            while (files.size() > 1) files.removeLast();
            json["files"] = files;
        });
        row("twice", "files.name", [](auto &json) {
            QJsonArray files = json["files"].toArray();
            files[1] = files[0];
            json["files"] = files;
        });
        row("other name", "files.name", file(0, "name", "../x"));
        row("program", "files.name", file(0, "name", "engine.exe"));
        row("the manifest", "files.name", file(0, "name", "manifest.json"));
        row("negative size", "files.size", file(0, "size", -1));
        row("empty file", "files.size", file(0, "size", 0));
        row("huge file", "files.size", file(3, "size", 1e12));
        row("size as a text", "files.size", file(0, "size", "5"));
        row("hash", "files.sha256", file(0, "sha256", "12"));
    }
    void refusesDescription() {
        QFETCH(const std::function<void(QJsonObject &)>, change);
        QFETCH(const QString, wrong);
        Package package;
        change(package.manifest);
        QString error;
        QVERIFY(!VoicePackage::describe(package.json(), error));
        QCOMPARE(error, wrong);
    }

    void refusesNonsense() {
        QString error;
        for (const QByteArray &json :
             {QByteArray(), QByteArray("x"), QByteArray("[]"), QByteArray(100, '['),
              "{\"a\":" + QByteArray(50, '[') + QByteArray(50, ']') + "}", QByteArray(200'000, ' ') + "{}"}) {
            QVERIFY(!VoicePackage::describe(json, error));
            QVERIFY(!error.isEmpty());
        }
    }

    /** Everything is as large as it should be, but it isn't what it should be */
    void refusesContent_data() {
        using Change = std::function<void(Package &)>;
        QTest::addColumn<Change>("change");
        QTest::addColumn<QString>("wrong");
        const auto row = [](const char *name, const char *wrong, const Change &change) {
            QTest::newRow(name) << change << wrong;
        };
        const auto setting = [](const char *name, const QJsonValue &value) {
            return [=](Package &package) {
                QJsonObject settings = TinyVoice::settings();
                settings[QLatin1String(name)] = value;
                package.files["voice.onnx.json"] = QJsonDocument(settings).toJson();
            };
        };
        row("good", "", [](Package &) {});
        row("few settings", "",
            [](Package &package) { package.files["voice.onnx.json"] = R"({"audio": {"sample_rate": 22050}})"; });
        row("no sample", "", [](Package &package) { package.files.erase("sample.wav"); });
        row("program", "voice.onnx", [](Package &package) { package.files["voice.onnx"] = "MZ is a program"; });
        row("no JSON", "voice.onnx.json: JSON", [](Package &package) { package.files["voice.onnx.json"] = "x"; });
        row("sample rate", "voice.onnx.json: audio.sample_rate", setting("audio", QJsonObject{{"sample_rate", 1e9}}));
        row("path as a voice", "voice.onnx.json: espeak.voice",
            setting("espeak", QJsonObject{{"voice", "../../../tmp/x"}}));
        row("other language", "voice.onnx.json: language", setting("language", QJsonObject{{"code", "de_DE"}}));
        row("length", "voice.onnx.json: inference", setting("inference", QJsonObject{{"length_scale", 1e9}}));
        row("no length", "voice.onnx.json: inference", setting("inference", QJsonObject{{"length_scale", 0}}));
        row("noise", "voice.onnx.json: inference", setting("inference", QJsonObject{{"noise_w", "much"}}));
        row("speaker", "voice.onnx.json: speaker_id_map",
            [](Package &package) { package.manifest["speaker"] = "three"; });
        row("sample", "sample.wav", [](Package &package) { package.files["sample.wav"] = "RIFF"; });
    }
    void refusesContent() {
        QFETCH(const std::function<void(Package &)>, change);
        QFETCH(const QString, wrong);
        Package package;
        change(package);
        package.listFiles();
        const QString place = folder();
        QVERIFY(package.write(place));
        QString error;
        const std::optional<VoicePackage> voice = VoicePackage::open(place, error);
        QVERIFY2(voice, qPrintable(error));
        QCOMPARE(voice->checkContent(), wrong);
    }

    void missesFiles() {
        QString error;
        QVERIFY(!VoicePackage::open(folder(), error));
        QCOMPARE(error, "manifest.json");

        const Package package;
        const QString place = folder();
        QVERIFY(package.write(place));
        write(place + "/voice.onnx", "\x08 but shorter");
        QVERIFY(!VoicePackage::open(place, error));
        QCOMPARE(error, "voice.onnx");
        QVERIFY(QFile::remove(place + "/voice.onnx"));
        QVERIFY(QDir().mkdir(place + "/voice.onnx"));
        QVERIFY(!VoicePackage::open(place, error));
        QCOMPARE(error, "voice.onnx");
    }

    /** As they can be downloaded elsewhere */
    void describesVoiceOfPiper() {
        const QString place = folder();
        const QString model = place + "/en_GB-Some_Name-medium.onnx";
        QString error;
        QVERIFY(!VoicePackage::describePiper(model, error));
        write(model, "\x08 model");
        QVERIFY(!VoicePackage::describePiper(model, error));
        QCOMPARE(error, "en_GB-Some_Name-medium.onnx.json");
        write(model + ".json", QJsonDocument(TinyVoice::settings()).toJson());

        std::optional<VoicePackage> voice = VoicePackage::describePiper(model, error);
        QVERIFY2(voice, qPrintable(error));
        QCOMPARE(voice->id, "en_GB-some_name-low-own");
        QCOMPARE(voice->name, "Some Name");
        QCOMPARE(voice->language, "en_GB");
        QCOMPARE(voice->quality, "low");
        QCOMPARE(voice->licence, QString());
        QCOMPARE(voice->files.size(), std::size_t(2));
        QCOMPARE(voice->size(), 7 + QFileInfo(model + ".json").size());

        /* only what the card says */
        write(
            place + "/MODEL_CARD", "# Model card\n\n## Dataset\n\n* URL: https://example.org/x\n* License: See URL\n");
        voice = VoicePackage::describePiper(model, error);
        QVERIFY(voice);
        QCOMPARE(voice->licence, "See URL");
        QCOMPARE(voice->source, "https://example.org/x");
        QCOMPARE(voice->files.size(), std::size_t(3));

        /* an address as a browser writes it, or one that Navit wouldn't read again */
        const std::pair<const char *, const char *> addresses[] = {
            {"https://example.org/my%20voice", "https://example.org/my%20voice"},
            {"https://example.org/my voice", "https://example.org/my%20voice"},
            {"https://me@example.org/x", ""},
            {"file:///x", ""},
            {"example.org", ""}};
        for (const auto &[said, understood] : addresses) {
            write(place + "/MODEL_CARD", QByteArray("* URL: ") + said + "\n");
            voice = VoicePackage::describePiper(model, error);
            QVERIFY2(voice, qPrintable(error));
            QCOMPARE(voice->source, understood);
        }
        write(place + "/MODEL_CARD", "* URL: https://example.org/" + QByteArray(150, 'x'));
        QCOMPARE(VoicePackage::describePiper(model, error)->source.size(), 170);
        /* nobody should take the beginning of a licence for all of it */
        write(place + "/MODEL_CARD", "* License: free" + QByteArray(100, ' ') + "but not for you");
        QVERIFY(VoicePackage::describePiper(model, error)->licence.endsWith(QChar(0x2026)));

        /* the tool that trains voices writes something else there, nobody else needs it */
        write(model + ".json", R"({"audio": {"sample_rate": 16000, "quality": "my-voice2"}})");
        voice = VoicePackage::describePiper(model, error);
        QVERIFY2(voice, qPrintable(error));
        QCOMPARE(voice->quality, "medium"); /* from the name of the file */
        QCOMPARE(voice->id, "en_GB-some_name-medium-own");

        write(model + ".json", R"({"audio": {"sample_rate": 16000}, "language": {"code": "../x"}})");
        QVERIFY(!VoicePackage::describePiper(model, error));
        QCOMPARE(error, "language.code");
        /* without a name that says the language nobody knows it */
        write(place + "/voice.onnx", "\x08 model");
        write(place + "/voice.onnx.json", R"({"audio": {"sample_rate": 16000}})");
        QVERIFY(!VoicePackage::describePiper(place + "/voice.onnx", error));
        QCOMPARE(error, "voice.onnx");
    }

    /** All cards have the same name, and a browser puts all files into the same folder */
    void cardOfPiper_data() {
        QTest::addColumn<QByteArray>("card");
        QTest::addColumn<QStringList>("licensed");
        const QByteArray licence = "* License: public domain\r\n", heading = "# Model card for cori (high)\r\n\r\n";
        QTest::newRow("one of them") << heading + licence << QStringList{"en_GB-cori-high"};
        QTest::newRow("with its language")
            << heading + "* Language: en_GB (English, Great Britain)\r\n" + licence << QStringList{"en_GB-cori-high"};
        QTest::newRow("another language") << heading + "* Language: en_US (English)\r\n" + licence << QStringList();
        QTest::newRow("no quality") << "# Model card for cori\n" + licence << QStringList();
        QTest::newRow("no name") << "# Model card\n" + licence << QStringList();
        QTest::newRow("one that isn't there") << "# Model card for alba (high)\n" + licence << QStringList();
    }
    void cardOfPiper() {
        QFETCH(const QByteArray, card);
        QFETCH(const QStringList, licensed);
        const QString place = folder();
        write(place + "/MODEL_CARD", card);
        QStringList found;
        for (const char *name : {"en_GB-cori-high", "en_GB-cori-medium", "en_GB-ryan-high"}) {
            const QString model = place + '/' + name + ".onnx";
            write(model, "\x08 model");
            QJsonObject settings = TinyVoice::settings();
            settings["audio"] = QJsonObject{{"sample_rate", 16000}, {"quality", QString(name).section('-', 2)}};
            write(model + ".json", QJsonDocument(settings).toJson());
        }
        for (const char *name : {"en_GB-cori-high", "en_GB-cori-medium", "en_GB-ryan-high"}) {
            QString error;
            const auto voice = VoicePackage::describePiper(place + '/' + name + ".onnx", error);
            QVERIFY2(voice, qPrintable(error));
            QCOMPARE(voice->file("MODEL_CARD") != nullptr, !voice->licence.isEmpty());
            if (!voice->licence.isEmpty()) found << name;
        }
        QCOMPARE(found, licensed);
        /* the others were moved, but the card stayed */
        for (const char *name : {"en_GB-cori-high", "en_GB-cori-medium"})
            QVERIFY(QFile::remove(place + '/' + name + ".onnx"));
        QString error;
        QCOMPARE(
            VoicePackage::describePiper(place + "/en_GB-ryan-high.onnx", error)->licence.isEmpty(),
            card.contains("for"));
    }

    void sounds() {
        const std::optional<WaveSound> sound = WaveSound::read(TinyVoice::wave(22050, 2, 16, 400));
        QVERIFY(sound);
        QCOMPARE(sound->rate, 22050);
        QCOMPARE(sound->channels, 2);
        QCOMPARE(sound->samples.size(), 400);
        QVERIFY(!WaveSound::read({}));
        QVERIFY(!WaveSound::read("RIFFxxxxWAVE"));
        QVERIFY(!WaveSound::read(TinyVoice::wave(16000, 1, 8)));
        QVERIFY(!WaveSound::read(TinyVoice::wave(16000, 3)));
        QVERIFY(!WaveSound::read(TinyVoice::wave(4000)));
        QVERIFY(!WaveSound::read(TinyVoice::wave(16000, 1, 16, 0)));
        QVERIFY(!WaveSound::read(TinyVoice::wave(16000, 1, 16, 3)));
        QVERIFY(!WaveSound::read(TinyVoice::wave(8000, 1, 16, 16000 * 31)));
        QVERIFY(!WaveSound::read(TinyVoice::wave().chopped(1)));
        /* any byte of it can be another one */
        const QByteArray good = TinyVoice::wave(16000, 1, 16, 200);
        for (qsizetype i = 0; i < 44; i++) {
            for (const char byte : {'\0', '\x7f', '\xff'}) {
                QByteArray other = good;
                other[i] = byte;
                if (const auto read = WaveSound::read(other)) QVERIFY(read->samples.size() <= 200);
            }
        }
    }

    void readsList() {
        const Package first("en_GB-tiny-low", 3), second("de_DE-winzig-low");
        QJsonObject other = TinyVoice::offer(second, "https://other.example.org/de");
        other.remove("sample");
        const std::optional<VoiceCatalog> list = readList(TinyVoice::list({TinyVoice::offer(first, "tiny"), other}, 5));
        QVERIFY(list);
        QCOMPARE(list->number, 5);
        QCOMPARE(list->maker, "Example");
        QCOMPARE(list->voices.size(), std::size_t(2));
        const OfferedVoice *voice = list->voice("en_GB-tiny-low");
        QVERIFY(voice);
        QCOMPARE(voice->build, 3);
        QCOMPARE(voice->download, first.size());
        QCOMPARE(voice->manifest.url, QUrl("https://example.org/voices/tiny/manifest.json"));
        QCOMPARE(voice->manifest.sha256, TinyVoice::hashOf(first.json()));
        QVERIFY(voice->sample);
        QCOMPARE(voice->sample->size, first.files.at("sample.wav").size());
        QCOMPARE(list->voice("de_DE-winzig-low")->manifest.url, QUrl("https://other.example.org/de/manifest.json"));
        QVERIFY(!list->voice("de_DE-winzig-low")->sample);
        QVERIFY(!list->voice("fr_FR-petit-low"));

        /* it is remembered while it is downloaded */
        QString error;
        const OfferedVoice again = OfferedVoice::read(voice->toJson(), QUrl(), error);
        QCOMPARE(error, QString());
        QCOMPARE(static_cast<const VoiceDescription &>(again), static_cast<const VoiceDescription &>(*voice));
        QCOMPARE(again.manifest, voice->manifest);
        QCOMPARE(again.sample, voice->sample);
        QCOMPARE(again.download, voice->download);
    }

    void refusesList() {
        QString error;
        QJsonObject json = TinyVoice::list({});
        QVERIFY(readList(json));
        json["format"] = "waypack-catalog";
        QVERIFY(!readList(json, &error));
        QVERIFY(!error.isEmpty());
        json = TinyVoice::list({});
        json["version"] = "2.0";
        QVERIFY(!readList(json));
        json = TinyVoice::list({}, 0);
        QVERIFY(!readList(json));
        json = TinyVoice::list({});
        json["voices"] = "many";
        QVERIFY(!readList(json));
        json.remove("voices");
        QVERIFY(!readList(json));
        QVERIFY(!VoiceCatalog::read(QByteArray(2'000'000, ' '), QUrl(), error));
        QVERIFY(!VoiceCatalog::read(QByteArray(1000, '['), QUrl(), error));
    }

    /** One bad voice doesn't take the others away */
    void leavesOutVoice_data() {
        using Change = std::function<void(QJsonObject &)>;
        QTest::addColumn<Change>("change");
        const auto row = [](const char *name, const Change &change) { QTest::newRow(name) << change; };
        const auto file = [](const char *name, const char *field, const QJsonValue &value) {
            return [=](QJsonObject &json) {
                QJsonObject entry = json[QLatin1String(name)].toObject();
                entry[QLatin1String(field)] = value;
                json[QLatin1String(name)] = entry;
            };
        };
        row("path", [](auto &json) { json["voice"] = "../en_GB-bad-low"; });
        row("twice", [](auto &json) { json["voice"] = "en_GB-good-low"; });
        for (const char *field : {"licence", "author", "source", "manifest", "download", "build", "language"})
            row(field, [field](auto &json) { json.remove(QLatin1String(field)); });
        row("empty licence", [](auto &json) { json["licence"] = QJsonObject{{"name", ""}}; });
        row("negative download", [](auto &json) { json["download"] = -5; });
        row("huge download", [](auto &json) { json["download"] = 1e15; });
        row("no server", file("manifest", "url", "file:///home/x/manifest.json"));
        row("query", file("manifest", "url", "manifest.json?user=1"));
        row("password", file("manifest", "url", "https://me:secret@example.org/manifest.json"));
        row("folder", file("manifest", "url", "tiny/"));
        row("size", file("manifest", "size", 1e9));
        row("hash", file("manifest", "sha256", "abc"));
        row("large sample", file("sample", "size", 1e9));
    }
    void leavesOutVoice() {
        QFETCH(const std::function<void(QJsonObject &)>, change);
        const QJsonObject good = TinyVoice::offer(Package("en_GB-good-low"), "good");
        QJsonObject bad = TinyVoice::offer(Package("en_GB-bad-low"), "bad");
        change(bad);
        const std::optional<VoiceCatalog> list = readList(TinyVoice::list({good, bad, "a text"}));
        QVERIFY(list);
        QCOMPARE(list->voices.size(), std::size_t(1));
        QVERIFY(list->voice("en_GB-good-low"));
        QCOMPARE(list->voice("en_GB-good-low")->build, 1);
    }

    /** Navit can read what contrib/speech/voice_package.py writes */
    void readsWhatTheToolWrites() {
#ifdef NAVIT_TEST_PYTHON
        const QString place = folder(), out = folder(), model = place + "/en_GB-tiny_voice-low.onnx";
        const Package files;
        write(model, files.files.at("voice.onnx"));
        write(model + ".json", files.files.at("voice.onnx.json"));
        write(place + "/MODEL_CARD", "* URL: https://example.org/x\n* License: CC BY 4.0\n");
        write(place + "/hello.wav", TinyVoice::wave());
        const auto run = [](const QStringList &arguments) {
            QProcess tool;
            tool.setProcessChannelMode(QProcess::ForwardedErrorChannel);
            tool.start(NAVIT_TEST_PYTHON, QStringList{"-B", NAVIT_TEST_VOICE_TOOL} + arguments);
            return tool.waitForFinished(60000 * slower) && tool.exitCode() == 0;
        };
        QVERIFY(run(
            {"package", model, out, "--build=3", "--author=Zoë", "--sample", place + "/hello.wav", "--speaker=two",
             "--min-navit=0.1"}));
        QVERIFY(run({"list", out, "--maker=Example"}));

        QString error;
        const std::optional<VoicePackage> voice = VoicePackage::open(out + "/en_GB-tiny_voice-low-two-3", error);
        QVERIFY2(voice, qPrintable(error));
        QCOMPARE(voice->checkContent(), QString());
        QCOMPARE(voice->id, "en_GB-tiny_voice-low-two");
        QCOMPARE(voice->author, QString::fromUtf8("Zoë"));
        QCOMPARE(voice->licence, "CC-BY-4.0");
        QCOMPARE(voice->licence_url, "https://creativecommons.org/licenses/by/4.0/");
        QCOMPARE(voice->files.size(), std::size_t(5));

        QFile file(out + "/voices.json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto list = VoiceCatalog::read(file.readAll(), QUrl("https://example.org/voices.json"), error);
        QVERIFY2(list, qPrintable(error));
        const OfferedVoice *const offered = list->voice(voice->id);
        QVERIFY(offered);
        QCOMPARE(static_cast<const VoiceDescription &>(*offered), static_cast<const VoiceDescription &>(*voice));
        QCOMPARE(offered->download, voice->size());
        QCOMPARE(offered->manifest.url, QUrl("https://example.org/en_GB-tiny_voice-low-two-3/manifest.json"));
        QVERIFY(offered->sample);
#else
        QSKIP("There was no Python");
#endif
    }

    void findsEngine() {
        const QByteArray last = qgetenv("PATH");
        const auto restore = qScopeGuard([&] { qputenv("PATH", last); });
        const QString place = folder(), in_path = folder();
        qputenv("PATH", QDir::toNativeSeparators(in_path).toLocal8Bit());
        QVERIFY(VoiceEngine::find({}, place).isEmpty());
        QVERIFY(VoiceEngine::find({}, {}).isEmpty());

        writeProgram(in_path + '/' + programName("navit-voice-engine"));
        VoiceEngine engine = VoiceEngine::find({}, place);
        QCOMPARE(QFileInfo(engine.program), QFileInfo(in_path + '/' + programName("navit-voice-engine")));
        QVERIFY(engine.arguments.isEmpty());

        /* the ones beside the voices are for exactly this */
        write(place + "/piper_engine.py", "print()");
#ifdef Q_OS_WIN
        const QString python = place + "/Scripts/python.exe";
#else
        const QString python = place + "/bin/python3";
#endif
        QCOMPARE(VoiceEngine::find({}, place), engine);
        writeProgram(python);
        const VoiceEngine script = VoiceEngine::find({}, place);
        QCOMPARE(script.program, python);
        QCOMPARE(script.arguments, QStringList({"-I", place + "/piper_engine.py"}));
        writeProgram(place + '/' + programName("navit-voice-engine"));
        QCOMPARE(VoiceEngine::find({}, place).program, place + '/' + programName("navit-voice-engine"));

        /* and the one of the configuration is before all, with its arguments */
        writeProgram(in_path + '/' + programName("mine"));
        for (const QString &name : {QString("mine"), in_path + "/mine", in_path + '/' + programName("mine")}) {
            engine = VoiceEngine::find({.program = name, .arguments = {"-x"}}, place);
            QCOMPARE(QFileInfo(engine.program), QFileInfo(in_path + '/' + programName("mine")));
            QCOMPARE(engine.arguments, QStringList("-x"));
        }
        QVERIFY(VoiceEngine::find({.program = in_path + "/missing", .arguments = {}}, place).isEmpty());
        QVERIFY(VoiceEngine::find({.program = "missing", .arguments = {}}, place).isEmpty());
    }

    void argumentsForVoice() {
        const VoiceEngine engine{.program = "x", .arguments = {"-I", "y"}};
        VoicePackage voice;
        voice.folder = "/voices/one/1";
        QCOMPARE(engine.argumentsFor(voice), QStringList({"-I", "y", "/voices/one/1/voice.onnx"}));
        voice.speaker = "two";
        QCOMPARE(engine.argumentsFor(voice), QStringList({"-I", "y", "--speaker=two", "/voices/one/1/voice.onnx"}));
    }
};

QTEST_GUILESS_MAIN(TestVoicePackage)
#include "testVoicePackage.moc"
