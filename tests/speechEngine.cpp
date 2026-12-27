/**
 * A program for test_speech that takes the place of a voice. It never makes a sound.
 *
 * test_speech_engine write <file> <text>   adds the text to the file
 * test_speech_engine fail                  ends with an error
 * test_speech_engine wait <file>           writes its number into the file, and never ends
 */

#include <chrono>
#include <thread>

#include <QCoreApplication>
#include <QFile>
#include <QStringList>

namespace {

bool append(const QString &path, const QByteArray &line) {
    QFile file(path);
    return file.open(QIODevice::Append) && file.write(line + '\n') > 0;
}

}  // namespace

int main(int argc, char *argv[]) {
    const QCoreApplication app(argc, argv);
    const QStringList arguments = QCoreApplication::arguments();
    const QString mode = arguments.value(1);
    if (mode == "write") return append(arguments.value(2), arguments.value(3).toUtf8()) ? 0 : 1;
    if (mode == "wait") {
        if (!append(arguments.value(2), QByteArray::number(QCoreApplication::applicationPid()))) return 1;
        while (true) std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    return 3;
}
