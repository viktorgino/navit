#pragma once

#include <memory>
#include <optional>
#include <vector>

#include <QElapsedTimer>
#include <QKeyEvent>
#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTimer>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include "keymapping.h"
#include "navitcontroller.h"

/**
 * @brief Tells that a drawer, a card or a question can be used with keys, see KeyNavigator
 *
 * It is a child of the item with everything that belongs to it, and is open while that is visible. It isn't an item
 * like FocusScope, because the text field of the search keeps the focus of Qt all the time: a real keyboard types into
 * it while the frame is on a result.
 */
class KeyScope : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool active MEMBER m_active NOTIFY changed)
    /** The page that is shown now, an item or any other value. A new one begins with its first useful item. */
    Q_PROPERTY(QVariant page MEMBER m_page NOTIFY changed)
    /** What has the focus first, if it isn't the first useful item */
    Q_PROPERTY(QQuickItem *first MEMBER m_first NOTIFY changed)
    /** The map beside it can be moved with the directions that lead to nothing else */
    Q_PROPERTY(bool movesMap MEMBER m_moves_map NOTIFY changed)
    /** The user can come back to a page after all of it was closed, and finds the row where he was */
    Q_PROPERTY(bool remembers MEMBER m_remembers NOTIFY changed)

   public:
    explicit KeyScope(QObject *parent = nullptr);
    ~KeyScope() override;

    /** The item that it belongs to */
    QQuickItem *area() const { return qobject_cast<QQuickItem *>(parent()); }
    bool isOpen() const;
    QVariant page() const { return m_page; }
    QQuickItem *first() const { return m_first; }
    bool movesMap() const { return m_moves_map; }
    bool remembers() const { return m_remembers; }

    static const QList<KeyScope *> &all();

   signals:
    void changed();
    /** The user wants to leave the page, or to close all of it */
    void backRequested();

   private:
    bool m_active = true;
    bool m_moves_map = false;
    bool m_remembers = false;
    QVariant m_page;
    QPointer<QQuickItem> m_first;
};

/**
 * @brief Everything that can be touched can also be used with keys or with a knob that can be turned and pressed
 *
 * It finds the items by itself: what a finger would hit can have the focus, and a press is the same as a tap at this
 * place. So nothing has to be registered, the rules while driving are the same for both, and what is covered by
 * something else can't be used. The order is the one of reading.
 *
 * The topmost KeyScope is used. If there is none the keys are for the map: turning zooms, the directions move it and
 * pressing shows its buttons.
 *
 * The frame (see FocusFrame.qml) appears with the first key and disappears with a touch. Nothing at all is done as
 * long as nobody uses a key.
 */
class KeyNavigator : public QObject {
    Q_OBJECT
    QML_ELEMENT
    /** Has the keys, see KeyMapping */
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(QQuickWindow *window READ window WRITE setWindow NOTIFY windowChanged)
    /** Where the item with the focus is in the window, empty if no frame has to be shown */
    Q_PROPERTY(QRectF frame READ frame NOTIFY frameChanged)
    /** Of the corners of this item */
    Q_PROPERTY(double radius READ radius NOTIFY frameChanged)
    /** The map is moved with keys, so its center has to be marked */
    Q_PROPERTY(bool panning READ isPanning NOTIFY panningChanged)
    /** Keys were used after the last touch */
    Q_PROPERTY(bool used READ isUsed NOTIFY usedChanged)

   public:
    explicit KeyNavigator(QObject *parent = nullptr);

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    QQuickWindow *window() const { return m_window; }
    void setWindow(QQuickWindow *window);
    QRectF frame() const { return m_frame; }
    double radius() const { return m_radius; }
    bool isPanning() const { return m_is_panning; }
    bool isUsed() const { return m_is_used; }
    void setUsed(bool used);

    void setMapping(const KeyMapping &mapping) { m_mapping = mapping; }

    /** The item with the focus, null if there is none. For tests. */
    QQuickItem *current() const { return m_is_used && m_context ? m_item.data() : nullptr; }
    /** Everything that can be used now, in its order. For tests. */
    QList<QQuickItem *> reachable();

    /** The map isn't where the user has moved it any more, so nobody needs the mark in its middle */
    Q_INVOKABLE void endPanning() { setPanning(false); }

    bool eventFilter(QObject *watched, QEvent *event) override;

   signals:
    void navitChanged();
    void windowChanged();
    void frameChanged();
    void panningChanged();
    void usedChanged();
    /** Any key or knob that does something here */
    void keyUsed();
    /** @param steps Positive to come closer */
    void zoomRequested(int steps);
    /** Look at another part of the map. The values are -1, 0 or 1: a positive x is to the right, a positive y down. */
    void panRequested(int x, int y);
    /** The buttons on the map are needed */
    void mapPressed();
    /** The card of the place in the middle of the map */
    void placeRequested();
    /** There is nothing that could be closed */
    void backRequested();
    void menuRequested();
    void searchRequested();
    /** Somebody types on a keyboard while there is only the map */
    void typed();
    /** Somebody has typed with a real keyboard and wants to choose something now, so the keys on the screen aren't
     * needed */
    void typingEnded();

   private:
    /** Something that can have the focus */
    struct Target {
        QQuickItem *item = nullptr;
        QQuickItem *list =
            nullptr; /**< The Flickable around it, or the item itself if that is only a text to be read */
        QObject *context = nullptr; /**< A KeyScope or the item of a popup, null for what belongs to none */
        QRectF rect;                /**< The part of it that is visible, in the window */
        QPointF point;              /**< Where it can be touched */
        bool isCovered = false;
    };
    /** What had the focus on a page that may be shown again */
    struct Place {
        QPointer<QObject> context;
        QVariant page;
        QPointer<QObject> page_item; /**< The same if it is an object */
        QPointer<QQuickItem> item;
        QRectF rect;
    };

    QPointer<NavitController> m_navit;
    QPointer<QQuickWindow> m_window;
    KeyMapping m_mapping;
    std::vector<Target> m_targets; /**< See scan(), in the order for turning. Only valid until the next event. */
    std::vector<Place> m_places;

    QPointer<QObject> m_context;
    QVariant m_page;
    QPointer<QObject> m_page_item; /**< The same if it is an object */
    QPointer<QQuickItem> m_item;
    QRectF m_rect; /**< Where it was the last time */
    QRectF m_frame;
    double m_radius = 0;
    bool m_is_used = false;
    bool m_is_panning = false;
    bool m_is_typing = false;      /**< With a real keyboard */
    bool m_is_provisional = false; /**< What the page is for isn't there yet */
    bool m_is_mouse_moved = false; /**< Its wheel isn't a knob then */
    int m_wheel = 0;               /**< What is left of the last step */

    std::optional<QPointF> m_pressed; /**< The place of the tap that isn't finished */
    int m_pressed_key = 0;
    bool m_is_map_pressed = false;
    QTimer m_hold;                    /**< A long press on the map */
    QTimer m_check;                   /**< See follow() */
    QElapsedTimer m_checked;          /**< The last update() */
    QElapsedTimer m_used;             /**< The last time that the user did something that can open a page */
    QElapsedTimer m_opened;           /**< When something has appeared by itself */
    QElapsedTimer m_replaced;         /**< When the frame has moved by itself, because its item is gone */
    QElapsedTimer m_lost;             /**< Since when the item isn't there any more */
    QPointer<QQuickItem> m_last_item; /**< What had the focus on this page the last time */
    QElapsedTimer m_returned;         /**< Since when it is searched, invalid afterwards */
    QElapsedTimer m_turned;           /**< The last step of the knob */
    QElapsedTimer m_moved;            /**< The last step of the map */
    int m_fast = 0;                   /**< How many quick steps there were */

    QObject *topContext() const;
    void scan();
    void visit(QQuickItem *item, const QRectF &clip, QObject *context, QQuickItem *list);
    void sortTargets();
    void cover(const QRectF &rect);
    const Target *find(const QQuickItem *item) const;

    void update();
    void follow();
    void focusFirst();
    void focusNearest();
    void focus(const Target &target, bool is_provisional = false);
    void showFrame();
    void remember();
    bool recall();
    void returnToPlace();
    void setPanning(bool panning);

    bool pressKey(QKeyEvent *event);
    void run(KeyAction action, bool repeated);
    void runOnMap(KeyAction action, bool repeated);
    void turn(int direction);
    void turnFast(int direction, bool repeated);
    bool move(KeyAction direction);
    void turnPage(int direction);
    bool reveal(QQuickItem *list, int direction);
    static bool scroll(QQuickItem *list, double distance);
    static bool canScroll(const QQuickItem *list, int direction);
    void press();
    void release();
    void tap(const QPointF &point, Qt::MouseButton button);
    void sendMouse(QEvent::Type type, const QPointF &point, Qt::MouseButton button);
    void back();
    QQuickItem *textField() const;
};
