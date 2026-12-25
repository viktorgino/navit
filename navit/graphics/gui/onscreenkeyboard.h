#pragma once

#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include "keyboardlayout.h"

class QJSEngine;
class QQmlEngine;

/**
 * @brief The keyboard of Navit for devices that have none, see KeyPad.qml
 *
 * It is shown while a text field has the focus. The field gets the same events as from a real keyboard, so it doesn't
 * know about this one, and a real one can be used at the same time.
 *
 * hide() is for the keyboard of the system as well, so that the rest of the interface doesn't have to know which of
 * them there is.
 */
class OnScreenKeyboard : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    /** The window with the text fields */
    Q_PROPERTY(QQuickWindow *window READ window WRITE setWindow NOTIFY windowChanged)
    /** Whether Navit has its own keyboard. Nothing here does anything otherwise, except hide(). */
    Q_PROPERTY(bool available READ isAvailable NOTIFY layoutChanged)
    /**
     * The pages of the layout: `numbers`, `rows`, `columns` and `keys`. A key has `text`, `label`, `action` ("page",
     * "backspace", "enter", "hide" or empty), `page` (an index), `row`, `left` and `width`. See KeyboardLayout.
     */
    Q_PROPERTY(QVariantList pages READ pages NOTIFY layoutChanged)
    /** The field that gets the letters, null if there is none */
    Q_PROPERTY(QQuickItem *field READ field NOTIFY fieldChanged)
    Q_PROPERTY(bool shown READ isShown NOTIFY shownChanged)

   public:
    /** Called by the QML engine */
    static OnScreenKeyboard *create(QQmlEngine *engine, QJSEngine *js_engine);

    /**
     * @brief Whether Navit needs its own keyboard
     *
     * @param setting "on", "off" or "auto", see NavitConfig::getOnScreenKeyboard()
     * @param platform The name of the platform of Qt, like "eglfs"
     * @param has_other Whether a keyboard for Qt was installed and chosen
     */
    static bool isNeeded(const QString &setting, const QString &platform, bool has_other);

    /** @param layout Without pages there is no keyboard */
    void setLayout(const KeyboardLayout &layout);

    QQuickWindow *window() const { return m_window; }
    void setWindow(QQuickWindow *window);
    bool isAvailable() const { return !m_pages.isEmpty(); }
    QVariantList pages() const { return m_pages; }
    QQuickItem *field() const { return m_field; }
    bool isShown() const { return m_is_shown; }

    /** The user wants to type into the field that has the focus */
    Q_INVOKABLE void show();
    /**
     * @brief Hide this keyboard, or the one of the system
     *
     * This one comes back when the field is touched, when another field gets the focus, or with show(). It doesn't if
     * only the same field gets the focus back.
     */
    Q_INVOKABLE void hide();

    /** @param text What is on the key, not only a single letter is possible */
    Q_INVOKABLE void type(const QString &text);
    /** @param repeated The key is still held */
    Q_INVOKABLE void backspace(bool repeated = false);
    Q_INVOKABLE void enter();

    bool eventFilter(QObject *object, QEvent *event) override;

   signals:
    void windowChanged();
    void layoutChanged();
    void fieldChanged();
    void shownChanged();

   private:
    QPointer<QQuickWindow> m_window;
    QPointer<QQuickItem> m_field;
    QPointer<QQuickItem> m_last_field; /**< Like #m_field, but it stays when the focus is somewhere else */
    QVariantList m_pages;
    bool m_is_shown = false;
    bool m_is_hidden = false; /**< hide() was called for #m_last_field */

    /** QML would use a public one instead of create() */
    OnScreenKeyboard() = default;
    void followFocus();
    void setShown(bool shown);
    void sendKey(int key, const QString &text, bool repeated = false);
};
