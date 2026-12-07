#include "ui/atsx11.h"
#include <QApplication>
#include <QColor>
#include <QPainter>
#include <QPalette>
#include <QProxyStyle>
#include <QStyleOptionComboBox>
#include <QStyleFactory>

namespace {

class StableComboBoxStyle final : public QProxyStyle
{
public:
    explicit StableComboBoxStyle(QStyle *baseStyle)
        : QProxyStyle(baseStyle)
    {
    }

    void drawControl(ControlElement element, const QStyleOption *option, QPainter *painter,
                     const QWidget *widget = nullptr) const override
    {
        if (element == CE_ComboBoxLabel) {
            if (const auto *comboOption = qstyleoption_cast<const QStyleOptionComboBox *>(option)) {
                QStyleOptionComboBox stableOption(*comboOption);
                stableOption.state &= ~State_Sunken;
                QProxyStyle::drawControl(element, &stableOption, painter, widget);
                return;
            }
        }
        QProxyStyle::drawControl(element, option, painter, widget);
    }
};

void applyDarkTheme(QApplication &app)
{
    app.setStyle(new StableComboBoxStyle(
        QStyleFactory::create(QStringLiteral("Fusion"))));

    QPalette palette;
    const QColor window(30, 30, 30);
    const QColor text(242, 242, 242);
    const QColor base(37, 37, 37);
    const QColor button(45, 45, 45);
    const QColor disabled(127, 127, 127);
    const QColor highlight(42, 130, 218);

    palette.setColor(QPalette::Window, window);
    palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::Base, base);
    palette.setColor(QPalette::AlternateBase, button);
    palette.setColor(QPalette::ToolTipBase, base);
    palette.setColor(QPalette::ToolTipText, text);
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::Button, button);
    palette.setColor(QPalette::ButtonText, text);
    palette.setColor(QPalette::BrightText, Qt::red);
    palette.setColor(QPalette::Link, highlight);
    palette.setColor(QPalette::Highlight, highlight);
    palette.setColor(QPalette::HighlightedText, Qt::white);
    palette.setColor(QPalette::Disabled, QPalette::Text, disabled);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, disabled);

    app.setPalette(palette);
    app.setStyleSheet(QStringLiteral(
        "QToolTip {"
        " color: #f2f2f2;"
        " background-color: #252525;"
        " border: 1px solid #49515b;"
        " border-radius: 4px;"
        " padding: 5px 7px;"
        " max-width: 520px;"
        "}"));
}

} // namespace

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    applyDarkTheme(app);
    app.setQuitOnLastWindowClosed(false);

    atsx11 window;
    const bool startMinimized = app.arguments().contains(QStringLiteral("--minimized"));
    if (!(startMinimized && window.isMinimizeToTrayEnabled()))
        window.show();
    return app.exec();
}
