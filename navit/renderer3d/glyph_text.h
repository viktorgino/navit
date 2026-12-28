#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include <QHash>
#include <QString>

#include "glyph_field.h"

/**
 * @brief The letters of a text and their places on a straight line
 *
 * In pixels of GlyphField::em. The line begins at (0, 0), and the letters are from left to right in the order they are
 * seen, whatever the direction of the script is.
 */
struct GlyphText {
    /** Letters that belong together, like one with its accents. They always stay together. */
    struct Cluster {
        float left = 0;
        float width = 0;
    };
    struct Glyph {
        std::shared_ptr<const GlyphField> field;
        float x = 0, y = 0;
        int cluster = 0;
    };

    std::vector<Cluster> clusters;
    std::vector<Glyph> glyphs; /**< In the order of the clusters, without spaces */
    float width = 0;
    float middle = 0;       /**< Height of the middle of the letters above the line */
    bool is_joined = false; /**< The letters touch each other, like in Arabic. They would come apart in a sharp bend. */

    /** The number of pixels for a text with a size on the screen */
    static double scale(double text_size) { return text_size / GlyphField::em; }
};

/**
 * @brief Turns texts into letters with the fonts of the system, for all scripts
 *
 * What was made is kept for the next time. It must not be used by two threads at the same time.
 */
class GlyphShaper {
   public:
    /** @param family The one of the program if it is empty */
    explicit GlyphShaper(QString family = {}) : m_family(std::move(family)) {}

    std::shared_ptr<const GlyphText> shape(const QString &text, bool is_bold = false);

    /** Number of letters that were made since this was created */
    int madeCount() const { return m_made_count; }

   private:
    QString m_family;
    int m_made_count = 0;
    QHash<std::pair<QString, bool>, std::shared_ptr<const GlyphText>> m_texts;
    /** By the font and the number of the letter in it. They exist for as long as a text uses them. */
    QHash<std::pair<QByteArray, quint32>, std::weak_ptr<const GlyphField>> m_fields;
};
