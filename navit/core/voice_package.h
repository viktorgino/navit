#pragma once

#include <optional>
#include <vector>

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVersionNumber>

#include "navit_core_export.h"

class JsonFields;

/** @brief What the driver should know about a voice before he loads it */
struct NAVIT_CORE_EXPORT VoiceDescription {
    QString id;       /**< Like "en_GB-cori-high", the same one for all builds. It is also the name of a folder. */
    qint64 build = 0; /**< A higher one is newer */
    QString name;     /**< Like "Cori" */
    QString language; /**< Like "en_GB" */
    QString quality;  /**< "x_low", "low", "medium", "high", or empty if nobody knows it */
    /* What the maker says. These can only be empty if somebody has imported the voice by hand. */
    QString author;
    QString source;      /**< The address of a page about it */
    QString licence;     /**< Like "CC-BY-4.0" */
    QString licence_url; /**< Can always be empty */
    QVersionNumber min_navit;

    /** @brief Read the fields that a list and a package have in common */
    static VoiceDescription read(JsonFields &fields);
    /** @brief The same fields again */
    QJsonObject toJson() const;

    static bool isId(const QString &id);
    /** Whether this version of Navit is new enough for it */
    bool isUsable() const;
    /** @return Like "en" */
    static QString mainLanguage(const QString &language);

    bool operator==(const VoiceDescription &) const = default;
};

struct VoiceFile {
    QString name; /**< One of VoicePackage::fileNames(), a package can't choose a path */
    qint64 size = 0;
    QByteArray sha256 = {}; /**< Hexadecimal */

    bool operator==(const VoiceFile &) const = default;
};

/**
 * @brief A natural voice in a folder of its own: a model for Piper with its description
 *
 * The format is in docs/voice_package.rst. **A voice is data, nothing of it is ever started.** The program that speaks
 * with it is something else, see VoiceEngine.
 *
 * It can be from anybody, so everything that is read of it is checked. That includes the settings of the model as far
 * as they could do harm: the program for the voice gets them as they are.
 */
struct NAVIT_CORE_EXPORT VoicePackage : VoiceDescription {
    static constexpr const char *manifestFile = "manifest.json", *modelFile = "voice.onnx",
                                *settingsFile = "voice.onnx.json", *licenceFile = "LICENSE", *cardFile = "MODEL_CARD",
                                *sampleFile = "sample.wav";
    static constexpr qint64 maxManifestSize = 100'000;

    QString folder;  /**< Empty if it isn't on the disk */
    QString speaker; /**< One of several ones in the model, usually empty */
    std::vector<VoiceFile> files;

    /** @brief The files that a package can have, without the manifest */
    static QStringList fileNames();
    /** @return How large such a file can be, 0 if there is none with this name */
    static qint64 maxSizeOf(const QString &file);

    /**
     * @brief Read a description
     *
     * @param[out] error Which field is wrong
     */
    static std::optional<VoicePackage> describe(const QByteArray &manifest, QString &error);
    /** @brief Read the description of a folder, and look whether all files are there with their sizes. Not their
     * hashes, that would take too long at each start. */
    static std::optional<VoicePackage> open(const QString &folder, QString &error);
    /**
     * @brief Describe a voice of Piper as it is offered elsewhere: `<name>.onnx`, `<name>.onnx.json` and `MODEL_CARD`
     *
     * What nobody says about it stays empty, above all the licence. The MODEL_CARD is only used if it is clearly about
     * this voice: all of them have the same name, so it can be from another one in the same folder. The sizes are set,
     * but no hashes.
     */
    static std::optional<VoicePackage> describePiper(const QString &model, QString &error);

    /** @return The bytes of `manifest.json` */
    QByteArray manifest() const;

    /**
     * @brief Look into the files, after their hashes were compared
     * @return What is wrong, empty if nothing is
     */
    QString checkContent() const;

    const VoiceFile *file(const QString &name) const;
    QString pathOf(const char *file) const { return folder + u'/' + QLatin1String(file); }
    /** @return Bytes of all files */
    qint64 size() const;
};

/** @brief A short sound in a WAV file: 16 bits, one or two channels and at most 30 s */
struct NAVIT_CORE_EXPORT WaveSound {
    int rate = 0, channels = 0;
    QByteArray samples;

    static constexpr qint64 maxSize = 6'000'000;
    /** @return Nothing if it is something else, or damaged */
    static std::optional<WaveSound> read(const QByteArray &file);
};
