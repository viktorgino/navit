#include "core/small_download.h"

#include <utility>

#include <QNetworkReply>
#include <QTimer>
#if QT_CONFIG(ssl)
#include <QSslError>
#endif

#include "core/download_rules.h"
#include "core/logging.h"

static constexpr int most_tries = 3;

/** @brief One file, belongs to the thread of the SmallDownload. It is destroyed at the end of the thread. */
class SmallDownloadWorker : public QObject {
    Q_OBJECT

   public:
    SmallDownloadWorker(DownloadOptions options, QUrl url, qint64 max_size)
        : m_options(std::move(options)), m_url(std::move(url)), m_max_size(max_size) {
        m_silence.setSingleShot(true);
        m_silence.setInterval(m_options.longest_silence);
        connect(&m_silence, &QTimer::timeout, this, [this] { tryAgain(DownloadFailure::NoConnection); });
        m_wait.setSingleShot(true);
        connect(&m_wait, &QTimer::timeout, this, &SmallDownloadWorker::load);
    }

    void load() {
        m_redirections = 0;
        m_tries++;
        if (!DownloadRules::isAllowed(m_url, QUrl(), m_options.allow_local_http))
            return end(DownloadFailure::InvalidRequest);
        connectTo(m_url);
    }

   signals:
    void finished(DownloadFailure failure, const QByteArray &data);

   private:
    const DownloadOptions m_options;
    const QUrl m_url;
    const qint64 m_max_size;
    /* children, so that they come along to the thread */
    QTimer m_silence{this}, m_wait{this};
    std::unique_ptr<QNetworkAccessManager> m_network; /**< Has to be created by the thread */
    QNetworkReply *m_reply = nullptr;
    QByteArray m_data;
    int m_tries = 0;
    int m_redirections = 0;
    bool m_is_untrusted = false;

    void connectTo(const QUrl &url) {
        closeReply();
        if (!DownloadRules::canConnect(url)) return end(DownloadFailure::NoEncryption);
        if (!m_network) m_network = DownloadRules::createNetwork();
        m_data.clear();
        m_is_untrusted = false;
        m_reply = m_network->get(DownloadRules::makeRequest(url));
        m_reply->setReadBufferSize(256 * 1024);
        connect(m_reply, &QNetworkReply::readyRead, this, &SmallDownloadWorker::read);
        connect(m_reply, &QNetworkReply::finished, this, &SmallDownloadWorker::evaluate);
#if QT_CONFIG(ssl)
        connect(m_reply, &QNetworkReply::sslErrors, this, [this](const QList<QSslError> &errors) {
            for (const QSslError &error : errors) qCWarning(lcCore) << "Download:" << error.errorString();
            m_is_untrusted = true; /* Qt ends the connection, because nobody ignores the errors */
        });
#endif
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

    void end(DownloadFailure failure) {
        closeReply();
        if (failure != DownloadFailure::None) {
            qCWarning(lcCore) << "Can't load the small file:" << static_cast<int>(failure);
            m_data.clear();
        }
        emit finished(failure, m_data);
    }

    void tryAgain(DownloadFailure failure) {
        closeReply();
        if (m_tries >= most_tries) return end(failure);
        m_wait.start(m_options.first_delay * (1 << (m_tries - 1)));
    }

    void read() {
        m_silence.start();
        const QByteArray data = m_reply->read(m_max_size - m_data.size() + 1);
        m_data += data;
        if (m_data.size() > m_max_size) end(DownloadFailure::WrongFile);
    }

    void evaluate() {
        const int code = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QNetworkReply::NetworkError error = m_reply->error();
        if (m_is_untrusted) return end(DownloadFailure::Untrusted);
        if (code >= 300 && code < 400) {
            const QUrl target = m_reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
            const QUrl url = m_reply->url().resolved(target);
            if (target.isEmpty() || ++m_redirections > DownloadRules::longest_redirection ||
                !DownloadRules::isAllowed(url, m_reply->url(), m_options.allow_local_http))
                return end(DownloadFailure::UnsafeRedirect);
            return connectTo(url);
        }
        if (code == 404 || code == 410) return end(DownloadFailure::NotFound);
        if (code == 408 || code == 429 || code >= 500) return tryAgain(DownloadFailure::ServerBusy);
        if (code != 0 && code != 200) return end(DownloadFailure::Refused);
        if (error == QNetworkReply::ProxyAuthenticationRequiredError) return end(DownloadFailure::Refused);
        /* also if it has less than the server has said */
        if (code == 0 || error != QNetworkReply::NoError) return tryAgain(DownloadFailure::NoConnection);
        /* there can be more than one block left */
        while (m_reply && m_reply->bytesAvailable() > 0) read();
        if (m_reply) end(DownloadFailure::None);
    }
};

SmallDownload::SmallDownload(DownloadOptions options, QObject *parent)
    : QObject(parent), m_options(std::move(options)) {}

SmallDownload::~SmallDownload() { stop(); }

void SmallDownload::stop() {
    if (!m_thread) return;
    /* somebody waits for it now */
    if (m_thread->isRunning()) m_thread->setPriority(QThread::NormalPriority);
    m_thread->quit();
    m_thread->wait();
}

void SmallDownload::start(const QUrl &url, qint64 max_size) {
    stop();
    /* Not the same one again: Qt gives the timers a pointer to what belonged to the thread before, and is destroyed */
    m_thread = std::make_unique<QThread>();
    m_thread->setObjectName("small download");
    auto *worker = new SmallDownloadWorker(m_options, url, max_size);
    worker->moveToThread(m_thread.get());
    connect(m_thread.get(), &QThread::finished, worker, &QObject::deleteLater);
    connect(m_thread.get(), &QThread::started, worker, &SmallDownloadWorker::load);
    connect(worker, &SmallDownloadWorker::finished, this, &SmallDownload::finished);
    m_thread->start(m_options.priority);
}

#include "small_download.moc"
