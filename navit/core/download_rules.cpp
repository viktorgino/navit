#include "core/download_rules.h"

#include <QNetworkProxy>
#if QT_CONFIG(ssl)
#include <QSslSocket>
#endif

namespace {

/** The proxy of the system, only for the downloads. QNetworkProxyFactory::setUseSystemConfiguration() would change it
 * for the whole program, also for a GPS receiver in the local network. */
class SystemProxy : public QNetworkProxyFactory {
   public:
    QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery &query) override {
        if (query.url().scheme() != "https") return {QNetworkProxy::NoProxy}; /* the server of a test */
        return systemProxyForQuery(query);
    }
};

}  // namespace

bool DownloadRules::isAllowed(const QUrl &url, const QUrl &from, bool allows_local_http) {
    if (!url.isValid() || url.host().isEmpty()) return false;
    if (url.scheme() == "https") return true;
    const bool is_local = url.host() == "127.0.0.1" || url.host() == "localhost";
    return allows_local_http && url.scheme() == "http" && is_local && from.scheme() != "https";
}

bool DownloadRules::canConnect(const QUrl &url) {
#if QT_CONFIG(ssl)
    const bool has_encryption = QSslSocket::supportsSsl();
#else
    const bool has_encryption = false;
#endif
    return has_encryption || url.scheme() != "https";
}

std::unique_ptr<QNetworkAccessManager> DownloadRules::createNetwork() {
    auto ret = std::make_unique<QNetworkAccessManager>();
    ret->setProxyFactory(new SystemProxy);
    return ret;
}

QNetworkRequest DownloadRules::makeRequest(const QUrl &url) {
    QNetworkRequest ret(url);
    /* Qt would forward to any encrypted address, but this has to know where it goes */
    ret.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    /* with HTTP/2 Qt asks for more data although its buffer is full, so all of a file could end up in the memory */
    ret.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    ret.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    ret.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    ret.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    /* The size and the hash are the ones of the file as it is on the server. Qt doesn't unpack anything either if this
     * is set. */
    ret.setRawHeader("Accept-Encoding", "identity");
    /* Qt would send the language of the user */
    ret.setRawHeader("Accept-Language", "*");
    /* the same as all programs with Qt that don't set one */
    ret.setRawHeader("User-Agent", "Mozilla/5.0");
    return ret;
}
