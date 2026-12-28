#pragma once

#include <memory>
#include <vector>

#include <QByteArray>
#include <QPointF>

#include "glyph_atlas.h"
#include "label_selection.h"
#include "map_camera.h"

/**
 * @brief The letters and shields of a picture, for a renderer
 *
 * It is one mesh of rectangles, each with a part of the texture. Nothing changes it later, so that it can be given to
 * another thread.
 */
struct LabelMesh {
    struct Vertex {
        float x, y;      /**< On the screen in the pixels of the user interface */
        float u, v;      /**< The place in the texture, 1 is its end */
        quint8 color[4]; /**< Not multiplied by its alpha */
        float scale;     /**< Pixels of the screen for the largest distance that the texture knows */
        float edge;      /**< How far outside of the real edge it is drawn, in the same pixels */
    };
    QByteArray vertices; /**< Four of them for each rectangle */
    int rectangles = 0;
    std::shared_ptr<const GlyphAtlas::Content> glyphs;
};

/**
 * @brief The names and numbers along the streets that are shown now
 *
 * select_labels() finds a place on the street for each of them a few times per second. This keeps them there while the
 * camera moves, for each picture. What would overlap something more important disappears at once.
 *
 * The time is given in seconds by the caller. Only for one thread.
 */
class StreetLabels {
   public:
    /** Something that has disappeared stays away for so many seconds */
    static constexpr double pause = 1.2;
    /** Time to appear and to disappear in seconds */
    static constexpr double appearing = 0.15, disappearing = 0.12;

    /** Another label that is drawn by somebody else */
    struct Other {
        QRectF box;
        int rank = 0; /**< See LabelChoice::Label */
    };

    /** @param atlas The size of the texture for the letters at the beginning */
    explicit StreetLabels(QSize atlas = GlyphAtlas::default_size) : m_atlas(atlas) {}

    /** What is shown now, for the next request */
    void addTo(LabelRequest &request) const;
    /** @brief Show what was chosen. The camera can have moved meanwhile.
     * @param others The labels that are there now, with the new ranks
     * @return Whether everything is there. Something else can be chosen for its place otherwise. */
    bool apply(
        const LabelChoice &choice, const MapCamera &camera, const std::vector<Other> &others,
        const std::vector<QRectF> &obstacles, double now);
    /**
     * @brief Move everything to its place for a camera
     *
     * @return The indices of the others that would overlap something more important on the screen, they have to
     * disappear. They are in the order of the list.
     */
    std::vector<std::size_t> update(
        const MapCamera &camera, const std::vector<Other> &others, const std::vector<QRectF> &obstacles, double now);
    void clear();

    /** Remember that something isn't there any more */
    void hide(const TileLabel &label, bool only_text, double now);
    const std::vector<LabelRequest::Hidden> &hidden() const { return m_hidden; }

    /** The colours of all labels change to the ones of the next picture from now on, see mesh() */
    void beginFade();
    /** Whether something is appearing or disappearing, so that there has to be another picture */
    bool isChanging() const;

    struct Shown {
        int id = 0;
        std::shared_ptr<const StreetNetwork> network; /**< Keeps the line */
        const NamedLine *line = nullptr;
        double position = 0;
        bool backwards = false;
        QPointF coordinate;
        std::shared_ptr<const GlyphText> text;
        std::shared_ptr<const ShieldGroup> shields;
        PlacedStreet placed;
        int rank = 0;
        double opacity = 0;
        bool leaving = false;
        QColor color, halo; /**< What it had before the fading, or the ones it has now */
    };
    const std::vector<Shown> &shown() const { return m_shown; }
    int count() const { return static_cast<int>(m_shown.size()); }

    /**
     * @brief Get everything that has to be drawn
     *
     * @param fade How much of the colours of the next picture can be seen, 1 if it isn't changing
     * @param night See MapTileManager::night(), the shields are darker then
     */
    LabelMesh mesh(double fade, double night);

   private:
    std::vector<Shown> m_shown;
    std::vector<LabelRequest::Hidden> m_hidden;
    GlyphAtlas m_atlas;
    int m_last_id = 0;
    double m_last_time = 0;

    bool place(const GroundProjection &projection, const MapCamera &camera, Shown &shown) const;
    void leave(Shown &shown, double now);
};
