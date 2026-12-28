#pragma once

#include <map>
#include <optional>

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QUrl>

#include "core/voice_package.h"
#include "navit_core_export.h"

/** @brief A file on a server */
struct OfferedFile {
    QUrl url;
    qint64 size = 0;
    QByteArray sha256 = {}; /**< Hexadecimal */

    bool operator==(const OfferedFile &) const = default;
};

/** @brief A voice that can be downloaded */
struct NAVIT_CORE_EXPORT OfferedVoice : VoiceDescription {
    OfferedFile manifest;              /**< The files are beside it */
    qint64 download = 0;               /**< Bytes of all files */
    std::optional<OfferedFile> sample; /**< A WAV file, to hear the voice before it is downloaded */

    /** @param address The ones in the entry can be relative to it
     * @param[out] error What is wrong, empty if nothing is */
    static OfferedVoice read(const QJsonValue &value, const QUrl &address, QString &error);
    /** @brief The same entry again, with complete addresses */
    QJsonObject toJson() const;
};

/**
 * @brief The list of all natural voices that a server offers, see docs/voice_package.rst
 *
 * It comes from the internet. What is in it is checked, but not who has made it, see SignedList.
 */
struct NAVIT_CORE_EXPORT VoiceCatalog {
    static constexpr qint64 maxSize = 1'000'000;

    /**
     * @brief Read a list. A voice with something wrong is left out, also one without a licence.
     *
     * @param address Of the list, the ones in it can be relative to it
     * @param[out] error Why it can't be used, for the user
     */
    static std::optional<VoiceCatalog> read(const QByteArray &json, const QUrl &address, QString &error);

    qint64 number = 0; /**< Counts up with each new list, see MapCatalog::number */
    QDateTime created;
    QString maker; /**< What the list says, can be empty */
    std::map<QString, OfferedVoice> voices;

    /** @return `nullptr` if there is none */
    const OfferedVoice *voice(const QString &id) const;
};
