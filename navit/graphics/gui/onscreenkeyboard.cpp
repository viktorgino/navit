#include "onscreenkeyboard.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QInputMethod>
#include <QKeyEvent>

#include "core/translations.h"
#include "navitcontroller.h"

OnScreenKeyboard *OnScreenKeyboard::create(QQmlEngine *, QJSEngine *) {
    auto *ret = new OnScreenKeyboard; /* the engine deletes it */
    NavitController *controller = NavitController::create(nullptr, nullptr);
    if (!controller) return ret;
    /* an empty value is a way to have none, QT_IM_MODULES is the same since Qt 6.7 */
    const bool has_other =
        !qEnvironmentVariableIsEmpty("QT_IM_MODULE") || !qEnvironmentVariableIsEmpty("QT_IM_MODULES");
    const NavitInterface &navit = controller->getNavit();
    if (isNeeded(navit.getOnScreenKeyboard(), QGuiApplication::platformName(), has_other))
        ret->setLayout(KeyboardLayout::load(navit.getKeyboardLayout(), Translations::languageOfUser()));
    return ret;
}

bool OnScreenKeyboard::isNeeded(const QString &setting, const QString &platform, bool has_other) {
    if (setting != QLatin1String("auto")) return setting == QLatin1String("on");
    /* The ones that draw on the screen of the device themselves. A window system has a keyboard or can get one, and
     * with "vnc" there is one at the other end. */
    static const QStringList without_keyboard = {
        QStringLiteral("eglfs"), QStringLiteral("linuxfb"), QStringLiteral("vkkhrdisplay"), QStringLiteral("directfb")};
    return !has_other && without_keyboard.contains(platform);
}

void OnScreenKeyboard::setLayout(const KeyboardLayout &layout) {
    static const QHash<KeyboardLayout::Action, QString> actions = {
        {KeyboardLayout::Action::ChangePage, QStringLiteral("page")},
        {KeyboardLayout::Action::Backspace, QStringLiteral("backspace")},
        {KeyboardLayout::Action::Enter, QStringLiteral("enter")},
        {KeyboardLayout::Action::Hide, QStringLiteral("hide")}};
    m_pages.clear();
    for (const KeyboardLayout::Page &page : layout.pages) {
        QVariantList keys;
        for (const KeyboardLayout::Key &key : page.keys) {
            keys += QVariantMap{
                {QStringLiteral("text"), key.text},   {QStringLiteral("label"), key.label},
                {QStringLiteral("page"), key.page},   {QStringLiteral("action"), actions.value(key.action)},
                {QStringLiteral("row"), key.row},     {QStringLiteral("left"), key.left},
                {QStringLiteral("width"), key.width},
            };
        }
        m_pages += QVariantMap{
            {QStringLiteral("numbers"), page.numbers},
            {QStringLiteral("rows"), page.rows},
            {QStringLiteral("columns"), page.columns},
            {QStringLiteral("keys"), keys}};
    }
    emit layoutChanged();
    setShown(isAvailable() && m_field && m_is_shown);
}

void OnScreenKeyboard::setWindow(QQuickWindow *window) {
    if (m_window == window) return;
    if (m_window) disconnect(m_window, nullptr, this, nullptr);
    m_window = window;
    if (window) connect(window, &QQuickWindow::activeFocusItemChanged, this, &OnScreenKeyboard::followFocus);
    emit windowChanged();
    followFocus();
}

void OnScreenKeyboard::followFocus() {
    QQuickItem *item = m_window ? m_window->activeFocusItem() : nullptr;
    /* all fields have this flag, unless they can only be read */
    if (item && !item->flags().testFlag(QQuickItem::ItemAcceptsInputMethod)) item = nullptr;
    if (item == m_field) return;
    m_field = item;
    if (item && item != m_last_field) {
        if (m_last_field) m_last_field->removeEventFilter(this);
        m_last_field = item;
        item->installEventFilter(this);
        m_is_hidden = false;
    }
    emit fieldChanged();
    /* the same field gets the focus back when the vehicle stops, or when a menu is closed */
    setShown(item && !m_is_hidden);
}

bool OnScreenKeyboard::eventFilter(QObject *object, QEvent *event) {
    /* The focus can be in the field already, so this is the only sign that the keyboard is wanted again. If it isn't,
     * the field gets it after this. */
    if (object == m_last_field && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::TouchBegin))
        show();
    return QObject::eventFilter(object, event);
}

void OnScreenKeyboard::setShown(bool shown) {
    shown = shown && isAvailable();
    if (m_is_shown == shown) return;
    m_is_shown = shown;
    emit shownChanged();
}

void OnScreenKeyboard::show() {
    m_is_hidden = false;
    setShown(m_field != nullptr);
}

void OnScreenKeyboard::hide() {
    m_is_hidden = true;
    setShown(false);
    QGuiApplication::inputMethod()->hide();
}

void OnScreenKeyboard::type(const QString &text) {
    if (text.isEmpty()) return;
    /* the code of the key is the capital letter, like for a real one */
    sendKey(text.size() == 1 ? text.front().toUpper().unicode() : int(Qt::Key_unknown), text);
}

void OnScreenKeyboard::backspace(bool repeated) { sendKey(Qt::Key_Backspace, QStringLiteral("\b"), repeated); }

void OnScreenKeyboard::enter() { sendKey(Qt::Key_Return, QStringLiteral("\r")); }

void OnScreenKeyboard::sendKey(int key, const QString &text, bool repeated) {
    /* the window gives it to the item with the focus, and to the ones around it like always */
    for (const QEvent::Type type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        if (!m_window || !m_field) return; /* Enter can close the field */
        QKeyEvent event(type, key, Qt::NoModifier, text, repeated);
        QCoreApplication::sendEvent(m_window, &event);
    }
}
