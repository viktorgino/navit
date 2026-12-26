#pragma once

#include <functional>
#include <memory>

#include <QByteArray>
#include <QObject>
#include <QThread>
#include <QUrl>

#include "core/downloader.h"
#include "navit_core_export.h"

/**
 * @brief Loads a small file whose size and hash nobody knows before, like the list of all maps
 *
 * The same rules as for the Downloader: only `https`, also after a redirect, and nothing about the user in the request.
 * Nothing gets on the disk. It has a thread of its own while it loads, because looking up the proxy of the system can
 * take seconds.
 */
class NAVIT_CORE_EXPORT SmallDownload : public QObject {
    Q_OBJECT

   public:
    /** @param options The same as for the Downloader, only the ones for the delays and for tests are used */
    explicit SmallDownload(DownloadOptions options = {}, QObject *parent = nullptr);
    /** Nothing is emitted any more */
    ~SmallDownload() override;

    /**
     * @brief Load a file, only one at a time
     *
     * It is tried three times if there is no connection or if the server is busy.
     *
     * @param max_size It is refused if it has more bytes
     */
    void start(const QUrl &url, qint64 max_size);

   signals:
    /** @param failure `None` if the data is there, `WrongFile` if there is too much */
    void finished(DownloadFailure failure, const QByteArray &data);

   private:
    const DownloadOptions m_options;
    std::unique_ptr<QThread> m_thread; /**< Another one for each file */

    void stop();
};
