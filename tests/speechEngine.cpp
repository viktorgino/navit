/**
 * Programs for test_speech that take the place of a voice. They never make a sound.
 *
 * test_speech_engine write <file> <text>   adds the text to the file
 * test_speech_engine fail                  ends with an error
 * test_speech_engine wait <file>           writes its number into the file, and never ends
 * test_speech_engine speak <file> [...]    the protocol of docs/development/speech_engine.rst
 *
 * The last one writes into the file what it is asked for, with "|" for the end of a line, and "start" with its number.
 * It also writes "urgent" with the number of a text that the driver waits for.
 * The sound of a text is 10 ms for each letter. What it does wrong is in the options: "silent" never says that it is
 * ready, "greeting=<text>" says that instead of its first message, "stubborn" doesn't end when its input does. Or it is
 * in the text: "crash" and "nonsense" do it in the middle of the sound, "hang" never answers, "error" can't be spoken,
 * and "slow" waits for the file <file>.go before it answers.
 */

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

namespace {

constexpr int rate = 16000;

bool append(const QString &path, const QByteArray &line) {
    QFile file(path);
    return file.open(QIODevice::Append) && file.write(line + '\n') > 0;
}

void sleep() { std::this_thread::sleep_for(std::chrono::milliseconds(5)); }

void send(const QByteArray &data) {
    std::fwrite(data.constData(), 1, static_cast<std::size_t>(data.size()), stdout);
    std::fflush(stdout);
}

QByteArray json(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n'; }

int speak(const QString &log, const QStringList &options) {
#ifdef Q_OS_WIN
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    append(log, "start " + QByteArray::number(QCoreApplication::applicationPid()));
    QByteArray greeting = json({{"speech", 1}, {"rate", rate}, {"channels", 1}, {"language", QStringLiteral("en_GB")}});
    for (const QString &option : options)
        if (option.startsWith("greeting=")) greeting = option.sliced(9).toUtf8() + '\n';
    if (!options.contains("silent")) send(greeting);

    for (std::string line; std::getline(std::cin, line);) {
        const QJsonObject request = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        if (request.contains("stop")) {
            append(log, "stop " + QByteArray::number(request.value("stop").toInt()));
            continue;
        }
        const int number = request.value("say").toInt();
        const QString text = request.value("text").toString();
        if (request.value("urgent").toBool()) append(log, "urgent " + QByteArray::number(number));
        append(log, "say " + QString(text).replace('\n', '|').toUtf8());
        const auto sound = [&](qsizetype letters) {
            const QByteArray samples(letters * rate / 100 * 2, 'x');
            send(json({{"audio", number}, {"bytes", samples.size()}}) + samples);
        };
        if (text.contains("hang")) {
            while (true) sleep();
        }
        if (text.contains("slow")) {
            while (!QFile::exists(log + ".go")) sleep();
        }
        if (text.contains("error")) {
            send(json({{"end", number}, {"error", QStringLiteral("test")}}));
            continue;
        }
        sound(text.size() / 2);
        if (text.contains("crash")) std::_Exit(5);
        if (text.contains("nonsense")) send("Warning: this isn't JSON\n");
        sound(text.size() - text.size() / 2);
        send(json({{"end", number}}));
    }
    while (options.contains("stubborn")) sleep();
    return 0;
}

}  // namespace

int main(int argc, char *argv[]) {
    const QCoreApplication app(argc, argv);
    const QStringList arguments = QCoreApplication::arguments();
    const QString mode = arguments.value(1), file = arguments.value(2);
    if (mode == "write") return append(file, arguments.value(3).toUtf8()) ? 0 : 1;
    if (mode == "speak") return speak(file, arguments.sliced(3));
    if (mode == "wait") {
        if (!append(file, QByteArray::number(QCoreApplication::applicationPid()))) return 1;
        while (true) std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    return 3;
}
