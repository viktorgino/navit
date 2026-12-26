#pragma once

#include <memory>

#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QUrl>

/**
 * @brief How Navit loads files from the internet, the same for all of them
 *
 * Only with encryption, and nothing in a request tells who or where the user is, or which device it is.
 */
namespace DownloadRules {

/** How many times a server can lead to another address, GitHub needs one */
inline constexpr int longest_redirection = 5;

/**
 * @param from Where the address comes from if a server leads to it, otherwise an empty one
 * @param allows_local_http For tests: `http` on this computer, but never after `https`
 */
bool isAllowed(const QUrl &url, const QUrl &from, bool allows_local_http);

/** @return `false` if the address needs encryption and Qt has no library for it */
bool canConnect(const QUrl &url);

/** @brief Has to be called by the thread that uses it. It takes the proxy of the system. */
std::unique_ptr<QNetworkAccessManager> createNetwork();

/** @brief A request without cookies and redirects, and without anything about the user */
QNetworkRequest makeRequest(const QUrl &url);

}  // namespace DownloadRules
