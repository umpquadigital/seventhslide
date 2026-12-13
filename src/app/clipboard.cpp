#include "clipboard.hpp"

#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>
#include <QTextDocumentFragment>

namespace seventhslide::app {

void Clipboard::setText(const QString& text) const
{
    QGuiApplication::clipboard()->setText(text);
}

QString Clipboard::text() const
{
    const QClipboard* clipboard = QGuiApplication::clipboard();
    QString text = clipboard->text();
    if (text.isEmpty()) {
        const QMimeData* data = clipboard->mimeData();
        if (data && data->hasHtml()) {
            text = QTextDocumentFragment::fromHtml(data->html()).toPlainText();
        }
    }
    return text;
}

}  // namespace seventhslide::app
