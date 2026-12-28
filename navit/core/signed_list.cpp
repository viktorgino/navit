#include "core/signed_list.h"

#include <algorithm>
#include <utility>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

#include "core/disk_files.h"
#include "core/signature.h"

#pragma region List

std::optional<SignedList> SignedList::check(
    const QByteArray &json, const QByteArray &signature, const QByteArray &key,
    const std::vector<QByteArray> &more_keys) {
    const auto fits = [&](const QByteArray &known) { return Signature::fits(json, signature, known); };
    const bool is_known = std::ranges::any_of(Signature::knownKeys(), fits) || std::ranges::any_of(more_keys, fits);
    if (!is_known && !fits(key)) return std::nullopt;
    return SignedList{.json = json, .signature = signature, .key = is_known ? QByteArray() : key.toHex()};
}

std::optional<SignedList> SignedList::readFile(
    const QString &file, const QUrl &url, qint64 max_size, const std::vector<QByteArray> &more_keys) {
    QFile source(file);
    if (!source.open(QIODevice::ReadOnly) || source.size() > 2 * max_size) return std::nullopt;
    const QJsonObject last = QJsonDocument::fromJson(source.readAll()).object();
    const auto bytes = [&](const char *name) {
        return QByteArray::fromBase64(last[QLatin1String(name)].toString().toLatin1());
    };
    if (last["url"].toString() != url.toString(QUrl::FullyEncoded)) return std::nullopt;
    return check(bytes("catalog"), bytes("signature"), bytes("key"), more_keys);
}

bool SignedList::writeFile(const QString &file, const QUrl &url) const {
    const QJsonObject content{
        {"version", 1},
        {"url", url.toString(QUrl::FullyEncoded)},
        {"catalog", QString::fromLatin1(json.toBase64())},
        {"signature", QString::fromLatin1(signature.toBase64())},
        {"key", QString::fromLatin1(QByteArray::fromHex(key).toBase64())}};
    const QString next = file + QStringLiteral(".new");
    return QDir().mkpath(QFileInfo(file).path()) &&
           DiskFiles::write(next, QJsonDocument(content).toJson(QJsonDocument::Compact)) &&
           DiskFiles::rename(next, file);
}

#pragma endregion
#pragma region Loader

SignedListLoader::SignedListLoader(DownloadOptions options, std::vector<QByteArray> more_keys, QObject *parent)
    : QObject(parent), m_more_keys(std::move(more_keys)), m_download(std::move(options)) {
    m_checker.setMaxThreadCount(1);
    m_checker.setObjectName("signature");
    connect(&m_download, &SmallDownload::finished, this, &SignedListLoader::loaded);
}

SignedListLoader::~SignedListLoader() { m_checker.waitForDone(); }

void SignedListLoader::start(const QUrl &url, qint64 max_size) {
    m_url = url;
    m_max_size = max_size;
    m_is_second = false;
    load(File::List);
}

void SignedListLoader::load(File file) {
    m_file = file;
    QUrl url = m_url;
    if (file == File::List)
        m_key.clear();
    else
        url.setPath(url.path() + QLatin1String(file == File::Signature ? ".sig" : ".pub"));
    m_download.start(url, file == File::List ? m_max_size : 1000);
}

void SignedListLoader::loaded(DownloadFailure failure, const QByteArray &data) {
    if (failure != DownloadFailure::None) {
        MapProblem problem = MapFailure::Download;
        problem.download = failure;
        if (failure == DownloadFailure::NotFound && m_file == File::Signature) problem = MapFailure::Unsigned;
        if (failure == DownloadFailure::NotFound && m_file == File::Key) problem = MapFailure::WrongSignature;
        emit finished(problem, {});
        return;
    }
    switch (m_file) {
        case File::List:
            m_json = data;
            return load(File::Signature);
        case File::Signature:
            m_signature = data;
            break;
        case File::Key:
            m_key = data;
            break;
    }
    check();
}

/** The list can have some MB, so another thread does it */
void SignedListLoader::check() {
    m_checker.start([this, json = m_json, signature = m_signature, key = m_key] {
        QMetaObject::invokeMethod(
            this, [this, list = SignedList::check(json, signature, key, m_more_keys)] { checked(list); },
            Qt::QueuedConnection);
    });
}

void SignedListLoader::checked(const std::optional<SignedList> &list) {
    if (list) {
        emit finished({}, *list);
        return;
    }
    /* The one of Navit has no key there. A new list could also have been published just now, between the files. */
    if (m_file == File::Signature) return load(File::Key);
    if (!std::exchange(m_is_second, true)) return load(File::List);
    emit finished(MapFailure::WrongSignature, {});
}

#pragma endregion
