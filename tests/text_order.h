#pragma once

#include <QGlyphRun>
#include <QGuiApplication>
#include <QTextLayout>
#include <QTextLine>
#include <QTextOption>
#include <algorithm>

/** @return Where a word begins on the screen, from the left edge. The line is as wide as it needs. */
inline double place_of(const QString &line, const QString &word) {
    QTextLayout layout(line, QGuiApplication::font());
    QTextOption option;
    option.setTextDirection(Qt::LayoutDirectionAuto);
    layout.setTextOption(option);
    layout.beginLayout();
    QTextLine only = layout.createLine();
    layout.endLayout();
    const int first = static_cast<int>(line.indexOf(word));
    if (first < 0) qFatal("The word isn't in the line");
    double ret = only.x() + only.naturalTextWidth();
    for (const QGlyphRun &run : only.glyphRuns(first, static_cast<int>(word.size()))) {
        for (const QPointF &letter : run.positions()) ret = std::min(ret, letter.x());
    }
    return ret;
}
