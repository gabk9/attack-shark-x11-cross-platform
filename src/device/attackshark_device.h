#ifndef DEVICE_ATTACKSHARK_DEVICE_H
#define DEVICE_ATTACKSHARK_DEVICE_H

#include "../core/types.h"

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QPair>
#include <QString>
#include <QTimer>
#include <memory>

#if defined(Q_OS_WIN)
#include <QWinEventNotifier>
#else
#include <QSocketNotifier>
#endif

namespace attackshark {

class AttackSharkDevice : public QObject
{
    Q_OBJECT

public:
    explicit AttackSharkDevice(QObject *parent = nullptr);
    ~AttackSharkDevice() override;

    // Device enumeration & auto-detection
    static QList<DeviceInfo> enumerateDevices(bool allHidDevices = false);
    static QString findDefaultDevicePath();
    static QString resolveConfigDevicePath(const QString &devicePath, bool *isWiredOut = nullptr);

    // Connect / monitor a specific device path for telemetry (battery/charging)
    bool openDevice(const QString &devicePath);
    void closeDevice();
    QString currentDevicePath() const { return m_devicePath; }
    QString currentInterfacePath() const { return m_interfacePath; }
    bool isConnected() const { return m_connected; }
    bool isWiredMode() const { return m_isWired; }

    // Apply full mouse configuration (DPI & Sensor first, LED/Power/Debounce second, Polling Rate third)
    bool applyConfiguration(const MouseConfig &config, QString *errorMessage = nullptr);
    bool applyConfiguration(const MouseConfig &config, ConfigurationParts parts,
                            QString *errorMessage = nullptr);

    // Apply only the LED & Sleep/Debounce configuration (Report 0x05)
    bool sendColorReport(const MouseConfig &config, QString *errorMessage = nullptr);

    // Synchronous one-shot battery read (with timeoutMs)
    BatteryStatus pollBatteryOnce(int timeoutMs = 1500);

    BatteryStatus lastBatteryStatus() const { return m_lastBattery; }

signals:
    void batteryStatusChanged(const attackshark::BatteryStatus &status);
    void activeDpiStageChanged(int stageIndex);
    void commandAcknowledged(int reportId, bool ok);
    void connectionModeChanged(bool isWired, const QString &interfacePath);
    void deviceDisconnected();

private slots:
    void onDeviceReadyRead();
    void checkHotplugTransition();

private:
    bool sendFeatureReport(const uint8_t *data, size_t length, QString *errorMessage = nullptr);
    bool sendFeatureReportAndWaitForAck(const uint8_t *data, size_t length,
                                        QString *errorMessage = nullptr);
    void waitForInterReportDelay();
    void parseIncomingReport(const uint8_t *buf, int length);

#if defined(Q_OS_WIN)
    struct WindowsReadState;
    bool startWindowsRead();
    void onWindowsReadReady();
    std::unique_ptr<WindowsReadState> m_windows;
#else
    QSocketNotifier *m_readNotifier = nullptr;
    int m_fd = -1;
#endif

    static void buildPollingReport(PollingRate rate, uint8_t out[9]);
    static void buildDefaultButtonMappingReport(uint8_t out[59]);
    static void buildColorAndPowerReport(const MouseConfig &config, uint8_t out[15]);
    static void buildDpiAndSensorReport(const MouseConfig &config, uint8_t out[56]);

    QString m_devicePath;
    QString m_interfacePath;
    bool m_connected = false;
    bool m_isWired = false;
    QElapsedTimer m_lastFeatureReportTime;
    QTimer *m_hotplugTimer = nullptr;
    BatteryStatus m_lastBattery;
};

} // namespace attackshark

#endif // DEVICE_ATTACKSHARK_DEVICE_H
