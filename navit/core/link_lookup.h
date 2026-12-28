#pragma once

#include <chrono>
#include <functional>
#include <memory>

#include <QObject>
#include <QThread>
#include <QUrl>

#include "core/coordinate_text.h"
#include "navit_core_export.h"

/** @brief Asks the website of a short link where it leads to, see LinkedPlace::lookup
 *
 * Nothing is asked before start(), and the user has to want it: the website sees the address of his network.
 *
 * Only `https` and only the websites that belong to the owner of the short link are asked, also after a redirect, see
 * link_owner(). Only the headers of an answer are read, never a page. As soon as an address tells the place, nobody is
 * asked any more, whatever website it is.
 * Nothing in the request tells anything about the user, see DownloadRules.
 */
class NAVIT_CORE_EXPORT LinkLookup : public QObject {
    Q_OBJECT

   public:
    enum class Failure {
        None,
        NoConnection, /**< Also if Qt has no library for encryption */
        Unknown,      /**< The website doesn't know the link, or it doesn't lead to a place */
    };

    /** For tests, which never ask a real website */
    struct Options {
        std::chrono::milliseconds longest_silence{15'000};
        /** Where to connect to instead, for example to a server on this computer. The checks are for the real one. */
        std::function<QUrl(const QUrl &)> server = {};
    };

    explicit LinkLookup(QObject *parent = nullptr) : LinkLookup(Options(), parent) {}
    explicit LinkLookup(Options options, QObject *parent = nullptr);
    /** Nothing is emitted any more */
    ~LinkLookup() override;

    /** @brief Ask for a link, only one at a time. Returns at once. */
    void start(const QUrl &link);
    /** @brief The user doesn't want to wait any longer, nothing is emitted any more */
    void cancel();
    bool isRunning() const { return m_worker != nullptr; }

   signals:
    /** @param place It has a position or a text if there is no failure */
    void finished(LinkLookup::Failure failure, const LinkedPlace &place);

   private:
    const Options m_options;
    std::unique_ptr<QThread> m_thread; /**< Looking up the proxy of the system can take seconds */
    QObject *m_worker = nullptr;       /**< Of the current link, belongs to the #m_thread */

    void stop();
};
