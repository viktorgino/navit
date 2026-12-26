#include "core/downloader.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>

#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QTimeZone>
#include <QTimer>
#if QT_CONFIG(ssl)
#include <QSslError>
#include <QSslSocket>
#endif

#ifdef Q_OS_WIN
#include <io.h>
#else
#include <unistd.h>
#endif

#include "core/logging.h"
#include "core/translations.h"

using std::chrono::milliseconds;

/** For one step of the event loop. Commands are handled between them. */
static constexpr qint64 block_size = 256 * 1024;
static constexpr int blocks_per_step = 4;
/** What Qt keeps in memory if the disk is slower than the network. The server has to wait then. */
static constexpr qint64 network_buffer = 2 * 1024 * 1024;
/** GitHub needs one */
static constexpr int longest_redirection = 5;
/** New tries if the server has a problem, without anything new meanwhile. There is no limit if there is no network. */
static constexpr int most_busy_answers = 8;
/** How often everything can be thrown away because the server can't continue, it may cost the user money */
static constexpr int most_restarts = 3;
static constexpr milliseconds status_interval{500};
static constexpr milliseconds flush_interval{10000};

#pragma region Helpers

QString DownloadStatus::text() const {
    using Translations::translate;
    switch (failure) {
        case DownloadFailure::None:
            break;
        case DownloadFailure::InvalidRequest:
            return translate("The address of the download is not valid.");
        case DownloadFailure::NoEncryption:
            return translate("This device can't make secure connections.");
        case DownloadFailure::NoConnection:
            return translate("No connection to the server. The download goes on as soon as there is one.");
        case DownloadFailure::ServerBusy:
            return translate("The server has a problem or is too busy. Try again later.");
        case DownloadFailure::NotFound:
            return translate("The file is no longer on the server.");
        case DownloadFailure::Refused:
            return translate("The server refuses the download.");
        case DownloadFailure::Untrusted:
            return translate("The server can't be trusted. Check the date and the time of this device.");
        case DownloadFailure::UnsafeRedirect:
            return translate("The server leads to an address that is not secure.");
        case DownloadFailure::WrongFile:
            return translate("The file on the server is not the expected one, or it is damaged.");
        case DownloadFailure::NotContinued:
            return translate("The connection was lost several times, and the server can't continue the download.");
        case DownloadFailure::DiskFull:
            if (missing < 0) return translate("There is not enough free space.");
            return translate("There is not enough free space, %1 more are needed.")
                .arg(QLocale().formattedDataSize(missing));
        case DownloadFailure::WriteError:
            return translate("The file can't be saved. Check the storage.");
    }
    return {};
}

/** In seconds. What is this long ago counts about a third. */
static constexpr double speed_memory = 20;
static constexpr double shortest_measurement = 3;

void DownloadSpeed::add(qint64 bytes, double seconds) {
    if (seconds <= 0) return;
    const double keep = std::exp(-seconds / speed_memory);
    m_bytes = m_bytes * keep + static_cast<double>(bytes);
    m_seconds = m_seconds * keep + seconds;
    m_measured += seconds;
}

double DownloadSpeed::speed() const { return m_measured < shortest_measurement ? 0 : m_bytes / m_seconds; }

int DownloadSpeed::secondsLeft(qint64 bytes) const {
    constexpr double longest = 100 * 3600;
    if (speed() <= 0) return -1;
    const double ret = std::ceil(static_cast<double>(bytes) / speed());
    return ret > longest ? -1 : static_cast<int>(ret);
}

/** The proxy of the system, only for the downloads. QNetworkProxyFactory::setUseSystemConfiguration() would change it
 * for the whole program, also for a GPS receiver in the local network. */
class SystemProxy : public QNetworkProxyFactory {
   public:
    QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery &query) override {
        if (query.url().scheme() != "https") return {QNetworkProxy::NoProxy}; /* the server of a test */
        return systemProxyForQuery(query);
    }
};

/** Time of HTTP, always in this format and in English */
static QDateTime parse_date(const QByteArray &text) {
    QDateTime ret = QLocale::c().toDateTime(QString::fromLatin1(text.trimmed()), "ddd, dd MMM yyyy hh:mm:ss 'GMT'");
    ret.setTimeZone(QTimeZone::UTC);
    return ret;
}

/** On Windows a file can't be changed while another program has it open, like a virus scanner that checks it */
template <class Function>
static bool try_often(Function function) {
    constexpr int attempts = 10;
    for (int i = 1; !function(); i++) {
        if (i == attempts) return false;
        QThread::msleep(5 * static_cast<unsigned long>(i));
    }
    return true;
}

static bool remove_file(const QString &name) {
    return try_often([&] { return !QFile::exists(name) || QFile::remove(name); });
}

/** Another file with this name is replaced, there is always one of them */
static bool rename_file(const QString &from, const QString &to) {
    return try_often([&] {
        std::error_code error;
        std::filesystem::rename(QFileInfo(from).filesystemFilePath(), QFileInfo(to).filesystemFilePath(), error);
        return !error;
    });
}

/** Wait until everything is on the disk. QFile::flush() only gives it to the system. */
static bool sync_file(QFile &file) {
#ifdef Q_OS_WIN
    return _commit(file.handle()) == 0;
#else
    return fsync(file.handle()) == 0;
#endif
}

namespace {
/** Beside the partial file. If it is damaged or old, the download starts from the beginning. */
struct Note {
    /** What If-Range needs, see get_validator(). Empty if the download can't be continued. */
    QByteArray validator;
    qint64 flushed = 0; /**< This part was on the disk before the note was written */
};

struct ContentRange {
    qint64 first = -1;
    qint64 last = -1;
    qint64 size = -1; /**< -1 if the server doesn't know it */
};
}  // namespace

static QString note_name(const QString &partial) { return partial + ".json"; }
/** The next note before it replaces the last one */
static QString new_note_name(const QString &partial) { return partial + ".json.new"; }

static QJsonObject to_json(const DownloadRequest &request) {
    /* numbers are written as text, JSON only has the ones with a floating point */
    return {
        {"version", 1},
        {"url", request.url.toString(QUrl::FullyEncoded)},
        {"size", QString::number(request.size)},
        {"sha256", QString::fromLatin1(request.sha256.toLower())}};
}

static std::optional<Note> read_note(const QString &name, const DownloadRequest &request) {
    constexpr qint64 longest = 64 * 1024;
    QFile file(name);
    if (!file.open(QIODevice::ReadOnly)) return std::nullopt;
    QJsonObject root = QJsonDocument::fromJson(file.read(longest)).object();
    Note ret;
    ret.validator = root.take("validator").toString().toLatin1();
    ret.flushed = root.take("flushed").toString().toLongLong();
    if (root != to_json(request) || ret.flushed <= 0 || ret.flushed > request.size) return std::nullopt;
    if (ret.validator.isEmpty() && ret.flushed < request.size) return std::nullopt;
    return ret;
}

/** Like QSaveFile, but that would leave files with random names if the program is killed meanwhile */
static bool write_note(const QString &partial, const DownloadRequest &request, const Note &note) {
    QJsonObject root = to_json(request);
    root["validator"] = QString::fromLatin1(note.validator);
    root["flushed"] = QString::number(note.flushed);
    const QByteArray data = QJsonDocument(root).toJson();
    QFile file(new_note_name(partial));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Unbuffered)) return false;
    if (file.write(data) != data.size() || !sync_file(file)) return false;
    file.close();
    return rename_file(file.fileName(), note_name(partial));
}

/** @return "bytes 100-199/200", or "bytes *" + "/200" if the server hasn't got the range */
static std::optional<ContentRange> parse_range(const QByteArray &text) {
    static const QRegularExpression pattern(R"(^\s*bytes\s+(?:(\d{1,18})-(\d{1,18})|\*)/(?:(\d{1,18})|\*)\s*$)");
    const QRegularExpressionMatch match = pattern.match(QString::fromLatin1(text));
    if (!match.hasMatch()) return std::nullopt;
    const auto get = [&](int group) { return match.hasCaptured(group) ? match.captured(group).toLongLong() : -1; };
    return ContentRange{get(1), get(2), get(3)};
}

/**
 * @brief Get what identifies the version of a file for If-Range
 *
 * RFC 9110, 13.1.5: a weak entity tag can't be used, and a time only if there is no entity tag. The time has to be some
 * time before the answer (8.8.2.2), otherwise the file could have changed twice in that second.
 */
static QByteArray get_validator(const QNetworkReply &reply) {
    const QByteArray tag = reply.rawHeader("ETag").trimmed();
    if (!tag.isEmpty()) return tag.size() >= 2 && tag.startsWith('"') && tag.endsWith('"') ? tag : QByteArray();
    constexpr qint64 shortest = 60; /* in seconds, the two times can be from different clocks */
    const QByteArray text = reply.rawHeader("Last-Modified").trimmed();
    const QDateTime modified = parse_date(text), date = parse_date(reply.rawHeader("Date"));
    if (!modified.isValid() || !date.isValid() || modified.secsTo(date) < shortest) return {};
    return text;
}

/** @return How long the server wants us to wait, 0 if it doesn't say that */
static milliseconds get_retry_after(const QNetworkReply &reply) {
    const QByteArray text = reply.rawHeader("Retry-After").trimmed();
    bool is_number = false;
    qint64 seconds = text.toLongLong(&is_number);
    if (!is_number) {
        /* compared with the clock of the server, the one of the device can be wrong */
        const QDateTime time = parse_date(text), date = parse_date(reply.rawHeader("Date"));
        if (!time.isValid()) return {};
        seconds = (date.isValid() ? date : QDateTime::currentDateTimeUtc()).secsTo(time);
    }
    constexpr qint64 longest = 24 * 3600;
    return std::chrono::seconds(std::clamp<qint64>(seconds, 0, longest));
}

/** `http` is only possible for tests, and never after `https` */
static bool is_allowed(const QUrl &url, const QUrl &from, bool allows_local_http) {
    if (!url.isValid() || url.host().isEmpty()) return false;
    if (url.scheme() == "https") return true;
    const bool is_local = url.host() == "127.0.0.1" || url.host() == "localhost";
    return allows_local_http && url.scheme() == "http" && is_local && from.scheme() != "https";
}

#pragma endregion
#pragma region Worker

/**
 * @brief Does the work of a Downloader in its thread
 *
 * Everything is an event of that thread: the commands, the data of the network, and reading an existing part. Long work
 * is done in steps, so that a command never waits for more than one of them.
 *
 * Qt has another thread for the connection itself. It stops reading from it when #network_buffer is full.
 */
class DownloadWorker : public QObject {
    Q_OBJECT

   public:
    explicit DownloadWorker(DownloadOptions options);
    ~DownloadWorker() override { suspend(); }

    void start(int job, const DownloadRequest &request);
    void pause();
    void resume();
    void cancel(int job);
    /** For another thread: nothing more is written than the block that is being written */
    void stopWriting() { m_is_ending = true; }

   signals:
    void statusChanged(int job, const DownloadStatus &status);

   private:
    enum class Answer { Unknown, Useful, Handled };
    /** What isn't as expected, see wrongFile() */
    enum class Wrong {
        Answer,  /**< The size of another content. It says nothing about what is there. */
        Version, /**< The size of the file that a part is there of */
        Content  /**< What is there */
    };

    const DownloadOptions m_options;
    /* children, so that they come along to the thread */
    QTimer *const m_wait = new QTimer(this);
    QTimer *const m_silence = new QTimer(this);
    QTimer *const m_ticks = new QTimer(this); /**< For the status and for what has to get on the disk */
    QTimer *const m_steps = new QTimer(this); /**< Calls #m_next_step when there is nothing else to do */
    void (DownloadWorker::*m_next_step)() = nullptr;

    int m_job = 0;
    DownloadRequest m_request;
    DownloadStatus m_status;
    QString m_partial;

    QFile m_file; /**< The partial file, or the finished one while it is checked */
    /** Of the first #m_position bytes. The file on the disk isn't read again at the end. After a restart the existing
     * part is read instead: that is needed much less often, and Qt can't save the state of a hash. */
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    qint64 m_position = 0;
    qint64 m_checked_size = 0; /**< How much of #m_file has to be read before it goes on */
    Note m_note;
    QElapsedTimer m_last_flush;

    std::unique_ptr<QNetworkAccessManager> m_network; /**< Has to be created by the thread */
    QNetworkReply *m_reply = nullptr;
    Answer m_answer = Answer::Unknown;
    int m_redirections = 0;
    bool m_is_untrusted = false;
    QByteArray m_buffer;

    /* since something new has arrived */
    int m_trouble = 0; /**< All tries, for the delay */
    int m_busy = 0;    /**< Only the ones that end the download at some time, see #most_busy_answers */
    int m_wrong_answers = 0;

    qint64 m_newest = 0; /**< The highest position until now */
    int m_restarts = 0;
    int m_wrong_files = 0;
    std::atomic<bool> m_is_ending = false;

    DownloadSpeed m_speed;
    QElapsedTimer m_last_tick;
    qint64 m_counted = 0; /**< Bytes since #m_last_tick */

    bool isActive() const;
    void setState(DownloadState state, DownloadFailure failure = DownloadFailure::None);
    void sendStatus();
    void tick();
    void nextStep(void (DownloadWorker::*step)());

    void prepare();
    bool openPartial();
    void checkStep();
    void continuePartial();
    bool flush();
    void suspend();
    void removePartial();

    void connectFirst();
    void connectTo(const QUrl &url);
    void closeReply();
    void evaluateAnswer();
    void redirect();
    void useWholeFile();
    void useRange();
    void dataFollows();
    void dataStep();
    bool readBlock();
    void replyFinished();
    void silent();

    bool throwAway();
    void tryLater(DownloadFailure reason, milliseconds retry_after = milliseconds(0));
    void serverHasNotContinued();
    void wrongFile(Wrong what);
    void fail(DownloadFailure reason);
    void failToWrite();
    void complete();
    void finish();
};

DownloadWorker::DownloadWorker(DownloadOptions options) : m_options(std::move(options)) {
    m_wait->setSingleShot(true);
    m_silence->setSingleShot(true);
    m_silence->setInterval(m_options.longest_silence);
    m_ticks->setInterval(status_interval);
    m_steps->setSingleShot(true);
    connect(m_wait, &QTimer::timeout, this, &DownloadWorker::connectFirst);
    connect(m_silence, &QTimer::timeout, this, &DownloadWorker::silent);
    connect(m_ticks, &QTimer::timeout, this, &DownloadWorker::tick);
    connect(m_steps, &QTimer::timeout, this, [this] { (this->*m_next_step)(); });
}

bool DownloadWorker::isActive() const {
    return m_status.state == DownloadState::Checking || m_status.state == DownloadState::Downloading ||
           m_status.state == DownloadState::Waiting;
}

void DownloadWorker::nextStep(void (DownloadWorker::*step)()) {
    m_next_step = step;
    m_steps->start(0);
}

void DownloadWorker::setState(DownloadState state, DownloadFailure failure) {
    m_status.state = state;
    m_status.failure = failure;
    if (failure != DownloadFailure::DiskFull) m_status.missing = -1;
    const bool is_busy = state == DownloadState::Downloading || state == DownloadState::Checking;
    if (is_busy && !m_ticks->isActive()) m_ticks->start();
    if (!is_busy) m_ticks->stop();
    sendStatus();
}

void DownloadWorker::sendStatus() {
    /* what is read again after a restart counts from the beginning, otherwise the progress would go back and forth */
    m_status.received = std::max(m_position, m_checked_size);
    const bool is_moving = m_status.state == DownloadState::Downloading;
    m_status.speed = is_moving ? m_speed.speed() : 0;
    m_status.seconds_left = is_moving ? m_speed.secondsLeft(m_request.size - m_position) : -1;
    emit statusChanged(m_job, m_status);
}

void DownloadWorker::tick() {
    if (m_status.state == DownloadState::Downloading) {
        const double seconds = static_cast<double>(m_last_tick.restart()) / 1000;
        /* the time without a connection says nothing about the speed */
        if (m_answer == Answer::Useful) m_speed.add(m_counted, seconds);
        m_counted = 0;
        if (m_position > m_note.flushed && m_last_flush.durationElapsed() >= flush_interval && !flush())
            return failToWrite();
    }
    sendStatus();
}

#pragma endregion
#pragma region Commands

void DownloadWorker::start(int job, const DownloadRequest &request) {
    suspend();
    m_job = job;
    m_request = request;
    m_partial = request.file + ".partial";
    m_status = {};
    m_status.size = request.size;
    m_speed = {};
    prepare();
}

void DownloadWorker::pause() {
    if (!isActive()) return;
    suspend();
    setState(DownloadState::Paused);
}

void DownloadWorker::resume() {
    if (m_status.state == DownloadState::Waiting) {
        m_wait->stop();
        m_trouble = m_busy = m_wrong_answers = 0;
        connectFirst();
    }
    else if (m_status.state == DownloadState::Paused || m_status.state == DownloadState::Failed)
        prepare();
}

void DownloadWorker::cancel(int job) {
    m_job = job;
    if (m_status.state == DownloadState::Idle) return sendStatus();
    suspend();
    removePartial();
    /* the caller didn't know that it is finished, see Downloader::cancel() */
    if (m_status.state == DownloadState::Finished) remove_file(m_request.file);
    m_position = m_checked_size = 0;
    m_status = {};
    setState(DownloadState::Idle);
}

/** Stop everything. What is there is kept, and is on the disk afterwards. */
void DownloadWorker::suspend() {
    m_wait->stop();
    m_steps->stop();
    m_ticks->stop();
    closeReply();
    if (m_file.isOpen()) {
        if (m_file.fileName() == m_partial) flush();
        m_file.close();
    }
}

#pragma endregion
#pragma region Files

/** Find out what is there, and go on with it. After a pause it is the same as after a restart: the storage could have
 * been removed and changed meanwhile. */
void DownloadWorker::prepare() {
    m_trouble = m_busy = m_wrong_answers = m_restarts = m_wrong_files = 0;
    m_newest = m_position = m_checked_size = 0;
    m_hash.reset();
    m_note = {};
    constexpr int hash_size = 32;
    if (!is_allowed(m_request.url, QUrl(), m_options.allow_local_http) || m_request.size < 0 ||
        m_request.file.isEmpty() || m_request.sha256.size() != 2 * hash_size ||
        QByteArray::fromHex(m_request.sha256).size() != hash_size)
        return fail(DownloadFailure::InvalidRequest);

    const QFileInfo finished(m_request.file);
    if (finished.isFile() && finished.size() == m_request.size) {
        m_file.setFileName(m_request.file);
        if (m_file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) {
            m_checked_size = m_request.size;
            setState(DownloadState::Checking);
            return nextStep(&DownloadWorker::checkStep);
        }
    }
    continuePartial();
}

/** Read the next blocks of a file that was there before */
void DownloadWorker::checkStep() {
    bool is_readable = true;
    m_buffer.resize(block_size);
    for (int i = 0; i < blocks_per_step && is_readable && m_position < m_checked_size; i++) {
        const qint64 count = m_file.read(m_buffer.data(), std::min(block_size, m_checked_size - m_position));
        is_readable = count > 0;
        if (!is_readable) break;
        m_hash.addData(QByteArrayView(m_buffer.constData(), count));
        m_position += count;
    }
    if (is_readable && m_position < m_checked_size) return nextStep(&DownloadWorker::checkStep);
    if (!is_readable) qCWarning(lcCore) << "Can't read" << m_file.fileName() << m_file.errorString();

    if (m_file.fileName() == m_request.file) {
        m_file.close();
        if (is_readable && m_hash.result() == QByteArray::fromHex(m_request.sha256)) return finish();
        /* it is replaced when the right one is there */
        m_position = m_checked_size = 0;
        m_hash.reset();
        return continuePartial();
    }
    if (!is_readable && !throwAway()) return;
    m_newest = m_position;
    connectFirst();
}

/** Open the partial file, and read what it has */
void DownloadWorker::continuePartial() {
    if (!openPartial()) return failToWrite();
    m_last_flush.start();
    const qint64 free = QStorageInfo(QFileInfo(m_partial).path()).bytesAvailable();
    if (free >= 0 && free < m_request.size - m_checked_size) return failToWrite();
    if (m_checked_size == 0) return connectFirst();
    setState(DownloadState::Checking);
    nextStep(&DownloadWorker::checkStep);
}

bool DownloadWorker::openPartial() {
    m_file.setFileName(m_partial);
    const std::optional<Note> note = read_note(note_name(m_partial), m_request);
    /* What is behind the noted position may be missing or full of zeros after a power loss */
    const bool is_useful = note && QFileInfo(m_partial).size() >= note->flushed;
    /* first the note, it must not be there with something else in the file */
    if (!is_useful && !remove_file(note_name(m_partial))) return false;
    if (!m_file.open(QIODevice::ReadWrite | QIODevice::Unbuffered)) return false;
    if (!m_file.resize(is_useful ? note->flushed : 0)) return false;
    if (is_useful) m_note = *note;
    m_checked_size = m_note.flushed;
    return m_file.seek(0);
}

/** Write everything to the disk, and then how much that is. If that fails the file is closed. */
bool DownloadWorker::flush() {
    m_last_flush.start();
    if (m_position <= m_note.flushed) return true;
    if ((m_options.before_sync && !m_options.before_sync()) || !sync_file(m_file)) {
        /* Linux reports an error only once: the next call would succeed although the data is lost. So nobody may ask
         * again, and only what was noted before counts. */
        qCWarning(lcCore) << "Can't flush" << m_partial << "at" << m_position;
        m_file.close();
        m_position = m_note.flushed;
        return false;
    }
    m_note.flushed = m_position;
    /* only the rest since the last one is lost without it */
    if (!write_note(m_partial, m_request, m_note)) qCWarning(lcCore) << "Can't save" << note_name(m_partial);
    return true;
}

void DownloadWorker::removePartial() {
    m_file.close();
    for (const QString &name : {note_name(m_partial), new_note_name(m_partial), m_partial}) {
        if (!remove_file(name)) qCWarning(lcCore) << "Can't delete" << name;
    }
}

#pragma endregion
#pragma region Network

/** After a break it is always the address of the request, not the one where it has led to: that can be another server
 * by now, and addresses with a signature are only valid for some minutes. */
void DownloadWorker::connectFirst() {
    m_redirections = 0;
    connectTo(m_request.url);
}

/** Ask for the file, or for the rest of it */
void DownloadWorker::connectTo(const QUrl &url) {
    closeReply();
    if (m_position == m_request.size) return complete();
#if QT_CONFIG(ssl)
    const bool has_encryption = QSslSocket::supportsSsl();
#else
    const bool has_encryption = false;
#endif
    if (url.scheme() == "https" && !has_encryption) return fail(DownloadFailure::NoEncryption);

    if (!m_network) {
        m_network = std::make_unique<QNetworkAccessManager>();
        m_network->setProxyFactory(new SystemProxy);
    }
    QNetworkRequest request(url);
    /* Qt would forward to any encrypted address, but this has to know where it goes */
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    /* with HTTP/2 Qt asks for more data although its buffer is full, so all of a file could end up in the memory */
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    /* The size and the hash are the ones of the file as it is on the server. Qt doesn't unpack anything either if this
     * is set. */
    request.setRawHeader("Accept-Encoding", "identity");
    /* Qt would send the language of the user */
    request.setRawHeader("Accept-Language", "*");
    /* the same as all programs with Qt that don't set one */
    request.setRawHeader("User-Agent", "Mozilla/5.0");
    if (m_position > 0 && !m_note.validator.isEmpty()) {
        request.setRawHeader("Range", "bytes=" + QByteArray::number(m_position) + "-");
        request.setRawHeader("If-Range", m_note.validator);
    }

    m_answer = Answer::Unknown;
    m_is_untrusted = false;
    m_reply = m_network->get(request);
    m_reply->setReadBufferSize(network_buffer);
    connect(m_reply, &QNetworkReply::metaDataChanged, this, &DownloadWorker::evaluateAnswer);
    connect(m_reply, &QNetworkReply::readyRead, this, &DownloadWorker::dataStep);
    connect(m_reply, &QNetworkReply::finished, this, &DownloadWorker::replyFinished);
#if QT_CONFIG(ssl)
    connect(m_reply, &QNetworkReply::sslErrors, this, [this](const QList<QSslError> &errors) {
        for (const QSslError &error : errors) qCWarning(lcCore) << "Download:" << error.errorString();
        m_is_untrusted = true; /* Qt ends the connection, because nobody ignores the errors */
    });
#endif
    m_silence->start();
    if (m_status.state != DownloadState::Downloading) setState(DownloadState::Downloading);
}

void DownloadWorker::closeReply() {
    m_silence->stop();
    m_steps->stop();
    if (!m_reply) return;
    QNetworkReply *const reply = std::exchange(m_reply, nullptr);
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
}

/** The first line and the headers are there */
void DownloadWorker::evaluateAnswer() {
    if (!m_reply || m_answer != Answer::Unknown) return;
    const int code = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (code < 200) return;
    m_silence->start();
    m_answer = Answer::Handled;
    switch (code) {
        case 200:
            return useWholeFile();
        case 206:
            return useRange();
        case 301:
        case 302:
        case 303:
        case 307:
        case 308:
            return redirect();
        case 404:
        case 410:
            return fail(DownloadFailure::NotFound);
        case 416: {
            const auto range = parse_range(m_reply->rawHeader("Content-Range"));
            if (range && range->size >= 0 && range->size != m_request.size) return wrongFile(Wrong::Version);
            return serverHasNotContinued();
        }
        default:
            break;
    }
    qCWarning(lcCore) << "Download: the server answers with the status" << code;
    if (code == 408 || code == 429 || code >= 500)
        tryLater(DownloadFailure::ServerBusy, get_retry_after(*m_reply));
    else
        fail(DownloadFailure::Refused);
}

void DownloadWorker::redirect() {
    const QUrl target = m_reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
    const QUrl url = m_reply->url().resolved(target);
    if (target.isEmpty() || ++m_redirections > longest_redirection ||
        !is_allowed(url, m_reply->url(), m_options.allow_local_http))
        return fail(DownloadFailure::UnsafeRedirect);
    /* the whole address isn't logged, it can have a signature */
    qCDebug(lcCore) << "Download: goes on at" << url.host();
    connectTo(url);
}

/** @return -1 if the server doesn't say it */
static qint64 content_length(const QNetworkReply &reply) {
    bool is_number = false;
    const qint64 ret = reply.rawHeader("Content-Length").trimmed().toLongLong(&is_number);
    return is_number ? ret : -1;
}

void DownloadWorker::useWholeFile() {
    const qint64 length = content_length(*m_reply);
    if (length >= 0 && length != m_request.size) {
        qCWarning(lcCore) << "Download: the file has" << length << "bytes instead of" << m_request.size;
        return wrongFile(Wrong::Answer);
    }
    /* there is another file now, or the server doesn't know ranges */
    if (m_position > 0 && !throwAway()) return;
    m_note.validator = get_validator(*m_reply);
    dataFollows();
}

void DownloadWorker::useRange() {
    const auto range = parse_range(m_reply->rawHeader("Content-Range"));
    if (range && range->size >= 0 && range->size != m_request.size) return wrongFile(Wrong::Version);
    const QByteArray tag = m_reply->rawHeader("ETag").trimmed();
    const bool is_other_file = m_note.validator.startsWith('"') && !tag.isEmpty() && tag != m_note.validator;
    const qint64 length = content_length(*m_reply);
    const bool is_right = range && range->first == m_position && range->last >= range->first &&
                          range->last < m_request.size && !is_other_file &&
                          (length < 0 || length == range->last - range->first + 1);
    if (!is_right || m_note.validator.isEmpty()) return serverHasNotContinued();
    dataFollows();
}

void DownloadWorker::dataFollows() {
    m_answer = Answer::Useful;
    m_last_tick.start();
    m_counted = 0;
}

/** Write what has arrived */
void DownloadWorker::dataStep() {
    for (int i = 0; i < blocks_per_step; i++) {
        if (m_answer != Answer::Useful || !m_reply || m_reply->bytesAvailable() == 0) return;
        if (!readBlock()) return;
    }
    if (m_reply->bytesAvailable() > 0) nextStep(&DownloadWorker::dataStep);
}

/** @return `false` if this reply is of no use any more */
bool DownloadWorker::readBlock() {
    if (m_is_ending) return false;
    m_buffer.resize(block_size);
    const qint64 count = m_reply->read(m_buffer.data(), block_size);
    if (count <= 0) return false;
    if (count > m_request.size - m_position) {
        qCWarning(lcCore) << "Download: more than the expected" << m_request.size << "bytes";
        wrongFile(Wrong::Content);
        return false;
    }
    if (m_options.before_write) m_options.before_write();
    if (m_file.write(m_buffer.constData(), count) != count) {
        failToWrite();
        return false;
    }
    m_hash.addData(QByteArrayView(m_buffer.constData(), count));
    m_position += count;
    m_counted += count;
    if (m_position - m_note.flushed >= m_options.flush_size && !flush()) {
        failToWrite();
        return false;
    }
    /* a slow disk isn't the fault of the server, so it starts after that */
    m_silence->start();
    return true;
}

void DownloadWorker::replyFinished() {
    evaluateAnswer();
    /* it isn't much, the size of the buffer is limited */
    while (m_reply && m_answer == Answer::Useful && m_reply->bytesAvailable() > 0) {
        if (!readBlock()) return;
    }
    if (!m_reply || m_answer == Answer::Handled) return;
    if (m_answer == Answer::Useful && m_position == m_request.size) return complete();
    if (m_reply->error() != QNetworkReply::NoError)
        qCInfo(lcCore) << "Download: interrupted," << m_reply->error() << "at" << m_position;
    if (m_is_untrusted) return fail(DownloadFailure::Untrusted);
    switch (m_reply->error()) {
        case QNetworkReply::ProxyAuthenticationRequiredError:
            return fail(DownloadFailure::Refused);
        case QNetworkReply::SslHandshakeFailedError:
        case QNetworkReply::ProtocolFailure:
        case QNetworkReply::ProtocolInvalidOperationError:
            /* no HTTP or TLS, for example the page to log in to a public network */
            return tryLater(DownloadFailure::ServerBusy);
        default:
            return tryLater(DownloadFailure::NoConnection);
    }
}

void DownloadWorker::silent() {
    /* some servers don't close the connection at the end */
    if (m_answer == Answer::Useful && m_position == m_request.size) return complete();
    qCInfo(lcCore) << "Download: nothing arrives any more at" << m_position;
    tryLater(DownloadFailure::NoConnection);
}

#pragma endregion
#pragma region Ends and new tries

/** Start with an empty file. @return `false` if it has failed because of that */
bool DownloadWorker::throwAway() {
    qCInfo(lcCore) << "Download: starts again from the beginning instead of" << m_position;
    if (++m_restarts > most_restarts) {
        fail(DownloadFailure::NotContinued);
        return false;
    }
    m_position = m_checked_size = m_newest = 0;
    m_hash.reset();
    m_note = {};
    if (!remove_file(note_name(m_partial)) || !m_file.resize(0) || !m_file.seek(0)) {
        failToWrite();
        return false;
    }
    return true;
}

/** The answer doesn't fit to what is there, so that two different files would be joined */
void DownloadWorker::serverHasNotContinued() {
    closeReply();
    if (throwAway()) tryLater(DownloadFailure::NoConnection);
}

void DownloadWorker::tryLater(DownloadFailure reason, milliseconds retry_after) {
    closeReply();
    /* it can take long, and nobody knows when the power is switched off */
    if (!flush()) return failToWrite();
    if (m_position > m_newest) {
        m_newest = m_position;
        m_trouble = m_busy = m_wrong_answers = 0;
    }
    m_trouble++;
    if (reason == DownloadFailure::ServerBusy && ++m_busy > most_busy_answers) return fail(reason);
    constexpr int most_doublings = 20;
    const milliseconds growing = m_options.first_delay * (1 << std::min(m_trouble - 1, most_doublings));
    const double limited = static_cast<double>(std::min(growing, m_options.longest_delay).count());
    /* many devices lose a server at the same moment, they shouldn't all come back together */
    const double random = 0.5 + QRandomGenerator::global()->generateDouble() / 2;
    m_wait->start(std::max(
        milliseconds(static_cast<qint64>(limited * random)), std::min(retry_after, m_options.longest_retry_after)));
    setState(DownloadState::Waiting, reason);
}

/**
 * @brief The size or the hash is another one
 *
 * It is tried once more. The connection could have a fault, or an old file was in a cache.
 */
void DownloadWorker::wrongFile(Wrong what) {
    closeReply();
    int &count = what == Wrong::Answer ? m_wrong_answers : m_wrong_files;
    if (++count > 1) {
        /* for example a page that says that the server is repaired: up to 2 GB aren't deleted because of that */
        if (what != Wrong::Answer || m_position == 0) {
            removePartial();
            m_position = m_checked_size = 0;
        }
        return fail(DownloadFailure::WrongFile);
    }
    if (what == Wrong::Content && !throwAway()) return;
    tryLater(DownloadFailure::WrongFile);
}

void DownloadWorker::fail(DownloadFailure reason) {
    suspend();
    setState(DownloadState::Failed, reason);
    qCWarning(lcCore) << "Download failed:" << static_cast<int>(reason) << "at" << m_position << "of" << m_request.size;
}

/** Whatever has arrived until now is kept */
void DownloadWorker::failToWrite() {
    const QString error = m_file.errorString();
    const qint64 needed = m_request.size - std::max(m_position, m_checked_size);
    const QStorageInfo storage(QFileInfo(m_partial).path());
    const qint64 free = storage.isValid() ? storage.bytesAvailable() : -1;
    qCWarning(lcCore) << "Can't write" << m_partial << error << "- needed:" << needed << "free:" << free;
    const bool is_full = free >= 0 && free < needed;
    m_status.missing = is_full ? needed - free : -1;
    fail(is_full ? DownloadFailure::DiskFull : DownloadFailure::WriteError);
}

/** All bytes are there */
void DownloadWorker::complete() {
    closeReply();
    if (m_hash.result() != QByteArray::fromHex(m_request.sha256)) {
        qCWarning(lcCore) << "Download: wrong hash";
        return wrongFile(Wrong::Content);
    }
    if (!flush()) return failToWrite();
    m_file.close();
    if (!rename_file(m_partial, m_request.file)) return failToWrite();
    finish();
}

void DownloadWorker::finish() {
    removePartial();
    m_position = m_request.size;
    m_checked_size = 0;
    setState(DownloadState::Finished);
}

#pragma endregion
#pragma region Downloader

Downloader::Downloader(DownloadOptions options, QObject *parent)
    : QObject(parent), m_worker(new DownloadWorker(std::move(options))) {
    m_thread.setObjectName("download");
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &DownloadWorker::statusChanged, this, &Downloader::setStatus);
    /* the map and the guidance are more important */
    m_thread.start(QThread::LowPriority);
}

Downloader::~Downloader() {
    m_worker->stopWriting();
    /* after the commands that were given before, for example cancel() */
    QMetaObject::invokeMethod(m_worker, [] { QThread::currentThread()->quit(); }, Qt::QueuedConnection);
    m_thread.wait();
}

void Downloader::start(const DownloadRequest &request) {
    m_job++;
    m_status = {};
    m_status.size = request.size;
    QMetaObject::invokeMethod(
        m_worker, [worker = m_worker, job = m_job, request] { worker->start(job, request); }, Qt::QueuedConnection);
}

void Downloader::pause() { QMetaObject::invokeMethod(m_worker, &DownloadWorker::pause, Qt::QueuedConnection); }

void Downloader::resume() { QMetaObject::invokeMethod(m_worker, &DownloadWorker::resume, Qt::QueuedConnection); }

void Downloader::cancel() {
    if (m_status.state == DownloadState::Finished) return;
    m_job++;
    QMetaObject::invokeMethod(
        m_worker, [worker = m_worker, job = m_job] { worker->cancel(job); }, Qt::QueuedConnection);
}

void Downloader::setStatus(int job, const DownloadStatus &status) {
    if (job != m_job || status == m_status) return;
    m_status = status;
    emit statusChanged(m_status);
}

#pragma endregion

#include "downloader.moc"
