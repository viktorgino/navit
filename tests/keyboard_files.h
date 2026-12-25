#pragma once

#include <QByteArray>
#include <QFile>
#include <QString>

/** The file of a layout that comes with Navit */
inline QString keyboard_file(const QString &name) {
    return QStringLiteral(NAVIT_TEST_CONFIG_DIR "/navit_keyboard_%1.json").arg(name);
}
inline QByteArray read_keyboard(const QString &name) {
    QFile file(keyboard_file(name));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/** As nobody would type: an alphabet that doesn't exist, from right to left, with a letter of two characters */
inline QByteArray invented_keyboard() {
    return R"({"name": "Invented", "languages": ["xx"], "pages": [
        {"name": "one", "rows": [
            ["ש","נ","ב","ג","ק","כ","ע","י","ן","ח","ل","ك"],
            ["ф","ы","в","а","п","р","о","л","д","ж","э"],
            [{"page": "two", "label": "ABC"}, {"gap": 0.5}, "lj", {"text": "ß", "label": "sz", "width": 1.5},
             {"action": "backspace", "width": 3}],
            [{"page": "three", "label": "1"}, {"text": " ", "width": 8}, {"action": "hide"}]]},
        {"name": "two", "rows": [["Ф","Ы"], [{"page": "one", "label": "abc"}]]},
        {"name": "three", "numbers": true, "rows": [["1","2","3"], ["4","5","6"], ["7","8","9"], ["0"],
            [{"page": "one", "label": "abc"}, {"action": "enter"}]]}]})";
}
