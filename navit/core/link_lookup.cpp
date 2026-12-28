#include "core/link_lookup.h"

#include <utility>

#include <QNetworkReply>
#include <QTimer>

#include "core/download_rules.h"
#include "core/logging.h"

/** @brief One link, belongs to the thread of the LinkLookup. It is destroyed at the end of the thread. */
class LinkLookupWorker : public QObject {
    Q_OBJECT

   public:
    LinkLookupWorker(LinkLookup::Options options, QUrl link) : m_options(std::move(options)), m_link(std::move(link)) {
        m_silence.setSingleShot(true);
        m_silence.setInterval(m_options.longest_silence);
        connect(&m_silence, &QTimer::timeout, this, [this] { end(LinkLookup::Failure::NoConnection); });
    }

    void begin() { ask(m_link); }

   signals:
    void finished(LinkLookup::Failure failure, const LinkedPlace &place);

   private:
    const LinkLookup::Options m_options;
    QUrl m_link; /**< The one that is asked now */
    QTimer m_silence{this};
    std::unique_ptr<QNetworkAccessManager> m_network; /**< Has to be created by the thread */
    QNetworkReply *m_reply = nullptr;
    int m_redirections = 0;
    bool m_reads_only_begin = false; /**< The website doesn't know requests without a page */

    static bool isAllowed(const QUrl &link) {
        if (link.scheme() != "https" || !link.userInfo().isEmpty() || (link.port() != -1 && link.port() != 443))
            return false;
        return !short_link_owner(link).isEmpty() || is_map_website(link);
    }

    void ask(const QUrl &link) {
        closeReply();
        if (!isAllowed(link)) return end(LinkLookup::Failure::Unknown);
        m_link = link;
        const QUrl server = m_options.server ? m_options.server(link) : link;
        if (!DownloadRules::canConnect(server)) return end(LinkLookup::Failure::NoConnection);
        if (!m_network) m_network = DownloadRules::createNetwork();
        const QNetworkRequest request = DownloadRules::makeRequest(server);
        m_reply = m_reads_only_begin ? m_network->get(request) : m_network->head(request);
        /* the page is never read, and there is no space for more of it */
        m_reply->setReadBufferSize(1);
        connect(m_reply, &QNetworkReply::metaDataChanged, this, &LinkLookupWorker::evaluate);
        connect(m_reply, &QNetworkReply::finished, this, &LinkLookupWorker::evaluate);
        m_silence.start();
    }

    void closeReply() {
        m_silence.stop();
        if (!m_reply) return;
        QNetworkReply *const reply = std::exchange(m_reply, nullptr);
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }

    /** The address isn't written to the log, it can be where somebody lives */
    void end(LinkLookup::Failure failure, const LinkedPlace &place = {}) {
        closeReply();
        if (failure != LinkLookup::Failure::None)
            qCInfo(lcCore) << "Can't look up the link:" << static_cast<int>(failure);
        emit finished(failure, place);
    }

    void evaluate() {
        const int code = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (code == 0) return end(LinkLookup::Failure::NoConnection);
        if (code < 300 || code >= 400) {
            if ((code == 405 || code == 501) && !std::exchange(m_reads_only_begin, true)) return ask(m_link);
            const bool is_busy = code == 408 || code == 429 || code >= 500;
            return end(is_busy ? LinkLookup::Failure::NoConnection : LinkLookup::Failure::Unknown);
        }
        const QUrl target = m_reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
        if (target.isEmpty()) return end(LinkLookup::Failure::Unknown);
        const QUrl link = m_link.resolved(target);
        /* the address can tell everything, also if it isn't one that would be asked */
        if (std::optional<LinkedPlace> place = read_map_link(link.toString(QUrl::FullyEncoded));
            place && (is_map_website(link) || link.scheme() == "geo")) {
            const bool is_known = place->position || !place->text.isEmpty();
            if (is_known) return end(LinkLookup::Failure::None, *place);
        }
        if (++m_redirections > DownloadRules::longest_redirection) return end(LinkLookup::Failure::Unknown);
        ask(link);
    }
};

LinkLookup::LinkLookup(Options options, QObject *parent) : QObject(parent), m_options(std::move(options)) {
    qRegisterMetaType<LinkLookup::Failure>();
    qRegisterMetaType<LinkedPlace>();
}

LinkLookup::~LinkLookup() { stop(); }

void LinkLookup::stop() {
    m_worker = nullptr;
    if (!m_thread) return;
    m_thread->quit();
    m_thread->wait();
}

void LinkLookup::cancel() {
    if (!m_worker) return;
    /* it ends in the background, start() waits for it if it is needed again at once */
    m_worker->disconnect(this);
    m_worker = nullptr;
    m_thread->quit();
}

void LinkLookup::start(const QUrl &link) {
    stop();
    m_thread = std::make_unique<QThread>();
    m_thread->setObjectName("link lookup");
    auto *worker = new LinkLookupWorker(m_options, link);
    m_worker = worker;
    worker->moveToThread(m_thread.get());
    connect(m_thread.get(), &QThread::finished, worker, &QObject::deleteLater);
    connect(m_thread.get(), &QThread::started, worker, &LinkLookupWorker::begin);
    connect(worker, &LinkLookupWorker::finished, this, [this, worker](Failure failure, const LinkedPlace &place) {
        /* it was canceled, or there is another one now */
        if (m_worker != worker) return;
        m_worker = nullptr;
        m_thread->quit();
        emit finished(failure, place);
    });
    m_thread->start(QThread::LowPriority);
}

#include "link_lookup.moc"
