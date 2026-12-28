#include "glyph_text.h"

#include <algorithm>
#include <iterator>
#include <utility>

#include <QFont>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QGuiApplication>
#include <QRawFont>
#include <QTextLayout>
#include <QTextOption>

/** So many texts are kept, some thousand are visible in a large town */
static constexpr qsizetype max_texts = 4000;

/** Two threads have different objects for the same font, and the name alone can belong to several files */
static QByteArray font_key(const QRawFont &font) {
    return font.familyName().toUtf8() + '\n' + font.styleName().toUtf8() + '\n' + QByteArray::number(font.weight()) +
           '\n' + font.fontTable("head");
}

/** Scripts whose letters are connected by a line */
static bool is_joined_script(const QString &text) {
    return std::ranges::any_of(text, [](QChar c) {
        switch (c.script()) {
            case QChar::Script_Arabic:
            case QChar::Script_Syriac:
            case QChar::Script_Mongolian:
            case QChar::Script_Nko:
            case QChar::Script_Devanagari:
            case QChar::Script_Bengali:
            case QChar::Script_Gurmukhi:
                return true;
            default:
                return false;
        }
    });
}

std::shared_ptr<const GlyphText> GlyphShaper::shape(const QString &text, bool is_bold) {
    const std::pair key(text, is_bold);
    if (const auto it = m_texts.constFind(key); it != m_texts.constEnd()) return *it;
    if (m_texts.size() >= max_texts) {
        m_texts.clear();
        m_fields.removeIf([](auto it) { return it.value().expired(); });
    }

    QFont font = QGuiApplication::font();
    if (!m_family.isEmpty()) font.setFamily(m_family);
    font.setPixelSize(GlyphField::em);
    font.setHintingPreference(QFont::PreferNoHinting);
    if (is_bold) font.setWeight(QFont::DemiBold);

    auto ret = std::make_shared<GlyphText>();
    ret->is_joined = is_joined_script(text);
    const QFontMetricsF metrics(font);
    ret->middle = static_cast<float>(metrics.capHeight() > 0 ? metrics.capHeight() / 2 : GlyphField::em * 0.35);

    QTextLayout layout(text, font);
    QTextOption option;
    option.setWrapMode(QTextOption::NoWrap);
    option.setUseDesignMetrics(true);
    layout.setTextOption(option);
    layout.setCacheEnabled(true);
    layout.beginLayout();
    QTextLine line = layout.createLine();
    layout.endLayout();
    if (!line.isValid()) return m_texts[key] = std::move(ret);
    ret->width = static_cast<float>(line.naturalTextWidth());

    struct Shaped {
        GlyphText::Glyph glyph;
        qsizetype index; /**< Of the first character it belongs to */
        double left, right;
    };
    std::vector<Shaped> shaped;
    const double origin = line.x(), base = line.y() + line.ascent();
    const auto flags =
        QTextLayout::RetrieveGlyphIndexes | QTextLayout::RetrieveGlyphPositions | QTextLayout::RetrieveStringIndexes;
    for (const QGlyphRun &run : line.glyphRuns(-1, -1, flags)) {
        const QRawFont raw = run.rawFont();
        const QByteArray font_name = font_key(raw);
        const QList<quint32> glyphs = run.glyphIndexes();
        const QList<QPointF> positions = run.positions(), advances = raw.advancesForGlyphIndexes(glyphs);
        const QList<qsizetype> indices = run.stringIndexes();
        for (qsizetype i = 0; i < glyphs.size(); i++) {
            std::weak_ptr<const GlyphField> &known = m_fields[{font_name, glyphs[i]}];
            std::shared_ptr<const GlyphField> field = known.lock();
            if (!field) {
                known = field = GlyphField::create(raw.pathForGlyph(glyphs[i]));
                if (!field->isEmpty()) m_made_count++;
            }
            const double x = positions[i].x() - origin;
            shaped.push_back(
                {.glyph =
                     {.field = std::move(field),
                      .x = static_cast<float>(x),
                      .y = static_cast<float>(positions[i].y() - base)},
                 .index = i < indices.size() ? indices[i] : i,
                 .left = x,
                 .right = x + (i < advances.size() ? advances[i].x() : 0)});
        }
    }
    std::ranges::stable_sort(shaped, {}, &Shaped::left);

    /* An accent has the index of its letter, or no width of its own. Its place can be a bit before the letter. */
    qsizetype last_index = -1;
    double end = 0;
    for (Shaped &s : shaped) {
        const bool is_mark = s.right - s.left < 0.5 && !ret->clusters.empty();
        if (s.index != last_index && !is_mark) {
            ret->clusters.push_back({.left = static_cast<float>(s.left)});
            end = s.left;
        }
        if (!is_mark) last_index = s.index;
        end = std::max(end, s.right);
        ret->clusters.back().width = static_cast<float>(end) - ret->clusters.back().left;
        s.glyph.cluster = static_cast<int>(ret->clusters.size()) - 1;
        if (!s.glyph.field->isEmpty()) ret->glyphs.push_back(std::move(s.glyph));
    }
    return m_texts[key] = std::move(ret);
}
