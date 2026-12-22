#include "warningsound.h"

#include <QSoundEffect>
#include <QUrl>

WarningSound::WarningSound() : m_context(new QObject) {
    m_context->moveToThread(&m_thread);
    QObject::connect(&m_thread, &QThread::finished, m_context, &QObject::deleteLater);
    m_thread.setObjectName("sound");
    m_thread.start();
    QMetaObject::invokeMethod(m_context, [this] {
        m_effect = new QSoundEffect(m_context);
        m_effect->setSource(QUrl("qrc:/sounds/warning.wav"));
    });
}

WarningSound::~WarningSound() {
    m_thread.quit();
    m_thread.wait();
}

void WarningSound::play() {
    QMetaObject::invokeMethod(m_context, [this] { m_effect->play(); });
}
