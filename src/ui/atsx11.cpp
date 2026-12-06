#include "atsx11.h"
#include "./ui_atsx11.h"
#include "settings.h"
#include "core/profile_store.h"

#include <QCloseEvent>
#if defined(Q_OS_LINUX)
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#endif
#include <QColorDialog>
#include <QAction>
#include <QAbstractItemView>
#include <QComboBox>
#include <QEvent>
#include <QIcon>
#include <QMenu>
#include <QMessageBox>
#include <QSettings>
#include <QSlider>
#include <QSystemTrayIcon>
#include <algorithm>
#include <limits>

namespace {
constexpr auto kSettingsOrg = "AttackShark";
constexpr auto kSettingsApp = "X11";
constexpr int kAutoApplyDebounceMs = 350;
constexpr int kLowBatteryThreshold = 20;
constexpr int kCriticalBatteryThreshold = 5;
constexpr int kLowBatteryTimeoutMs = 10000;
constexpr int kNoBatteryAlert = std::numeric_limits<int>::max();
QString deviceTagHtml()
{
    return QStringLiteral("<span style='color:#74c0fc; text-decoration:underline;'>Device</span>");
}
#if defined(Q_OS_WIN)
constexpr bool kDefaultMinimizeToTray = false;
#else
constexpr bool kDefaultMinimizeToTray = true;
#endif
} // namespace

atsx11::atsx11(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::atsx11)
    , m_device(this)
{
    ui->setupUi(this);
    installConfigurationInputFilters(ui->grp_dpiStages);
    installConfigurationInputFilters(ui->grp_sensorPerformance);
    installConfigurationInputFilters(ui->grp_lightingPower);
    installConfigurationInputFilters(ui->btn_apply);
    installConfigurationInputFilters(ui->btn_settings);
#if defined(Q_OS_WIN)
    setWindowIcon(QIcon(QStringLiteral(":/images/shark.ico")));
#else
    setWindowIcon(QIcon(QStringLiteral(":/images/attack-shark-x11.png")));
#endif
    ui->btn_settings->setIcon(QIcon(QStringLiteral(":/images/assets/wgear.png")));
    ui->lbl_isCharging->setPixmap(QPixmap());

    m_autoApplyTimer = new QTimer(this);
    m_autoApplyTimer->setSingleShot(true);
    connect(m_autoApplyTimer, &QTimer::timeout, this, &atsx11::performAutoApply);

    for (QSlider *slider : findChildren<QSlider *>()) {
        connect(slider, &QSlider::sliderPressed, this, [this]() {
            m_autoApplyTimer->stop();
        });
        connect(slider, &QSlider::sliderReleased, this, &atsx11::schedulePendingApply);
    }

    m_dpiLedRestoreTimer = new QTimer(this);
    m_dpiLedRestoreTimer->setSingleShot(true);
    connect(m_dpiLedRestoreTimer, &QTimer::timeout, this, [this]() {
        if (m_applyInProgress) {
            m_dpiLedRestoreTimer->start(kAutoApplyDebounceMs);
            return;
        }
        const attackshark::MouseConfig cfg = collectUiConfig();
        if (cfg.colorMode != attackshark::ColorMode::StaticDpi) {
            m_applyInProgress = true;
            closeConfigurationPopups();
            QString errorMessage;
            const bool ok = m_device.sendColorReport(cfg, &errorMessage);
            m_applyInProgress = false;
            if (!ok) {
                setDebugStatus(
                    QStringLiteral("<span style='color:#ff6b6b;'>Auto-apply error: %1</span>")
                        .arg(errorMessage),
                    m_device.currentInterfacePath());
            }
            schedulePendingApply();
        }
    });

    m_stageRadios = {
        ui->radio_dpiStage1,
        ui->radio_dpiStage2,
        ui->radio_dpiStage3,
        ui->radio_dpiStage4,
        ui->radio_dpiStage5
    };
    m_stageSpins = {
        ui->spin_dpiStage1,
        ui->spin_dpiStage2,
        ui->spin_dpiStage3,
        ui->spin_dpiStage4,
        ui->spin_dpiStage5
    };

    for (int i = 0; i < attackshark::kDpiStagesCount; ++i) {
        connect(m_stageRadios[i], &QRadioButton::toggled, this, [this](bool checked) {
            if (checked)
                onUserSettingChanged(false, attackshark::ConfigurationPart::DpiAndSensor);
        });
        connect(m_stageSpins[i], &QSpinBox::valueChanged, this, [this]() {
            onUserSettingChanged(false, attackshark::ConfigurationPart::DpiAndSensor);
        });
    }

    connect(ui->cbox_pollingrate, &QComboBox::currentIndexChanged, this, [this]() {
        onUserSettingChanged(false, attackshark::ConfigurationPart::PollingRate);
    });
    connect(ui->cbox_colormodes, &QComboBox::currentIndexChanged, this, [this]() {
        updateLedColorButton();
        onUserSettingChanged(false, attackshark::ConfigurationPart::ColorAndPower);
    });
    connect(ui->chbox_anglesnap, &QCheckBox::toggled, this, [this]() {
        onUserSettingChanged(true, attackshark::ConfigurationPart::DpiAndSensor);
    });
    connect(ui->chbox_rippleCTRL, &QCheckBox::toggled, this, [this]() {
        onUserSettingChanged(true, attackshark::ConfigurationPart::DpiAndSensor);
    });

    connect(&m_device, &attackshark::AttackSharkDevice::batteryStatusChanged,
            this, &atsx11::onBatteryStatusUpdated);
    connect(&m_device, &attackshark::AttackSharkDevice::connectionModeChanged,
            this, &atsx11::onConnectionModeChanged);
    connect(&m_device, &attackshark::AttackSharkDevice::activeDpiStageChanged,
            this, &atsx11::onHardwareDpiStageChanged);
    connect(&m_device, &attackshark::AttackSharkDevice::deviceDisconnected,
            this, &atsx11::onDeviceDisconnected);

    ui->lbl_batteryinfo->setEnabled(false);
    ui->pbar_batteryinfo->setEnabled(false);
    ui->lbl_isCharging->setEnabled(false);
    ui->btn_apply->setEnabled(false);

    loadSettings();
    setupTrayIcon();
}

atsx11::~atsx11()
{
    delete ui;
}

void atsx11::setDebugStatus(const QString &message, const QString &devicePath)
{
    ui->lbl_debug->setText(message);
    const QString toolTip = devicePath.isEmpty()
        ? QString()
        : QStringLiteral(
              "<div style='max-width:500px;'>"
              "<span style='color:#74c0fc; font-weight:bold;'>Device path</span><br/>"
              "<span style='font-family:Consolas,monospace;'>%1</span>"
              "</div>")
              .arg(devicePath.toHtmlEscaped());
    ui->lbl_debug->setToolTip(toolTip);
}

bool atsx11::isMinimizeToTrayEnabled() const
{
    return m_trayIcon
        && QSettings(kSettingsOrg, kSettingsApp)
               .value(QStringLiteral("minimizeToTray"), kDefaultMinimizeToTray).toBool();
}

void atsx11::setupTrayIcon()
{
    if (!QSystemTrayIcon::isSystemTrayAvailable())
        return;

    auto *menu = new QMenu(this);
    menu->addAction(QStringLiteral("Show"), this, &atsx11::showFromTray);
    menu->addAction(QStringLiteral("Quit"), this, &atsx11::quitApplication);

    m_trayIcon = new QSystemTrayIcon(QIcon(QStringLiteral(":/images/assets/ats-icon-white.png")), this);
    m_trayIcon->setToolTip(QStringLiteral("Attack Shark X11"));
    m_trayIcon->setContextMenu(menu);
    connect(m_trayIcon, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger)
            showFromTray();
    });
    updateTrayVisibility();
}

void atsx11::updateTrayVisibility()
{
    if (m_trayIcon)
        m_trayIcon->setVisible(isMinimizeToTrayEnabled());
}

void atsx11::showFromTray()
{
    showNormal();
    raise();
    activateWindow();
}

void atsx11::quitApplication()
{
    m_isQuitting = true;
    close();
}

void atsx11::closeEvent(QCloseEvent *event)
{
    saveSettings();
    if (!m_isQuitting && isMinimizeToTrayEnabled()) {
        hide();
        event->ignore();
        return;
    }
    QMainWindow::closeEvent(event);
    qApp->quit();
}

bool atsx11::eventFilter(QObject *watched, QEvent *event)
{
    if (m_applyInProgress) {
        switch (event->type()) {
        case QEvent::ContextMenu:
        case QEvent::KeyPress:
        case QEvent::KeyRelease:
        case QEvent::MouseButtonDblClick:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseMove:
        case QEvent::ShortcutOverride:
        case QEvent::TouchBegin:
        case QEvent::TouchEnd:
        case QEvent::TouchUpdate:
        case QEvent::Wheel:
            return true;
        default:
            break;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void atsx11::onHardwareDpiStageChanged(int stageIndex)
{
    if (stageIndex < 0 || stageIndex >= attackshark::kDpiStagesCount)
        return;

    m_isHardwareUpdating = true;
    m_stageRadios[stageIndex]->setChecked(true);
    m_isHardwareUpdating = false;

    updateInfoLabels();
    saveSettings();

    const int activeDpi = m_stageSpins[stageIndex]->value();
    setDebugStatus(
        QStringLiteral("<span style='color:#51cf66; font-weight:bold;'>\u26A1 DPI Switch: Stage %1 (%2 DPI)</span>")
            .arg(stageIndex + 1)
            .arg(activeDpi),
        m_device.currentInterfacePath());

    // When the physical DPI button is pressed on the mouse, the firmware autonomously
    // turns the LED to the stage indicator color.
    // If the configured mode is StaticDpi, that's already what the user wants.
    // Otherwise (Breathing, Neon, Static, Disabled, BreathingDpi), we let the user
    // see the stage indicator for 1 second, then restore their configured lighting effect.
    const auto mode = static_cast<attackshark::ColorMode>(ui->cbox_colormodes->currentIndex());
    if (mode != attackshark::ColorMode::StaticDpi) {
        m_dpiLedRestoreTimer->start(1000);
    }
}

void atsx11::onUserSettingChanged(bool immediate, attackshark::ConfigurationPart part)
{
    if (m_isLoadingSettings || m_isHardwareUpdating)
        return;

    updateInfoLabels();
    saveSettings();

    if (!m_device.isConnected())
        return;

    m_pendingAutoApplyParts |= attackshark::configurationPart(part);

    if (immediate) {
        if (m_autoApplyTimer->isActive())
            m_autoApplyTimer->stop();
        performAutoApply();
    } else {
        m_autoApplyTimer->start(kAutoApplyDebounceMs);
    }
}

void atsx11::performAutoApply()
{
    if (m_isLoadingSettings || m_isHardwareUpdating || !m_device.isConnected())
        return;
    if (m_applyInProgress || m_pendingAutoApplyParts == 0)
        return;

    const auto sliders = findChildren<QSlider *>();
    if (std::any_of(sliders.cbegin(), sliders.cend(), [](const QSlider *slider) {
            return slider->isSliderDown();
        })) {
        m_autoApplyTimer->start(kAutoApplyDebounceMs);
        return;
    }

    const attackshark::ConfigurationParts parts = m_pendingAutoApplyParts;
    m_pendingAutoApplyParts = 0;
    m_applyInProgress = true;
    closeConfigurationPopups();
    const attackshark::MouseConfig cfg = collectUiConfig();
    setDebugStatus(QStringLiteral("Applying settings to mouse\u2026"),
                   m_device.currentInterfacePath());
    QString errMsg;
    const bool ok = m_device.applyConfiguration(cfg, parts, &errMsg);
    m_applyInProgress = false;

    if (ok) {
        saveSettings();
        setDebugStatus(
            QStringLiteral("<span style='color:#51cf66;'>Applied to %1 (Stage %2 — %3 DPI)</span>")
                .arg(deviceTagHtml())
                .arg(cfg.activeDpiStage + 1)
                .arg(cfg.activeDpiValue()),
            m_device.currentInterfacePath());
    } else {
        setDebugStatus(
            QStringLiteral("<span style='color:#ff6b6b;'>Auto-apply error: %1</span>").arg(errMsg),
            m_device.currentInterfacePath());
    }
    schedulePendingApply();
}

void atsx11::schedulePendingApply()
{
    if (m_pendingAutoApplyParts == 0)
        return;

    m_autoApplyTimer->start(kAutoApplyDebounceMs);
}

void atsx11::installConfigurationInputFilters(QWidget *root)
{
    root->installEventFilter(this);
    for (QWidget *widget : root->findChildren<QWidget *>()) {
        widget->installEventFilter(this);
        if (auto *comboBox = qobject_cast<QComboBox *>(widget)) {
            QAbstractItemView *view = comboBox->view();
            view->installEventFilter(this);
            view->viewport()->installEventFilter(this);
        }
    }
}

void atsx11::closeConfigurationPopups()
{
    for (QComboBox *comboBox : findChildren<QComboBox *>())
        comboBox->hidePopup();
}

attackshark::MouseConfig atsx11::collectUiConfig() const
{
    attackshark::MouseConfig cfg;
    for (int i = 0; i < attackshark::kDpiStagesCount; ++i) {
        cfg.dpiStages[i].dpi = m_stageSpins[i]->value();
        if (m_stageRadios[i]->isChecked())
            cfg.activeDpiStage = i;
    }

    cfg.pollingRate       = static_cast<attackshark::PollingRate>(ui->cbox_pollingrate->currentIndex());
    cfg.colorMode         = static_cast<attackshark::ColorMode>(ui->cbox_colormodes->currentIndex());
    cfg.ledRed            = static_cast<uint8_t>(m_ledColor.red());
    cfg.ledGreen          = static_cast<uint8_t>(m_ledColor.green());
    cfg.ledBlue           = static_cast<uint8_t>(m_ledColor.blue());
    cfg.angleSnap         = ui->chbox_anglesnap->isChecked();
    cfg.rippleControl     = ui->chbox_rippleCTRL->isChecked();
    cfg.keyResponseTimeMs = ui->sld_keyresptime->value();
    cfg.sleepTimeMin      = ui->sldr_sleeptime->value();
    cfg.deepSleepTimeMin  = ui->sldr_deepSleepTime->value();

    if (cfg.keyResponseTimeMs % 2 != 0)
        cfg.keyResponseTimeMs += 1;

    return cfg;
}

void atsx11::applyConfigToUi(const attackshark::MouseConfig &cfg)
{
    m_isLoadingSettings = true;

    for (int i = 0; i < attackshark::kDpiStagesCount; ++i) {
        m_stageSpins[i]->setValue(cfg.dpiStages[i].clampedDpi());
        m_stageRadios[i]->setChecked(i == cfg.activeDpiStage);
    }

    const int pollIdx = std::clamp(static_cast<int>(cfg.pollingRate), 0, ui->cbox_pollingrate->count() - 1);
    ui->cbox_pollingrate->setCurrentIndex(pollIdx);

    const int colorIdx = std::clamp(static_cast<int>(cfg.colorMode), 0, ui->cbox_colormodes->count() - 1);
    ui->cbox_colormodes->setCurrentIndex(colorIdx);
    m_ledColor = QColor(cfg.ledRed, cfg.ledGreen, cfg.ledBlue);
    updateLedColorButton();

    ui->chbox_anglesnap->setChecked(cfg.angleSnap);
    ui->chbox_rippleCTRL->setChecked(cfg.rippleControl);

    ui->sldr_sleeptime->setValue(cfg.sleepTimeMin);
    ui->lbl_sleepTimerValue->setText(QStringLiteral("Sleep: %1 min").arg(cfg.sleepTimeMin));

    ui->sldr_deepSleepTime->setValue(cfg.deepSleepTimeMin);
    ui->lbl_deepsleeptimeValue->setText(QStringLiteral("Deep Sleep: %1 min").arg(cfg.deepSleepTimeMin));

    ui->sld_keyresptime->setValue(cfg.keyResponseTimeMs);
    ui->lbl_kreptimeValueDisplay->setText(QStringLiteral("%1 ms").arg(cfg.keyResponseTimeMs));

    m_isLoadingSettings = false;
    updateInfoLabels();
}

void atsx11::on_btn_ledColor_clicked()
{
    const QColor chosen = QColorDialog::getColor(m_ledColor, this, tr("Select LED Color"));
    if (chosen.isValid()) {
        m_ledColor = chosen;
        updateLedColorButton();
        onUserSettingChanged(true, attackshark::ConfigurationPart::ColorAndPower);
    }
}

void atsx11::updateLedColorButton()
{
    const auto mode = static_cast<attackshark::ColorMode>(ui->cbox_colormodes->currentIndex());
    const bool supportsColor = (mode == attackshark::ColorMode::Static || mode == attackshark::ColorMode::Breathing);
    ui->btn_ledColor->setEnabled(supportsColor);

    if (supportsColor) {
        const QString hex = m_ledColor.name().toUpper();
        const double luminance = (0.299 * m_ledColor.red() + 0.587 * m_ledColor.green() + 0.114 * m_ledColor.blue()) / 255.0;
        const QString textColor = (luminance > 0.5) ? QStringLiteral("#000000") : QStringLiteral("#FFFFFF");
        ui->btn_ledColor->setStyleSheet(
            QStringLiteral("QPushButton { background-color: %1; color: %2; font-weight: bold; border: 1px solid #555; border-radius: 4px; padding: 4px; }")
                .arg(hex, textColor));
        ui->btn_ledColor->setText(hex);
        ui->btn_ledColor->setToolTip(tr("Current color: %1. Click to change.").arg(hex));
    } else if (mode == attackshark::ColorMode::StaticDpi || mode == attackshark::ColorMode::BreathingDpi) {
        ui->btn_ledColor->setStyleSheet(QString());
        ui->btn_ledColor->setText(tr("DPI Stage Color"));
        ui->btn_ledColor->setToolTip(tr("Color is automatically determined by the active DPI stage."));
    } else {
        ui->btn_ledColor->setStyleSheet(QString());
        ui->btn_ledColor->setText(tr("N/A (%1)").arg(ui->cbox_colormodes->currentText()));
        ui->btn_ledColor->setToolTip(tr("Color selection is available only in Static and Breathing modes."));
    }
}

void atsx11::updateInfoLabels()
{
    const attackshark::MouseConfig cfg = collectUiConfig();
    ui->lbl_activeDpiValue->setText(
        QStringLiteral("%1 DPI (S%2)")
            .arg(cfg.activeDpiValue())
            .arg(cfg.activeDpiStage + 1));
    ui->lbl_PLRValue->setText(ui->cbox_pollingrate->currentText());
    ui->lbl_infoLEDValue->setText(ui->cbox_colormodes->currentText());
    ui->info_ripplectrlValue->setText(
        QStringLiteral("AS: %1 | RC: %2")
            .arg(cfg.angleSnap ? QStringLiteral("On") : QStringLiteral("Off"),
                 cfg.rippleControl ? QStringLiteral("On") : QStringLiteral("Off")));
}

void atsx11::connectToDevice(const QString &devicePath)
{
    if (!m_device.openDevice(devicePath)) {
        ui->btn_apply->setEnabled(false);
        ui->lbl_batteryinfo->setEnabled(false);
        ui->pbar_batteryinfo->setEnabled(false);
        ui->lbl_isCharging->setEnabled(false);
        setDebugStatus(
            QStringLiteral("<span style='color:#ff6b6b;'>Device not found or permission denied (%1)</span>")
                .arg(deviceTagHtml()),
            devicePath);
        return;
    }

    ui->btn_apply->setEnabled(!m_applyInProgress);
    ui->lbl_batteryinfo->setEnabled(true);
    ui->pbar_batteryinfo->setEnabled(true);

    const attackshark::BatteryStatus initial = m_device.pollBatteryOnce(300);
    if (initial.isValid()) {
        onBatteryStatusUpdated(initial);
    }
}

void atsx11::onConnectionModeChanged(bool isWired, const QString &interfacePath)
{
    ui->btn_apply->setEnabled(!m_applyInProgress);
    ui->lbl_batteryinfo->setEnabled(true);
    ui->pbar_batteryinfo->setEnabled(true);

    if (isWired) {
        setDebugStatus(
            QStringLiteral("<span style='color:#51cf66;'>Connected via USB Cable (Charging) — %1</span>")
                .arg(deviceTagHtml()),
            interfacePath);
    } else {
        setDebugStatus(
            QStringLiteral("Connected via 2.4G Wireless — %1").arg(deviceTagHtml()),
            interfacePath);
    }
}

void atsx11::loadSettings()
{
    QSettings qSettings(kSettingsOrg, kSettingsApp);

    applyConfigToUi(attackshark::profiles::readConfig(qSettings));

    QString devPath = qSettings.value(QStringLiteral("devicePath")).toString();
    const QString resolved = attackshark::AttackSharkDevice::resolveConfigDevicePath(devPath);
    if (!resolved.isEmpty()) {
        devPath = resolved;
    } else {
        devPath = attackshark::AttackSharkDevice::findDefaultDevicePath();
    }

    if (!devPath.isEmpty()) {
        qSettings.setValue(QStringLiteral("devicePath"), devPath);
        connectToDevice(devPath);
    } else {
        setDebugStatus(QStringLiteral("No Attack Shark X11 detected. Click 'Device & Profiles' to select."));
    }
}

void atsx11::saveSettings()
{
    QSettings qSettings(kSettingsOrg, kSettingsApp);
    attackshark::profiles::writeConfig(qSettings, collectUiConfig());
    qSettings.sync();
}

void atsx11::on_btn_apply_clicked()
{
    if (!m_device.isConnected()) {
        QMessageBox::warning(this, QStringLiteral("Error"),
            QStringLiteral("No device connected. Open 'Device & Profiles' to select your mouse."));
        return;
    }
    if (m_applyInProgress) {
        m_pendingAutoApplyParts |= attackshark::kAllConfigurationParts;
        return;
    }

    m_autoApplyTimer->stop();
    m_pendingAutoApplyParts = 0;
    const attackshark::MouseConfig cfg = collectUiConfig();
    m_applyInProgress = true;
    closeConfigurationPopups();
    setDebugStatus(QStringLiteral("Flashing configuration to mouse\u2026"),
                   m_device.currentInterfacePath());
    QCoreApplication::processEvents();

    QString errMsg;
    const bool ok = m_device.applyConfiguration(cfg, &errMsg);
    m_applyInProgress = false;

    if (!ok) {
        setDebugStatus(
            QStringLiteral("<span style='color:#ff6b6b;'>Error: %1</span>").arg(errMsg),
            m_device.currentInterfacePath());
        QMessageBox::warning(this, QStringLiteral("Configuration Error"),
            QStringLiteral("Failed to apply settings to the selected device:\n%1").arg(errMsg));
        schedulePendingApply();
        return;
    }

    saveSettings();
    updateInfoLabels();
    setDebugStatus(
        QStringLiteral("<span style='color:#51cf66;'>Settings flashed to %1 (Active: %2 DPI)</span>")
            .arg(deviceTagHtml())
            .arg(cfg.activeDpiValue()),
        m_device.currentInterfacePath());
    schedulePendingApply();
}

void atsx11::sendLowBatteryNotification(int percentage)
{
    const bool isCritical = percentage <= kCriticalBatteryThreshold;
    const QString title = QStringLiteral("Mouse battery at %1%").arg(percentage);
    const QString body = isCritical ? QStringLiteral("Critical! Plug in the USB cable now.")
                                    : QStringLiteral("Plug in the USB cable to charge.");
#if defined(Q_OS_LINUX)
    const int timeoutMs = isCritical ? 0 : kLowBatteryTimeoutMs;

    QDBusInterface notifications(QStringLiteral("org.freedesktop.Notifications"),
                                 QStringLiteral("/org/freedesktop/Notifications"),
                                 QStringLiteral("org.freedesktop.Notifications"),
                                 QDBusConnection::sessionBus());
    if (notifications.isValid()) {
        const QDBusReply<uint> reply = notifications.call(
            QStringLiteral("Notify"), QStringLiteral("Attack Shark X11"), 0u,
            QStringLiteral("input-mouse"), title, body,
            QStringList(), QVariantMap { { QStringLiteral("urgency"), QVariant::fromValue<uchar>(isCritical ? 2 : 1) } }, timeoutMs);
        if (reply.isValid())
            return;
    }
#endif

    if (m_trayIcon && m_trayIcon->isVisible())
        m_trayIcon->showMessage(title, body, QSystemTrayIcon::Warning);
    else
        QMessageBox::warning(this, title, body);
}

void atsx11::onBatteryStatusUpdated(const attackshark::BatteryStatus &status)
{
    const bool isCharging = status.isCharging || m_device.isWiredMode();
    int alertLevel = kNoBatteryAlert;
    if (!isCharging && status.percentage >= 0) {
        if (status.percentage <= kCriticalBatteryThreshold)
            alertLevel = kCriticalBatteryThreshold;
        else if (status.percentage <= kLowBatteryThreshold)
            alertLevel = kLowBatteryThreshold;
    }
    if (alertLevel < m_lastBatteryAlertLevel)
        sendLowBatteryNotification(status.percentage);
    if (isCharging || status.percentage > kLowBatteryThreshold || alertLevel < m_lastBatteryAlertLevel)
        m_lastBatteryAlertLevel = alertLevel;

    if (isCharging) {
        ui->lbl_isCharging->setEnabled(true);
        ui->lbl_isCharging->setPixmap(QPixmap(QStringLiteral(":/images/assets/lightning.png")));
    } else {
        ui->lbl_isCharging->setEnabled(false);
        ui->lbl_isCharging->setPixmap(QPixmap());
    }

    if (m_device.isWiredMode()) {
        ui->pbar_batteryinfo->setValue(100);
        ui->pbar_batteryinfo->setFormat(QStringLiteral("Charging (USB)"));
        ui->lbl_batteryinfo->setText(QStringLiteral("Charging via USB \u26A1"));
        setDebugStatus(
            QStringLiteral("<span style='color:#51cf66;'>Connected to %1 — Charging via USB</span>")
                .arg(deviceTagHtml()),
            m_device.currentInterfacePath());
    } else if (status.percentage >= 0 && status.percentage <= 100) {
        ui->pbar_batteryinfo->setValue(status.percentage);
        if (isCharging) {
            ui->pbar_batteryinfo->setFormat(QStringLiteral("%p% (Charging)"));
            ui->lbl_batteryinfo->setText(
                QStringLiteral("Charging (%1%)").arg(status.percentage));
            setDebugStatus(
                QStringLiteral("<span style='color:#51cf66;'>Connected to %1 — Charging (%2%)</span>")
                    .arg(deviceTagHtml())
                    .arg(status.percentage),
                m_device.currentInterfacePath());
        } else {
            ui->pbar_batteryinfo->setFormat(QStringLiteral("%p%"));
            ui->lbl_batteryinfo->setText(
                QStringLiteral("Battery (%1%)").arg(status.percentage));
            setDebugStatus(
                QStringLiteral("Connected to %1 — Battery: %2%")
                    .arg(deviceTagHtml())
                    .arg(status.percentage),
                m_device.currentInterfacePath());
        }
    } else if (isCharging) {
        ui->pbar_batteryinfo->setValue(100);
        ui->pbar_batteryinfo->setFormat(QStringLiteral("Charging (USB)"));
        ui->lbl_batteryinfo->setText(QStringLiteral("Charging via USB \u26A1"));
        setDebugStatus(
            QStringLiteral("<span style='color:#51cf66;'>Connected to %1 — Charging via USB</span>")
                .arg(deviceTagHtml()),
            m_device.currentInterfacePath());
    } else {
        ui->pbar_batteryinfo->setValue(0);
        ui->pbar_batteryinfo->setFormat(QStringLiteral("Waiting\u2026"));
        ui->lbl_batteryinfo->setText(QStringLiteral("Battery Status (Waiting\u2026)"));
    }
}

void atsx11::onDeviceDisconnected()
{
    ui->btn_apply->setEnabled(false);
    ui->lbl_batteryinfo->setEnabled(false);
    ui->pbar_batteryinfo->setEnabled(false);
    ui->lbl_isCharging->setEnabled(false);
    setDebugStatus(QStringLiteral("<span style='color:#ffa94d;'>Device disconnected</span>"));
}

void atsx11::on_sld_keyresptime_valueChanged(int value)
{
    if (value % 2 != 0) {
        value += 1;
        ui->sld_keyresptime->blockSignals(true);
        ui->sld_keyresptime->setValue(value);
        ui->sld_keyresptime->blockSignals(false);
    }
    ui->lbl_kreptimeValueDisplay->setText(QStringLiteral("%1 ms").arg(value));
    onUserSettingChanged(false, attackshark::ConfigurationPart::ColorAndPower);
}

void atsx11::on_sldr_sleeptime_valueChanged(int value)
{
    ui->lbl_sleepTimerValue->setText(QStringLiteral("Sleep: %1 min").arg(value));
    onUserSettingChanged(false, attackshark::ConfigurationPart::ColorAndPower);
}

void atsx11::on_sldr_deepSleepTime_valueChanged(int value)
{
    ui->lbl_deepsleeptimeValue->setText(QStringLiteral("Deep Sleep: %1 min").arg(value));
    onUserSettingChanged(false, attackshark::ConfigurationPart::ColorAndPower);
}

void atsx11::on_btn_settings_clicked()
{
    if (!m_settingsDialog) {
        m_settingsDialog = new settings(this);
        installConfigurationInputFilters(m_settingsDialog);
        connect(m_settingsDialog, &settings::deviceSelected,
                this, &atsx11::onSettingsDeviceSelected);
        connect(m_settingsDialog, &settings::minimizeToTrayChanged,
                this, &atsx11::updateTrayVisibility);
        connect(m_settingsDialog, &settings::profileApplied,
                this, &atsx11::reloadSettingsUi);
    }
    m_settingsDialog->show();
    m_settingsDialog->raise();
    m_settingsDialog->activateWindow();
}

void atsx11::onSettingsDeviceSelected(const QString &devicePath)
{
    connectToDevice(devicePath);
}

void atsx11::reloadSettingsUi(const QString &profileName)
{
    loadSettings();
    if (!m_device.isConnected()) {
        QMessageBox::warning(m_settingsDialog, QStringLiteral("No valid mouse selected"),
            QStringLiteral("Mouse not selected or connected."));
        return;
    }

    performAutoApply();
    QMessageBox::information(m_settingsDialog, QStringLiteral("Success"),
        QStringLiteral("Profile \"%1\" applied to the selected device.").arg(profileName));
}
