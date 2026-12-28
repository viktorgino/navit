#pragma once

#include <algorithm>

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QUrl>

#include "NavitSpeechPlugin.h"
#include "file_server.h"
#include "published_package.h"
#include "tiny_voice.h"

namespace TinyVoice {

/** Takes the place of a program with a voice, nobody hears it */
class SilentVoice : public NavitSpeechBackend {
   public:
    const QStringList arguments;
    const QString output;
    QStringList said;
    int number = 0;
    double rate = 0;
    bool is_ready = false, ends_at_once = true;

    SilentVoice(QStringList arguments, QString output) : arguments(std::move(arguments)), output(std::move(output)) {}

    QString name() const override { return QStringLiteral("silent"); }
    bool isAvailable() const override { return is_ready; }
    void say(int n, const QString &text) override {
        number = n;
        said << text;
    }
    void setRate(double value) override { rate = value; }
    void end() override {
        if (ends_at_once) NavitSpeechBackend::end();
    }
    void becomeReady() {
        is_ready = true;
        emit availabilityChanged();
        QCoreApplication::processEvents();
    }
    void finish() {
        emit finished(number);
        QCoreApplication::processEvents();
    }
};

/** @brief A server with voices and the list of them */
struct Server {
    FileServer http;
    Publishing::Key key = Publishing::Key::example(1);
    bool is_known = true;
    qint64 number = 0;
    QJsonArray voices;

    const QUrl address = http.url("/v/voices.json"); /**< Also when the server is gone */
    static QByteArray folder(const Package &package) {
        return (package.manifest["voice"].toString() + '-' + QString::number(package.manifest["build"].toInteger()))
            .toLatin1();
    }
    void publish(const Package &package) {
        const QByteArray path = "/v/" + folder(package) + '/';
        http.files[path + "manifest.json"] = package.json();
        for (const auto &[name, data] : package.files) http.files[path + name.toLatin1()] = data;
        for (qsizetype i = 0; i < voices.size(); i++) {
            if (voices[i].toObject()["voice"] == package.manifest["voice"]) voices.removeAt(i--);
        }
        voices.append(offer(package, folder(package)));
        writeList();
    }
    void writeList() {
        const QByteArray json = QJsonDocument(list(voices, ++number)).toJson();
        http.files["/v/voices.json"] = json;
        http.files["/v/voices.json.sig"] = key.sign(json);
        http.files.remove("/v/voices.json.pub");
        if (!is_known) http.files["/v/voices.json.pub"] = key.open;
    }
    /** How often a file was asked for */
    qsizetype count(const QByteArray &end) const {
        return std::ranges::count_if(http.requests, [&](const auto &request) { return request.path.endsWith(end); });
    }
};

}  // namespace TinyVoice
