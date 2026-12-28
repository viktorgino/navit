#include "core/voice_engine.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

QStringList VoiceEngine::argumentsFor(const VoicePackage &voice) const {
    QStringList ret = arguments;
    if (!voice.speaker.isEmpty()) ret << QStringLiteral("--speaker=") + voice.speaker;
    return ret << voice.pathOf(VoicePackage::modelFile);
}

VoiceEngine VoiceEngine::find(const VoiceEngine &configured, const QString &folder) {
    const auto is_program = [](const QString &path) {
        const QFileInfo file(path);
        return file.isFile() && file.isExecutable();
    };
    if (!configured.isEmpty()) {
        VoiceEngine ret = configured;
        /* a name without a path is somewhere in PATH */
        if (QFileInfo(ret.program).fileName() == ret.program)
            ret.program = QStandardPaths::findExecutable(ret.program);
        else if (!is_program(ret.program))
            ret.program = QStandardPaths::findExecutable(
                QFileInfo(ret.program).fileName(), {QFileInfo(ret.program).absolutePath()});
        return ret;
    }
    const QString name = QLatin1String(programName);
    if (!folder.isEmpty()) {
#ifdef Q_OS_WIN
        const QStringList programs{name + QStringLiteral(".exe")}, pythons{"Scripts/python.exe", "python.exe"};
#else
        const QStringList programs{name}, pythons{"bin/python3", "bin/python"};
#endif
        const QDir dir(folder);
        for (const QString &program : programs) {
            if (is_program(dir.filePath(program))) return {.program = dir.filePath(program), .arguments = {}};
        }
        const QString script = dir.filePath(QStringLiteral("piper_engine.py"));
        for (const QString &python : pythons) {
            /* "-I": nothing of the user or of the current folder changes what is loaded */
            if (QFileInfo(script).isFile() && is_program(dir.filePath(python)))
                return {.program = dir.filePath(python), .arguments = {"-I", script}};
        }
    }
    return {.program = QStandardPaths::findExecutable(name), .arguments = {}};
}
