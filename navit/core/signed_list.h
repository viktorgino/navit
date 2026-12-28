#pragma once

#include <memory>
#include <optional>
#include <vector>

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QUrl>

#include "core/downloader.h"
#include "core/map_store.h"
#include "core/small_download.h"
#include "navit_core_export.h"

/** @brief A list of what a server offers, like all maps, and who has made it. Nothing of its content is checked. */
struct NAVIT_CORE_EXPORT SignedList {
    QByteArray json;
    QByteArray signature;
    QByteArray key; /**< Of a maker that Navit doesn't know, in hexadecimal. The user has to be asked then. */

    /**
     * @param key The one that is offered together with the list, can be empty
     * @param more_keys Known ones beside Signature::knownKeys()
     * @return Nothing if the signature doesn't fit to any of them
     */
    static std::optional<SignedList> check(
        const QByteArray &json, const QByteArray &signature, const QByteArray &key,
        const std::vector<QByteArray> &more_keys);

    /**
     * @brief Read the last list, for the time without a network. This waits for the disk, like the next one.
     *
     * @param url The list isn't used if it was from another address
     * @return Nothing if there is none, or if its signature is wrong
     */
    static std::optional<SignedList> readFile(
        const QString &file, const QUrl &url, qint64 max_size, const std::vector<QByteArray> &more_keys);
    bool writeFile(const QString &file, const QUrl &url) const;
};

/**
 * @brief Loads a SignedList: the list, `<list>.sig`, and `<list>.pub` if Navit doesn't know the maker
 *
 * The rules are the ones of SmallDownload. Belongs to a thread with an event loop, which never waits for it.
 */
class NAVIT_CORE_EXPORT SignedListLoader : public QObject {
    Q_OBJECT

   public:
    /** @param more_keys See SignedList::check() */
    SignedListLoader(DownloadOptions options, std::vector<QByteArray> more_keys, QObject *parent = nullptr);
    /** Nothing is emitted any more */
    ~SignedListLoader() override;

    /** @brief Load a list, only one at a time */
    void start(const QUrl &url, qint64 max_size);

   signals:
    /** @param problem Why there is none, otherwise the list is all right */
    void finished(const MapProblem &problem, const SignedList &list);

   private:
    enum class File { List, Signature, Key };

    const std::vector<QByteArray> m_more_keys;
    SmallDownload m_download;
    QUrl m_url;
    qint64 m_max_size = 0;
    File m_file = File::List;
    bool m_is_second = false; /**< It was loaded again, because the signature was wrong */
    QByteArray m_json, m_signature, m_key;
    QThreadPool m_checker; /**< One thread */

    void load(File file);
    void loaded(DownloadFailure failure, const QByteArray &data);
    void check();
    void checked(const std::optional<SignedList> &list);
};
