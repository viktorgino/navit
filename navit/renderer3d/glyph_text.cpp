#include "glyph_text.h"

#include <algorithm>
#include <iterator>
#include <utility>

#include <QFont>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QGuiApplication>
#include <QRawFont>
#include <QTextBoundaryFinder>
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
        quint32 number; /**< In its font */
        double left, right;
    };
    /* Qt also tells which characters each letter belongs to, but not after the font has changed. A space is enough for
     * that if the usual font doesn't have the script. So it is asked for each character with its accents. */
    std::vector<std::vector<Shaped>> parts;
    const double origin = line.x(), base = line.y() + line.ascent();
    const auto flags = QTextLayout::RetrieveGlyphIndexes | QTextLayout::RetrieveGlyphPositions;
    QRawFont last_font;
    QByteArray font_name;
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    for (qsizetype start = 0, end; (end = finder.toNextBoundary()) > start; start = end) {
        std::vector<Shaped> part;
        for (const QGlyphRun &run : line.glyphRuns(static_cast<int>(start), static_cast<int>(end - start), flags)) {
            const QRawFont raw = run.rawFont();
            /* On a system without any fonts Qt has boxes instead of letters. They have no size, and Qt crashes if
             * somebody asks for the name of their font. */
            if (!raw.isValid() || raw.pixelSize() <= 0) continue;
            if (font_name.isEmpty() || raw != last_font) {
                font_name = font_key(raw);
                last_font = raw;
            }
            const QList<quint32> glyphs = run.glyphIndexes();
            const QList<QPointF> positions = run.positions(), advances = raw.advancesForGlyphIndexes(glyphs);
            for (qsizetype i = 0; i < glyphs.size() && i < positions.size(); i++) {
                std::weak_ptr<const GlyphField> &known = m_fields[{font_name, glyphs[i]}];
                std::shared_ptr<const GlyphField> field = known.lock();
                if (!field) {
                    known = field = GlyphField::create(raw.pathForGlyph(glyphs[i]));
                    if (!field->isEmpty()) m_made_count++;
                }
                const double x = positions[i].x() - origin;
                part.push_back(
                    {.glyph =
                         {.field = std::move(field),
                          .x = static_cast<float>(x),
                          .y = static_cast<float>(positions[i].y() - base)},
                     .number = glyphs[i],
                     .left = x,
                     .right = x + (i < advances.size() ? advances[i].x() : 0)});
            }
        }
        if (part.empty()) continue;
        /* a ligature is returned for each of its characters */
        const auto is_known = [&](const Shaped &shaped) {
            return !parts.empty() && std::ranges::any_of(parts.back(), [&](const Shaped &other) {
                return other.number == shaped.number && other.left == shaped.left && other.glyph.y == shaped.glyph.y;
            });
        };
        if (std::ranges::any_of(part, is_known)) {
            std::erase_if(part, is_known);
            std::ranges::move(part, std::back_inserter(parts.back()));
        }
        else {
            parts.push_back(std::move(part));
        }
    }
    const auto left_of = [](const std::vector<Shaped> &part) { return std::ranges::min(part, {}, &Shaped::left).left; };
    std::ranges::stable_sort(parts, {}, left_of);

    double end = 0;
    for (std::vector<Shaped> &part : parts) {
        const double left = left_of(part), right = std::ranges::max(part, {}, &Shaped::right).right;
        /* an accent without a width of its own stays with the letter before it */
        if (right - left >= 0.5 || ret->clusters.empty()) {
            ret->clusters.push_back({.left = static_cast<float>(left)});
            end = left;
        }
        end = std::max(end, right);
        ret->clusters.back().width = static_cast<float>(end) - ret->clusters.back().left;
        for (Shaped &shaped : part) {
            shaped.glyph.cluster = static_cast<int>(ret->clusters.size()) - 1;
            if (!shaped.glyph.field->isEmpty()) ret->glyphs.push_back(std::move(shaped.glyph));
        }
    }
    return m_texts[key] = std::move(ret);
}
