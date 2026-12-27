#pragma once

#include <utility>
#include <vector>

#include <QByteArray>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QTest>

#include <monocypher-ed25519.h>
#include <zstd.h>

#include "file_server.h"
#include "package_folder.h"

/** @brief What a maker of maps needs to offer them on a server, on its own and not with the code of Navit */
namespace Publishing {

inline QByteArray sha256(const QByteArray &data) {
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}

/**
 * @brief A key that signs. **All of them are public**: they are the examples of RFC 8032, chapter 7.1.
 *
 * So nobody can use one of these for real maps by mistake, and Navit must never know one of them.
 */
struct Key {
    QByteArray secret, open; /**< Both have 32 bytes */

    static Key example(int number) {
        const auto key = [](const char *secret, const char *open) {
            return Key{QByteArray::fromHex(secret), QByteArray::fromHex(open)};
        };
        switch (number) {
            case 1:
                return key(
                    "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
                    "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
            case 2:
                return key(
                    "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
                    "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c");
            default:
                return key(
                    "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
                    "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025");
        }
    }

    QByteArray sign(const QByteArray &data) const {
        const auto bytes = [](const QByteArray &array) {
            return reinterpret_cast<const std::uint8_t *>(array.constData());
        };
        std::uint8_t seed[32], pair[64], unused[32];
        std::copy_n(bytes(secret), 32, seed);
        crypto_ed25519_key_pair(pair, unused, seed);
        QByteArray ret(64, Qt::Uninitialized);
        crypto_ed25519_sign(
            reinterpret_cast<std::uint8_t *>(ret.data()), pair, bytes(data), static_cast<std::size_t>(data.size()));
        return ret;
    }
};

/** @param window The logarithm of it, 0 for a usual one */
inline QByteArray compress(const QByteArray &data, int window = 0) {
    ZSTD_CCtx *const context = ZSTD_createCCtx();
    if (window) ZSTD_CCtx_setParameter(context, ZSTD_c_windowLog, window);
    ZSTD_CCtx_setPledgedSrcSize(context, static_cast<unsigned long long>(data.size()));
    /* otherwise a small file always has a small window */
    if (window) ZSTD_CCtx_setPledgedSrcSize(context, ZSTD_CONTENTSIZE_UNKNOWN);
    QByteArray ret(static_cast<qsizetype>(ZSTD_compressBound(static_cast<std::size_t>(data.size()))) + 100, 0);
    ZSTD_inBuffer in{data.constData(), static_cast<std::size_t>(data.size()), 0};
    ZSTD_outBuffer out{ret.data(), static_cast<std::size_t>(ret.size()), 0};
    if (window) ZSTD_compressStream2(context, &out, &in, ZSTD_e_flush);
    ZSTD_compressStream2(context, &out, &in, ZSTD_e_end);
    ret.truncate(static_cast<qsizetype>(out.pos));
    ZSTD_freeCCtx(context);
    return ret;
}

/** @brief The files of a package as they are on a server */
struct Package {
    PackageFolder folder;
    /** With their names. A test can change them before they are published. */
    std::vector<std::pair<QByteArray, QByteArray>> files;

    explicit Package(PackageFolder content = PackageFolder()) : folder(std::move(content)) { pack(); }

    /** @brief Compress the parts and describe them. Has to be called again if they have changed. */
    void pack() {
        folder.describeFiles();
        files.clear();
        const char *const names[] = {"tiles.pmtiles", "search.sqlite.zst", "routing-car.tar.zst"};
        int i = 0;
        for (const auto &[name, data] : folder.files()) {
            const QByteArray packed = i == 0 ? *data : compress(*data);
            const QString part = QString("parts.%1.").arg(i);
            folder.set(part + "installed.sha256", QString::fromLatin1(sha256(*data)));
            folder.set(
                part + "download", QJsonObject{
                                       {"name", names[i]},
                                       {"size", packed.size()},
                                       {"sha256", QString::fromLatin1(sha256(packed))},
                                       {"compression", i == 0 ? "none" : "zstd"}});
            files.emplace_back(names[i], packed);
            i++;
        }
    }

    QByteArray manifest() const { return QJsonDocument(folder.manifest).toJson(); }
    QString region() const { return folder.get("region").toString(); }
    qint64 build() const { return folder.get("build").toInteger(); }

    /**
     * @brief The entry of a catalog
     * @param signer `nullptr` without a signature
     * @param is_known Without the key of the maker
     */
    QJsonObject entry(const Key *signer, bool is_known = true) const {
        const QByteArray json = manifest();
        QJsonObject description{
            {"url", QString("%1-%2/manifest.json").arg(region()).arg(build())},
            {"size", json.size()},
            {"sha256", QString::fromLatin1(sha256(json))}};
        if (signer) description["signature"] = QString::fromLatin1(signer->sign(json).toHex());
        if (signer && !is_known) description["key"] = QString::fromLatin1(signer->open.toHex());
        qint64 download = json.size();
        for (const auto &[name, data] : files) download += data.size();
        qint64 installed = json.size();
        for (const auto &[name, data] : folder.files()) installed += data->size();
        return {
            {"region", region()},
            {"name", folder.get("name")},
            {"build", build()},
            {"bounds", QJsonArray{11, 48, 12, 49}},
            {"min_navit", "0.6.0"},
            {"manifest", description},
            {"kinds", QJsonArray{QJsonObject{{"kind", "car"}, {"download", download}, {"installed", installed}}}}};
    }
};

/** @brief A file in a tar, or something else that can be there */
struct TarEntry {
    QByteArray name, data = {};
    char type = '0'; /**< `5` for a folder, `2` for a link */
    QByteArray link = {};
};

/** @brief Written here and not with a library, so that a test can do it in a wrong way */
inline QByteArray tar(const std::vector<TarEntry> &entries) {
    QByteArray ret;
    for (const TarEntry &entry : entries) {
        QByteArray header(512, 0);
        const auto put = [&](qsizetype position, const QByteArray &text) {
            header.replace(position, text.size(), text);
        };
        const auto octal = [](qint64 number, int digits) {
            return QByteArray::number(number, 8).rightJustified(digits, '0');
        };
        put(0, entry.name.left(100));
        put(100, "0000644");
        put(108, "0000000");
        put(116, "0000000");
        put(124, octal(entry.data.size(), 11));
        put(136, octal(1'790'000'000, 11));
        put(148, "        ");
        header[156] = entry.type;
        put(157, entry.link);
        put(257, QByteArray(
                     "ustar\0"
                     "00",
                     8));
        qint64 sum = 0;
        for (const char c : std::as_const(header)) sum += static_cast<unsigned char>(c);
        put(148, octal(sum, 6) + QByteArray("\0 ", 2));
        ret += header + entry.data;
        ret += QByteArray((512 - entry.data.size() % 512) % 512, 0);
    }
    return ret + QByteArray(1024, 0);
}

/**
 * @brief The entries of a single file with a whole package, for tar()
 *
 * @param signer `nullptr` without a signature
 * @param is_known Without the key of the maker
 */
inline std::vector<TarEntry> waypack(const Package &package, const Key *signer, bool is_known = true) {
    std::vector<TarEntry> ret{{"manifest.json", package.manifest()}};
    if (signer) ret.push_back({"manifest.json.sig", signer->sign(package.manifest())});
    if (signer && !is_known) ret.push_back({"manifest.json.pub", signer->open});
    for (const auto &[name, data] : package.files) ret.push_back({name, data});
    return ret;
}

/** @brief A server with packages and a list of them */
struct Server {
    FileServer http;
    Key key = Key::example(1); /**< For all packages, and for the catalog */
    bool is_known = true;      /**< Otherwise Navit gets the key of the maker too */
    bool is_signed = true;     /**< The packages. The catalog always is. */
    qint64 number = 0;         /**< Of the last catalog */
    QJsonArray regions;

    QUrl address() const { return http.url("/maps/catalog.json"); }

    /** @brief Offer a package instead of the last one of the region. The old files stay there. */
    void publish(const Package &package) {
        const QByteArray folder =
            "/maps/" + package.region().toLatin1() + '-' + QByteArray::number(package.build()) + '/';
        http.files[folder + "manifest.json"] = package.manifest();
        for (const auto &[name, data] : package.files) http.files[folder + name] = data;
        for (qsizetype i = 0; i < regions.size(); i++) {
            if (regions[i].toObject()["region"] == package.region()) regions.removeAt(i--);
        }
        regions.append(package.entry(is_signed ? &key : nullptr, is_known));
        writeCatalog();
    }
    void writeCatalog() {
        const QJsonObject catalog{{"format", "waypack-catalog"},       {"version", "1.0"},   {"number", ++number},
                                  {"created", "2026-12-20T10:00:00Z"}, {"maker", "Testers"}, {"regions", regions}};
        setCatalog(QJsonDocument(catalog).toJson());
    }
    void setCatalog(const QByteArray &json) {
        http.files["/maps/catalog.json"] = json;
        http.files["/maps/catalog.json.sig"] = key.sign(json);
        http.files.remove("/maps/catalog.json.pub");
        if (!is_known) http.files["/maps/catalog.json.pub"] = key.open;
    }
};

}  // namespace Publishing
