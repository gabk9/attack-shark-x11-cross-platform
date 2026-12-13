#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif

#include "attackshark_device.h"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTimer>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <vector>

#if defined(Q_OS_WIN)
    #include <windows.h>
    #include <cfgmgr32.h>
    #include <hidsdi.h>
    #include <hidpi.h>
    #include <setupapi.h>
#elif defined(Q_OS_MACOS)
    #include <CoreFoundation/CoreFoundation.h>
    #include <IOKit/IOKitLib.h>
    #include <IOKit/hid/IOHIDDevice.h>
    #include <IOKit/hid/IOHIDDeviceKeys.h>
    #include <IOKit/hid/IOHIDKeys.h>
    #include <IOKit/hid/IOHIDManager.h>
    #include <IOKit/usb/IOUSBHostFamilyDefinitions.h>
#else
    #include <fcntl.h>
    #include <linux/hidraw.h>
    #include <poll.h>
    #include <sys/ioctl.h>
    #include <unistd.h>
#endif

namespace attackshark {

#if defined(Q_OS_WIN)
struct AttackSharkDevice::WindowsReadState {
    HANDLE readHandle = INVALID_HANDLE_VALUE;
    HANDLE featureHandle = INVALID_HANDLE_VALUE;
    HANDLE readEvent = nullptr;
    OVERLAPPED overlapped {};
    std::vector<uint8_t> buffer = std::vector<uint8_t>(64);
    QWinEventNotifier *notifier = nullptr;
    USHORT featureReportLength = 0;

    ~WindowsReadState()
    {
        if (notifier) {
            notifier->setEnabled(false);
            delete notifier;
        }
        if (readHandle != INVALID_HANDLE_VALUE) {
            CancelIoEx(readHandle, &overlapped);
            CloseHandle(readHandle);
        }
        if (featureHandle != INVALID_HANDLE_VALUE)
            CloseHandle(featureHandle);
        if (readEvent)
            CloseHandle(readEvent);
    }
};
#elif defined(Q_OS_MACOS)
struct AttackSharkDevice::MacOSReadState {
    IOHIDDeviceRef device = nullptr;
    CFRunLoopRef runLoop = nullptr;
    std::vector<uint8_t> inputReportBuffer;
    AttackSharkDevice *owner = nullptr;
    uint32_t featureReportLength = 0;
    bool isOpen = false;
    bool isScheduled = false;

    ~MacOSReadState()
    {
        if (device) {
            if (isScheduled)
                IOHIDDeviceUnscheduleFromRunLoop(device, runLoop, kCFRunLoopDefaultMode);
            if (isOpen)
                IOHIDDeviceClose(device, kIOHIDOptionsTypeNone);
            CFRelease(device);
        }
        if (runLoop)
            CFRelease(runLoop);
    }

    static void inputReportCallback(void *context, IOReturn result, void *,
                                    IOHIDReportType, uint32_t reportId,
                                    uint8_t *report, CFIndex reportLength)
    {
        auto *state = static_cast<MacOSReadState *>(context);
        if (result != kIOReturnSuccess || !state || !state->owner
            || !report || reportLength <= 0)
            return;

        if (reportId > 0 && reportId <= UINT8_MAX
            && report[0] != static_cast<uint8_t>(reportId)) {
            std::vector<uint8_t> reportWithId;
            reportWithId.reserve(static_cast<size_t>(reportLength) + 1);
            reportWithId.push_back(static_cast<uint8_t>(reportId));
            reportWithId.insert(reportWithId.end(), report, report + reportLength);
            state->owner->parseIncomingReport(
                reportWithId.data(), static_cast<int>(reportWithId.size()));
            return;
        }

        state->owner->parseIncomingReport(report, static_cast<int>(reportLength));
    }
};
#endif

namespace {

constexpr int kInterReportDelayMs = 150;
constexpr int kCommandAckTimeoutMs = 1000;
constexpr int kMaxFeatureReportAttempts = 3;
constexpr int kMacConfigFeatureReportMinLength = 59;
#if defined(Q_OS_WIN)
constexpr int kHotplugCheckIntervalMs = 500;
#elif defined(Q_OS_MACOS)
constexpr int kHotplugCheckIntervalMs = 2000;
#else
constexpr int kHotplugCheckIntervalMs = 2000;
#endif

struct HidDeviceEntry {
    QString path;
    QString inputPath;
    QString usbDirPath;
    QString productName;
    uint16_t vid = 0;
    uint16_t pid = 0;
    int interfaceNumber = -1;
    int inputReportLength = 0;
    int featureReportLength = 0;
};

#if defined(Q_OS_MACOS)
uint64_t macNumberProperty(IOHIDDeviceRef device, CFStringRef key)
{
    CFTypeRef value = IOHIDDeviceGetProperty(device, key);
    if (!value || CFGetTypeID(value) != CFNumberGetTypeID())
        return 0;

    int64_t number = 0;
    if (!CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberSInt64Type, &number)
        || number < 0)
        return 0;
    return static_cast<uint64_t>(number);
}

QString macString(CFStringRef string)
{
    const CFIndex bufferSize = CFStringGetMaximumSizeForEncoding(
        CFStringGetLength(string), kCFStringEncodingUTF8) + 1;
    std::vector<char> buffer(static_cast<size_t>(bufferSize));
    if (!CFStringGetCString(string, buffer.data(), bufferSize, kCFStringEncodingUTF8))
        return {};
    return QString::fromUtf8(buffer.data());
}

QString macStringProperty(IOHIDDeviceRef device, CFStringRef key)
{
    CFTypeRef value = IOHIDDeviceGetProperty(device, key);
    if (!value || CFGetTypeID(value) != CFStringGetTypeID())
        return {};
    return macString(static_cast<CFStringRef>(value));
}

int macInterfaceNumber(io_service_t service)
{
    CFTypeRef value = IORegistryEntrySearchCFProperty(
        service, kIOServicePlane, CFSTR(kUSBHostMatchingPropertyInterfaceNumber),
        kCFAllocatorDefault, kIORegistryIterateParents);
    if (!value)
        return -1;

    int interfaceNumber = -1;
    if (CFGetTypeID(value) == CFNumberGetTypeID()) {
        int32_t number = -1;
        if (CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberSInt32Type, &number))
            interfaceNumber = number;
    } else if (CFGetTypeID(value) == CFStringGetTypeID()) {
        bool ok = false;
        const int number = macString(static_cast<CFStringRef>(value)).toInt(&ok, 0);
        if (ok)
            interfaceNumber = number;
    }
    CFRelease(value);
    return interfaceNumber;
}

HidDeviceEntry macHidEntry(io_service_t service, IOHIDDeviceRef device)
{
    HidDeviceEntry entry;
    entry.vid = static_cast<uint16_t>(macNumberProperty(device, CFSTR(kIOHIDVendorIDKey)));
    entry.pid = static_cast<uint16_t>(macNumberProperty(device, CFSTR(kIOHIDProductIDKey)));
    entry.interfaceNumber = macInterfaceNumber(service);
    entry.productName = macStringProperty(device, CFSTR(kIOHIDProductKey));
    if (entry.productName.isEmpty())
        entry.productName = QStringLiteral("USB HID Device");

    uint64_t registryId = 0;
    IORegistryEntryGetRegistryEntryID(service, &registryId);
    entry.inputReportLength = static_cast<int>(
        macNumberProperty(device, CFSTR(kIOHIDMaxInputReportSizeKey)));
    entry.featureReportLength = static_cast<int>(
        macNumberProperty(device, CFSTR(kIOHIDMaxFeatureReportSizeKey)));

    if (entry.interfaceNumber < 0 && isAttackSharkDevice(entry.vid, entry.pid)
        && entry.inputReportLength >= 5
        && entry.featureReportLength >= kMacConfigFeatureReportMinLength) {
        entry.interfaceNumber = kConfigInterface;
    }

    entry.path = QStringLiteral("macos-hid://%1/%2/%3/%4")
        .arg(static_cast<uint>(entry.vid), 4, 16, QLatin1Char('0'))
        .arg(static_cast<uint>(entry.pid), 4, 16, QLatin1Char('0'))
        .arg(static_cast<qulonglong>(registryId), 0, 16)
        .arg(entry.interfaceNumber);
    entry.inputPath = entry.path;
    entry.usbDirPath = QString::number(static_cast<qulonglong>(registryId), 16);
    return entry;
}

template <typename Callback>
void forEachMacHidDevice(Callback callback)
{
    IOHIDManagerRef manager = IOHIDManagerCreate(
        kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!manager) {
        qWarning() << "Could not create the macOS HID manager.";
        return;
    }

    IOHIDManagerSetDeviceMatching(manager, nullptr);
    const IOReturn openResult = IOHIDManagerOpen(manager, kIOHIDOptionsTypeNone);
    if (openResult != kIOReturnSuccess) {
        qWarning() << "Could not open macOS HID manager (IOKit error"
                   << static_cast<uint32_t>(openResult) << ").";
    }

    CFSetRef devices = IOHIDManagerCopyDevices(manager);
    if (!devices) {
        qWarning() << "macOS HID manager returned no device set.";
        if (openResult == kIOReturnSuccess)
            IOHIDManagerClose(manager, kIOHIDOptionsTypeNone);
        CFRelease(manager);
        return;
    }

    const CFIndex deviceCount = CFSetGetCount(devices);
    if (qEnvironmentVariableIsSet("ATTACKSHARK_DEBUG"))
        qInfo() << "macOS HID scan:" << deviceCount << "devices";

    std::vector<const void *> deviceValues(static_cast<size_t>(deviceCount));
    if (deviceCount > 0) {
        CFSetGetValues(devices, deviceValues.data());
    }

    for (const void *value : deviceValues) {
        auto device = static_cast<IOHIDDeviceRef>(const_cast<void *>(value));
        const io_service_t service = IOHIDDeviceGetService(device);
        if (service == IO_OBJECT_NULL)
            continue;

        const HidDeviceEntry entry = macHidEntry(service, device);
        if (qEnvironmentVariableIsSet("ATTACKSHARK_DEBUG")
            && entry.vid == kVendorId) {
            qInfo().noquote() << "macOS Attack Shark HID collection:"
                              << QStringLiteral("VID=%1 PID=%2 interface=%3 input=%4 feature=%5")
                                     .arg(entry.vid, 4, 16, QLatin1Char('0'))
                                     .arg(entry.pid, 4, 16, QLatin1Char('0'))
                                     .arg(entry.interfaceNumber)
                                     .arg(entry.inputReportLength)
                                     .arg(entry.featureReportLength);
        }

        if (callback(service, device, entry)) {
            break;
        }
    }

    CFRelease(devices);
    if (openResult == kIOReturnSuccess)
        IOHIDManagerClose(manager, kIOHIDOptionsTypeNone);
    CFRelease(manager);
}

IOHIDDeviceRef openMacHidDevice(const QString &path, HidDeviceEntry *entryOut = nullptr)
{
    IOHIDDeviceRef matchedDevice = nullptr;
    forEachMacHidDevice([&](io_service_t, IOHIDDeviceRef device, const HidDeviceEntry &entry) {
        if (entry.path != path || entry.interfaceNumber != kConfigInterface)
            return false;
        if (entryOut)
            *entryOut = entry;
        CFRetain(device);
        matchedDevice = device;
        return true;
    });
    return matchedDevice;
}
#endif

const uint8_t kPollingRatePayloads[4][2] = {
    {0x08, 0xF7}, // 125 Hz
    {0x04, 0xFB}, // 250 Hz
    {0x02, 0xFD}, // 500 Hz
    {0x01, 0xFE}, // 1000 Hz
};

#if defined(Q_OS_WIN)
int interfaceNumberFromHardwareIds(const QString &hardwareIds)
{
    static const QRegularExpression interfacePattern(QStringLiteral("&MI_([0-9A-Fa-f]{2})"));
    const QRegularExpressionMatch match = interfacePattern.match(hardwareIds);
    if (!match.hasMatch())
        return -1;
    bool ok = false;
    const int number = match.captured(1).toInt(&ok, 16);
    return ok ? number : -1;
}

QList<HidDeviceEntry> scanHidDevices()
{
    QList<HidDeviceEntry> collections;
    GUID hidGuid {};
    HidD_GetHidGuid(&hidGuid);

    HDEVINFO devices = SetupDiGetClassDevsW(
        &hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devices == INVALID_HANDLE_VALUE)
        return collections;

    for (DWORD index = 0; ; ++index) {
        SP_DEVICE_INTERFACE_DATA interfaceData {};
        interfaceData.cbSize = sizeof(interfaceData);
        if (!SetupDiEnumDeviceInterfaces(devices, nullptr, &hidGuid, index, &interfaceData))
            break;

        SP_DEVINFO_DATA deviceInfo {};
        deviceInfo.cbSize = sizeof(deviceInfo);
        DWORD requiredSize = 0;
        SetupDiGetDeviceInterfaceDetailW(
            devices, &interfaceData, nullptr, 0, &requiredSize, &deviceInfo);
        if (requiredSize == 0)
            continue;

        std::vector<uint8_t> detailBuffer(requiredSize);
        auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(detailBuffer.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        deviceInfo.cbSize = sizeof(deviceInfo);
        if (!SetupDiGetDeviceInterfaceDetailW(
                devices, &interfaceData, detail, requiredSize, nullptr, &deviceInfo))
            continue;

        HANDLE handle = CreateFileW(
            detail->DevicePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            continue;

        HIDD_ATTRIBUTES attributes {};
        attributes.Size = sizeof(attributes);
        if (!HidD_GetAttributes(handle, &attributes)) {
            CloseHandle(handle);
            continue;
        }

        DWORD idsSize = 0;
        SetupDiGetDeviceRegistryPropertyW(
            devices, &deviceInfo, SPDRP_HARDWAREID, nullptr, nullptr, 0, &idsSize);
        std::vector<wchar_t> ids((idsSize / sizeof(wchar_t)) + 1, L'\0');
        if (idsSize > 0) {
            SetupDiGetDeviceRegistryPropertyW(
                devices, &deviceInfo, SPDRP_HARDWAREID, nullptr,
                reinterpret_cast<PBYTE>(ids.data()), idsSize, nullptr);
        }

        QString hardwareIds;
        for (const wchar_t *id = ids.data(); *id; id += std::wcslen(id) + 1)
            hardwareIds += QString::fromWCharArray(id) + QLatin1Char('\n');

        wchar_t product[256] {};
        QString productName = HidD_GetProductString(handle, product, sizeof(product))
            ? QString::fromWCharArray(product).trimmed()
            : QString();
        if (productName.isEmpty())
            productName = QStringLiteral("HID device");

        HidDeviceEntry entry;
        entry.path = QString::fromWCharArray(detail->DevicePath);
        entry.productName = productName;
        entry.vid = attributes.VendorID;
        entry.pid = attributes.ProductID;
        entry.interfaceNumber = interfaceNumberFromHardwareIds(hardwareIds);

        wchar_t parentInstanceId[MAX_DEVICE_ID_LEN] {};
        DEVINST parent = 0;
        if (CM_Get_Parent(&parent, deviceInfo.DevInst, 0) == CR_SUCCESS
            && CM_Get_Device_IDW(parent, parentInstanceId,
                                 static_cast<ULONG>(std::size(parentInstanceId)), 0) == CR_SUCCESS) {
            entry.usbDirPath = QString::fromWCharArray(parentInstanceId);
        }

        PHIDP_PREPARSED_DATA preparsedData = nullptr;
        if (HidD_GetPreparsedData(handle, &preparsedData)) {
            HIDP_CAPS capabilities {};
            if (HidP_GetCaps(preparsedData, &capabilities) == HIDP_STATUS_SUCCESS) {
                entry.inputReportLength = capabilities.InputReportByteLength;
                entry.featureReportLength = capabilities.FeatureReportByteLength;
            }
            HidD_FreePreparsedData(preparsedData);
        }
        collections.append(entry);
        CloseHandle(handle);
    }

    SetupDiDestroyDeviceInfoList(devices);

    QList<HidDeviceEntry> entries;
    for (HidDeviceEntry &entry : collections) {
        if (isAttackSharkDevice(entry.vid, entry.pid)
            && entry.interfaceNumber == kConfigInterface) {
            if (entry.featureReportLength == 0)
                continue;

            for (const HidDeviceEntry &sibling : collections) {
                if (sibling.usbDirPath == entry.usbDirPath
                    && sibling.interfaceNumber == kConfigInterface
                    && sibling.inputReportLength >= 5) {
                    entry.inputPath = sibling.path;
                    entry.inputReportLength = sibling.inputReportLength;
                    break;
                }
            }
            entries.append(entry);
        } else {
            entry.inputPath = entry.path;
            entries.append(entry);
        }
    }

    return entries;
}
#elif defined(Q_OS_MACOS)
QList<HidDeviceEntry> scanHidDevices()
{
    QList<HidDeviceEntry> entries;
    forEachMacHidDevice([&entries](io_service_t, IOHIDDeviceRef,
                                   const HidDeviceEntry &entry) {
        entries.append(entry);
        return false;
    });
    return entries;
}
#else
QString readSysfsLine(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    return QString::fromUtf8(f.readLine()).trimmed();
}

QList<HidDeviceEntry> scanHidDevices()
{
    QList<HidDeviceEntry> entries;
    QDir hidrawClassDir(QStringLiteral("/sys/class/hidraw"));
    const QStringList names = hidrawClassDir.entryList(
        QStringList{QStringLiteral("hidraw*")},
        QDir::Dirs | QDir::NoDotAndDotDot,
        QDir::Name);

    for (const QString &name : names) {
        const QString devSysPath = hidrawClassDir.absoluteFilePath(name + QStringLiteral("/device"));
        const QFileInfo devInfo(devSysPath);
        if (!devInfo.exists())
            continue;

        const QString canonicalDev = devInfo.canonicalFilePath();
        const QString ifaceDir = QFileInfo(canonicalDev + QStringLiteral("/..")).canonicalFilePath();
        const QString usbDir   = QFileInfo(canonicalDev + QStringLiteral("/../..")).canonicalFilePath();

        bool okVid = false, okPid = false, okIface = false;
        const uint16_t vid = static_cast<uint16_t>(readSysfsLine(usbDir + QStringLiteral("/idVendor")).toUInt(&okVid, 16));
        const uint16_t pid = static_cast<uint16_t>(readSysfsLine(usbDir + QStringLiteral("/idProduct")).toUInt(&okPid, 16));
        const int ifaceNum = static_cast<int>(readSysfsLine(ifaceDir + QStringLiteral("/bInterfaceNumber")).toInt(&okIface, 16));

        if (!okVid || !okPid)
            continue;

        QString prod = readSysfsLine(usbDir + QStringLiteral("/product"));
        const QString mfg = readSysfsLine(usbDir + QStringLiteral("/manufacturer"));
        if (prod.isEmpty())
            prod = QStringLiteral("USB HID Device");
        if (!mfg.isEmpty() && !prod.startsWith(mfg, Qt::CaseInsensitive))
            prod = mfg + QStringLiteral(" ") + prod;

        HidDeviceEntry entry;
        entry.path            = QStringLiteral("/dev/") + name;
        entry.inputPath       = entry.path;
        entry.usbDirPath      = usbDir;
        entry.productName     = prod;
        entry.vid             = vid;
        entry.pid             = pid;
        entry.interfaceNumber = okIface ? ifaceNum : -1;
        entries.append(entry);
    }

    return entries;
}
#endif

#if defined(Q_OS_WIN)
QString inputPathForConfigPath(const QString &configPath)
{
    for (const HidDeviceEntry &entry : scanHidDevices()) {
        const bool matches = entry.path.compare(configPath, Qt::CaseInsensitive) == 0;
        if (matches)
            return entry.inputPath;
    }
    return {};
}
#endif

} // namespace

AttackSharkDevice::AttackSharkDevice(QObject *parent)
    : QObject(parent)
{
    m_hotplugTimer = new QTimer(this);
    m_hotplugTimer->setInterval(kHotplugCheckIntervalMs);
    connect(m_hotplugTimer, &QTimer::timeout,
            this, &AttackSharkDevice::checkHotplugTransition);
    m_hotplugTimer->start();
}

AttackSharkDevice::~AttackSharkDevice()
{
    closeDevice();
}

QList<DeviceInfo> AttackSharkDevice::enumerateDevices(bool allHidDevices)
{
    QList<DeviceInfo> result;
    const QList<HidDeviceEntry> entries = scanHidDevices();

    for (const HidDeviceEntry &e : entries) {
        const bool isAttackShark = isAttackSharkDevice(e.vid, e.pid);

        if (!allHidDevices) {
            if (!isAttackShark || e.interfaceNumber != kConfigInterface)
                continue;
        } else {
            // In "all devices" mode, prefer interface 2 for multi-interface Attack Shark devices
            if (isAttackShark && e.interfaceNumber != kConfigInterface)
                continue;
        }

        DeviceInfo info;
        info.path       = e.path;
        info.vid        = e.vid;
        info.pid        = e.pid;
        info.isWired    = (e.vid == kVendorId && isWiredPid(e.pid));

        if (isAttackShark) {
            info.name = info.isWired
                ? QStringLiteral("Attack Shark X11 (Wired / Charging)")
                : QStringLiteral("Attack Shark X11 (2.4G Wireless)");
        } else {
            info.name = e.productName;
        }

        result.append(info);
    }

    return result;
}

QString AttackSharkDevice::findDefaultDevicePath()
{
    const QList<DeviceInfo> devices = enumerateDevices(false);
    // Prioritize Wired mode if plugged in (since the mouse turns off its 2.4G radio when charging via USB)
    for (const DeviceInfo &d : devices) {
        if (d.isWired)
            return d.path;
    }
    for (const DeviceInfo &d : devices) {
        if (!d.isWired)
            return d.path;
    }
    return {};
}

QString AttackSharkDevice::resolveConfigDevicePath(const QString &devicePath, bool *isWiredOut)
{
    const QList<HidDeviceEntry> entries = scanHidDevices();

    // Check if an Attack Shark X11 Wired connection is currently active.
    // When the USB charging cable is plugged in, the mouse switches to Wired USB mode (1d57:fa61)
    // and stops talking to the 2.4G wireless dongle (1d57:fa60), even if the dongle stays plugged in.
    QString activeWiredPath;
    QString activeWirelessPath;
    for (const HidDeviceEntry &e : entries) {
        if (e.vid == kVendorId && e.interfaceNumber == kConfigInterface) {
            if (isWiredPid(e.pid) && activeWiredPath.isEmpty()) {
                activeWiredPath = e.path;
            } else if (e.pid == kProductIdWireless && activeWirelessPath.isEmpty()) {
                activeWirelessPath = e.path;
            }
        }
    }

#if defined(Q_OS_WIN)
    for (const HidDeviceEntry &e : entries) {
        if (e.path.compare(devicePath, Qt::CaseInsensitive) != 0)
            continue;
        if (isAttackSharkDevice(e.vid, e.pid) && !activeWiredPath.isEmpty()) {
            if (isWiredOut)
                *isWiredOut = true;
            return activeWiredPath;
        }
        if (e.interfaceNumber == kConfigInterface) {
            if (isWiredOut)
                *isWiredOut = e.vid == kVendorId && isWiredPid(e.pid);
            return e.path;
        }
        break;
    }
#elif defined(Q_OS_MACOS)
    for (const HidDeviceEntry &e : entries) {
        if (e.path != devicePath)
            continue;
        if (isAttackSharkDevice(e.vid, e.pid) && !activeWiredPath.isEmpty()) {
            if (isWiredOut)
                *isWiredOut = true;
            return activeWiredPath;
        }
        if (isAttackSharkDevice(e.vid, e.pid)
            && e.interfaceNumber == kConfigInterface) {
            if (isWiredOut)
                *isWiredOut = isWiredPid(e.pid);
            return e.path;
        }
        break;
    }
#else
    // 1. If devicePath is a specific /dev/hidraw* node, inspect what device it belongs to
    if (devicePath.startsWith(QStringLiteral("/dev/hidraw"))) {
        for (const HidDeviceEntry &e : entries) {
            if (e.path == devicePath) {
                // If the user/settings selected an Attack Shark X11 (e.g. wireless dongle),
                // but the mouse is currently plugged in via USB cable, prioritize the active wired node!
                if (isAttackSharkDevice(e.vid, e.pid) && !activeWiredPath.isEmpty()) {
                    if (isWiredOut)
                        *isWiredOut = true;
                    return activeWiredPath;
                }
                if (e.interfaceNumber == kConfigInterface) {
                    if (isWiredOut)
                        *isWiredOut = (e.vid == kVendorId && isWiredPid(e.pid));
                    return e.path;
                }
                // Find sibling Interface 2 on the same USB device
                for (const HidDeviceEntry &sibling : entries) {
                    if (sibling.usbDirPath == e.usbDirPath && sibling.interfaceNumber == kConfigInterface) {
                        if (isWiredOut)
                            *isWiredOut = (sibling.vid == kVendorId && isWiredPid(sibling.pid));
                        return sibling.path;
                    }
                }
                break;
            }
        }
    }
#endif

    // 2. Fallback / auto-priority: Wired Attack Shark X11 first, then 2.4G Wireless Attack Shark X11
    if (!activeWiredPath.isEmpty()) {
        if (isWiredOut)
            *isWiredOut = true;
        return activeWiredPath;
    }
    if (!activeWirelessPath.isEmpty()) {
        if (isWiredOut)
            *isWiredOut = false;
        return activeWirelessPath;
    }

    return {};
}

bool AttackSharkDevice::openDevice(const QString &devicePath)
{
    closeDevice();

    bool wired = false;
    const QString interfacePath = resolveConfigDevicePath(devicePath, &wired);
    if (interfacePath.isEmpty())
        return false;

#if defined(Q_OS_WIN)
    const QString inputPath = inputPathForConfigPath(interfacePath);
    if (inputPath.isEmpty())
        return false;

    if (qEnvironmentVariableIsSet("ATTACKSHARK_DEBUG"))
        qInfo().noquote() << "HID input interface" << inputPath;

    auto state = std::make_unique<WindowsReadState>();
    state->readHandle = CreateFileW(
        reinterpret_cast<LPCWSTR>(inputPath.utf16()), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED, nullptr);
    if (state->readHandle == INVALID_HANDLE_VALUE)
        return false;

    state->featureHandle = CreateFileW(
        reinterpret_cast<LPCWSTR>(interfacePath.utf16()), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (state->featureHandle == INVALID_HANDLE_VALUE)
        return false;

    PHIDP_PREPARSED_DATA preparsedData = nullptr;
    if (!HidD_GetPreparsedData(state->featureHandle, &preparsedData))
        return false;
    HIDP_CAPS capabilities {};
    if (HidP_GetCaps(preparsedData, &capabilities) != HIDP_STATUS_SUCCESS) {
        HidD_FreePreparsedData(preparsedData);
        return false;
    }
    state->featureReportLength = capabilities.FeatureReportByteLength;
    HidD_FreePreparsedData(preparsedData);
    if (state->featureReportLength == 0)
        return false;

    preparsedData = nullptr;
    if (!HidD_GetPreparsedData(state->readHandle, &preparsedData))
        return false;
    capabilities = {};
    if (HidP_GetCaps(preparsedData, &capabilities) != HIDP_STATUS_SUCCESS) {
        HidD_FreePreparsedData(preparsedData);
        return false;
    }
    state->buffer.resize(capabilities.InputReportByteLength);
    HidD_FreePreparsedData(preparsedData);
    if (state->buffer.empty())
        return false;

    state->readEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!state->readEvent)
        return false;
    state->overlapped.hEvent = state->readEvent;
    state->notifier = new QWinEventNotifier(state->readEvent, this);
    connect(state->notifier, &QWinEventNotifier::activated, this,
            [this](HANDLE) { onWindowsReadReady(); });
    m_windows = std::move(state);
#elif defined(Q_OS_MACOS)
    auto state = std::make_unique<MacOSReadState>();
    HidDeviceEntry entry;
    state->device = openMacHidDevice(interfacePath, &entry);
    if (!state->device || entry.featureReportLength <= 0
        || entry.inputReportLength <= 0)
        return false;

    const IOReturn openResult = IOHIDDeviceOpen(
        state->device, kIOHIDOptionsTypeNone);
    if (openResult != kIOReturnSuccess) {
        qWarning() << "Could not open macOS HID interface (IOKit error"
                   << static_cast<uint32_t>(openResult) << ").";
        return false;
    }

    state->isOpen = true;
    state->owner = this;
    state->featureReportLength = static_cast<uint32_t>(entry.featureReportLength);
    state->inputReportBuffer.resize(
        static_cast<size_t>(std::max(entry.inputReportLength, 64)));
    state->runLoop = CFRunLoopGetCurrent();
    CFRetain(state->runLoop);
    IOHIDDeviceRegisterInputReportCallback(
        state->device, state->inputReportBuffer.data(),
        static_cast<CFIndex>(state->inputReportBuffer.size()),
        &MacOSReadState::inputReportCallback, state.get());
    IOHIDDeviceScheduleWithRunLoop(
        state->device, state->runLoop, kCFRunLoopDefaultMode);
    state->isScheduled = true;
    m_macos = std::move(state);
#else
    int fd = ::open(interfacePath.toUtf8().constData(), O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        fd = ::open(interfacePath.toUtf8().constData(), O_RDONLY | O_NONBLOCK);
        if (fd < 0)
            return false;
    }
#endif

    m_devicePath = devicePath;
    m_interfacePath = interfacePath;
    m_isWired    = wired;
    m_connected  = true;

#if defined(Q_OS_WIN)
    if (!startWindowsRead()) {
        closeDevice();
        return false;
    }
#elif defined(Q_OS_MACOS)
    if (qEnvironmentVariableIsSet("ATTACKSHARK_DEBUG"))
        qInfo().noquote() << "HID input interface" << interfacePath;
#else
    m_fd = fd;
    m_readNotifier = new QSocketNotifier(m_fd, QSocketNotifier::Read, this);
    connect(m_readNotifier, &QSocketNotifier::activated,
            this, &AttackSharkDevice::onDeviceReadyRead);
#endif

    if (m_isWired) {
        // In Wired USB mode, the mouse is charging via cable
        m_lastBattery.isCharging = true;
        emit batteryStatusChanged(m_lastBattery);
    } else {
        m_lastBattery.isCharging = false;
        emit batteryStatusChanged(m_lastBattery);
    }

    emit connectionModeChanged(m_isWired, m_interfacePath);

    // Drain any buffered reports immediately
    onDeviceReadyRead();
    return true;
}

void AttackSharkDevice::closeDevice()
{
#if defined(Q_OS_WIN)
    m_windows.reset();
#elif defined(Q_OS_MACOS)
    m_macos.reset();
#else
    if (m_readNotifier) {
        m_readNotifier->setEnabled(false);
        m_readNotifier->deleteLater();
        m_readNotifier = nullptr;
    }
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
#endif
    m_connected = false;
    m_interfacePath.clear();
    m_isWired = false;
}

void AttackSharkDevice::checkHotplugTransition()
{
    bool preferredWired = false;
    const QString preferredPath = resolveConfigDevicePath(m_devicePath, &preferredWired);

    if (preferredPath.isEmpty()) {
        if (m_connected) {
            closeDevice();
            emit deviceDisconnected();
        }
        return;
    }

    // Automatically switch between Wired Charging mode (1d57:fa61) and 2.4G Wireless mode (1d57:fa60)
    // when the user plugs in or unplugs the USB cable
    bool pathChanged = preferredPath != m_interfacePath;
#if defined(Q_OS_WIN)
    pathChanged = preferredPath.compare(m_interfacePath, Qt::CaseInsensitive) != 0;
#endif
    if (!m_connected || pathChanged || preferredWired != m_isWired) {
        const QString savedPath = m_devicePath;
        openDevice(savedPath);
    }
}

void AttackSharkDevice::onDeviceReadyRead()
{
#if defined(Q_OS_WIN)
    if (m_windows && WaitForSingleObject(m_windows->readEvent, 0) == WAIT_OBJECT_0)
        onWindowsReadReady();
#elif defined(Q_OS_MACOS)
    return;
#else
    if (m_fd < 0)
        return;

    uint8_t buf[64];
    while (true) {
        const ssize_t n = ::read(m_fd, buf, sizeof(buf));
        if (n > 0) {
            parseIncomingReport(buf, static_cast<int>(n));
        } else {
            if (n < 0 && (errno == ENODEV || errno == EIO || errno == EBADF)) {
                closeDevice();
                emit deviceDisconnected();
            }
            break;
        }
    }
#endif
}

 #if defined(Q_OS_WIN)
bool AttackSharkDevice::startWindowsRead()
{
    if (!m_windows || m_windows->readHandle == INVALID_HANDLE_VALUE)
        return false;

    ResetEvent(m_windows->readEvent);
    m_windows->overlapped = {};
    m_windows->overlapped.hEvent = m_windows->readEvent;

    if (ReadFile(m_windows->readHandle, m_windows->buffer.data(),
                 static_cast<DWORD>(m_windows->buffer.size()), nullptr,
                 &m_windows->overlapped))
        return true;

    return GetLastError() == ERROR_IO_PENDING;
}

void AttackSharkDevice::onWindowsReadReady()
{
    if (!m_connected || !m_windows)
        return;

    m_windows->notifier->setEnabled(false);
    DWORD bytesRead = 0;
    if (!GetOverlappedResult(m_windows->readHandle, &m_windows->overlapped,
                             &bytesRead, FALSE)) {
        closeDevice();
        emit deviceDisconnected();
        return;
    }

    ResetEvent(m_windows->readEvent);
    if (bytesRead > 0)
        parseIncomingReport(m_windows->buffer.data(), static_cast<int>(bytesRead));

    if (!startWindowsRead()) {
        closeDevice();
        emit deviceDisconnected();
        return;
    }
    m_windows->notifier->setEnabled(true);
}
#endif

void AttackSharkDevice::parseIncomingReport(const uint8_t *buf, int length)
{
    if (qEnvironmentVariableIsSet("ATTACKSHARK_DEBUG")) {
        qInfo().noquote() << "RX report"
                          << QByteArray(reinterpret_cast<const char *>(buf), length).toHex(' ');
    }

    // Attack Shark X11 wireless packet handling on Interface 2:
    // 1. DPI Stage Switch Notification from physical mouse button:
    // Signature: [0x03, 0x10, 0x10, <stage 1-based>, 0x00]
    if (length >= 4 && buf[0] == 0x03 && buf[1] == 0x10 && buf[2] == 0x10) {
        int stage1Based = static_cast<int>(buf[3]);
        if (stage1Based == 0 && length >= 5) {
            stage1Based = static_cast<int>(buf[4]);
        }
        if (stage1Based >= 1 && stage1Based <= kDpiStagesCount) {
            emit activeDpiStageChanged(stage1Based - 1);
        }
    }

    // 1b. Command acknowledgement from the firmware:
    // Signature: [0x03, 0x10 or 0x55, 0x50, <status 0=ok>, <reportId>]
    if (length >= 5 && buf[0] == 0x03 && (buf[1] == 0x10 || buf[1] == 0x55)
        && buf[2] == 0x50) {
        emit commandAcknowledged(static_cast<int>(buf[4]), buf[3] == 0x00);
    }

    // 2. Battery & Charging status telemetry report:
    // - Beken 10-step firmware:  [0x03, 0x10, 0x40, <state>, <level 1..10 (0x01..0x0a = 10%..100%)>]
    // - Standard 100-step fw:    [0x03, 0x55, 0x40, <state>, <percentage 0..100 (0x00..0x64)>]
    if (length >= 5 && buf[0] == 0x03 && buf[2] == 0x40 && (buf[1] == 0x10 || buf[1] == 0x55)) {
        const uint8_t state = buf[3];
        const int raw = static_cast<int>(buf[4]);
        int pct = raw;
        if (buf[1] == 0x10 && raw <= 10) {
            pct = raw * 10;
        }
        pct = std::clamp(pct, 0, 100);

        // Keep the charging indicator active while docked, including after the battery is full.
        const bool charging = m_isWired || state == 0x02 || state == 0x03;

        if (m_lastBattery.percentage != pct || m_lastBattery.isCharging != charging) {
            m_lastBattery.percentage = pct;
            m_lastBattery.isCharging = charging;
            emit batteryStatusChanged(m_lastBattery);
        }
    }
}

BatteryStatus AttackSharkDevice::pollBatteryOnce(int timeoutMs)
{
    // Check if wired/wireless mode changed first
    checkHotplugTransition();

    if (!m_connected)
        return m_lastBattery;

    onDeviceReadyRead();
    if (m_isWired) {
        m_lastBattery.isCharging = true;
        return m_lastBattery;
    }

    if (m_lastBattery.percentage >= 0)
        return m_lastBattery;

#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    QEventLoop waitLoop;
    const QMetaObject::Connection connection = connect(
        this, &AttackSharkDevice::batteryStatusChanged, &waitLoop,
        [&waitLoop](const BatteryStatus &) { waitLoop.quit(); });
    QTimer::singleShot(std::max(timeoutMs, 0), &waitLoop, &QEventLoop::quit);
    waitLoop.exec();
    disconnect(connection);
#else
    struct pollfd pfd {};
    pfd.fd     = m_fd;
    pfd.events = POLLIN;

    const int rc = ::poll(&pfd, 1, timeoutMs);
    if (rc > 0 && (pfd.revents & POLLIN)) {
        onDeviceReadyRead();
    }
#endif

    return m_lastBattery;
}

bool AttackSharkDevice::sendFeatureReport(const uint8_t *data, size_t length, QString *errorMessage)
{
    // Ensure we are targeting the active interface (e.g. Wired if plugged in via USB)
    checkHotplugTransition();

#if defined(Q_OS_WIN)
    HANDLE targetHandle = INVALID_HANDLE_VALUE;
    USHORT reportLength = 0;
    bool tempOpened = false;

    if (m_windows && m_connected
        && m_windows->featureHandle != INVALID_HANDLE_VALUE) {
        targetHandle = m_windows->featureHandle;
        reportLength = m_windows->featureReportLength;
    } else {
        const QString interfacePath = m_interfacePath.isEmpty()
            ? resolveConfigDevicePath(m_devicePath)
            : m_interfacePath;
        if (interfacePath.isEmpty()) {
            if (errorMessage)
                *errorMessage = QStringLiteral("Attack Shark X11 configuration interface not found.");
            return false;
        }

        targetHandle = CreateFileW(
            reinterpret_cast<LPCWSTR>(interfacePath.utf16()), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (targetHandle == INVALID_HANDLE_VALUE) {
            if (errorMessage) {
                *errorMessage = QStringLiteral("Cannot open HID interface (Windows error %1).")
                    .arg(GetLastError());
            }
            return false;
        }
        tempOpened = true;

        PHIDP_PREPARSED_DATA preparsedData = nullptr;
        if (HidD_GetPreparsedData(targetHandle, &preparsedData)) {
            HIDP_CAPS capabilities {};
            if (HidP_GetCaps(preparsedData, &capabilities) == HIDP_STATUS_SUCCESS)
                reportLength = capabilities.FeatureReportByteLength;
            HidD_FreePreparsedData(preparsedData);
        }
    }

    if (reportLength == 0 || length > reportLength) {
        if (tempOpened)
            CloseHandle(targetHandle);
        if (errorMessage) {
            if (reportLength == 0) {
                *errorMessage = QStringLiteral("The HID collection does not expose Feature Reports.");
            } else {
                *errorMessage = QStringLiteral("Feature Report 0x%1 is %2 bytes, but the HID collection supports at most %3 bytes.")
                    .arg(static_cast<unsigned int>(data[0]))
                    .arg(static_cast<qulonglong>(length))
                    .arg(reportLength);
            }
        }
        return false;
    }

    std::vector<uint8_t> buffer(reportLength, 0);
    std::memcpy(buffer.data(), data, length);
    SetLastError(ERROR_SUCCESS);
    const bool success = HidD_SetFeature(targetHandle, buffer.data(), reportLength);
    const DWORD lastError = GetLastError();

    if (qEnvironmentVariableIsSet("ATTACKSHARK_DEBUG")) {
        qInfo().noquote() << "TX report"
                          << QByteArray(reinterpret_cast<const char *>(data), static_cast<int>(length)).toHex(' ')
                          << "ok=" << success;
    }

    if (tempOpened)
        CloseHandle(targetHandle);

    if (!success) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("HidD_SetFeature failed (Windows error %1).")
                .arg(lastError);
        }
        return false;
    }
    return true;
#elif defined(Q_OS_MACOS)
    IOHIDDeviceRef targetDevice = nullptr;
    uint32_t reportLength = 0;
    bool tempOpened = false;

    if (m_macos && m_connected && m_macos->device) {
        targetDevice = m_macos->device;
        reportLength = m_macos->featureReportLength;
    } else {
        const QString interfacePath = m_interfacePath.isEmpty()
            ? resolveConfigDevicePath(m_devicePath)
            : m_interfacePath;
        if (interfacePath.isEmpty()) {
            if (errorMessage)
                *errorMessage = QStringLiteral("Attack Shark X11 configuration interface not found.");
            return false;
        }

        HidDeviceEntry entry;
        targetDevice = openMacHidDevice(interfacePath, &entry);
        if (!targetDevice) {
            if (errorMessage)
                *errorMessage = QStringLiteral("Cannot open the macOS HID interface.");
            return false;
        }
        reportLength = static_cast<uint32_t>(entry.featureReportLength);

        const IOReturn openResult = IOHIDDeviceOpen(
            targetDevice, kIOHIDOptionsTypeNone);
        if (openResult != kIOReturnSuccess) {
            CFRelease(targetDevice);
            if (errorMessage) {
                *errorMessage = QStringLiteral("Cannot open HID interface (macOS IOKit error 0x%1).")
                    .arg(static_cast<uint32_t>(openResult), 8, 16, QLatin1Char('0'));
            }
            return false;
        }
        tempOpened = true;
    }

    if (reportLength == 0 || length > reportLength) {
        if (tempOpened) {
            IOHIDDeviceClose(targetDevice, kIOHIDOptionsTypeNone);
            CFRelease(targetDevice);
        }
        if (errorMessage) {
            if (reportLength == 0) {
                *errorMessage = QStringLiteral("The HID collection does not expose Feature Reports.");
            } else {
                *errorMessage = QStringLiteral("Feature Report 0x%1 is %2 bytes, but the HID collection supports at most %3 bytes.")
                    .arg(static_cast<unsigned int>(data[0]))
                    .arg(static_cast<qulonglong>(length))
                    .arg(reportLength);
            }
        }
        return false;
    }

    std::vector<uint8_t> buffer(reportLength, 0);
    std::memcpy(buffer.data(), data, length);
    const IOReturn result = IOHIDDeviceSetReport(
        targetDevice, kIOHIDReportTypeFeature, data[0],
        buffer.data(), static_cast<CFIndex>(reportLength));

    if (qEnvironmentVariableIsSet("ATTACKSHARK_DEBUG")) {
        qInfo().noquote() << "TX report"
                          << QByteArray(reinterpret_cast<const char *>(data), static_cast<int>(length)).toHex(' ')
                          << "ok=" << (result == kIOReturnSuccess);
    }

    if (tempOpened) {
        IOHIDDeviceClose(targetDevice, kIOHIDOptionsTypeNone);
        CFRelease(targetDevice);
    }

    if (result != kIOReturnSuccess) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("IOHIDDeviceSetReport failed (macOS IOKit error 0x%1).")
                .arg(static_cast<uint32_t>(result), 8, 16, QLatin1Char('0'));
        }
        return false;
    }
    return true;
#else
    int targetFd = m_fd;
    bool tempOpened = false;

    if (targetFd < 0) {
        const QString interfacePath = m_interfacePath.isEmpty()
            ? resolveConfigDevicePath(m_devicePath)
            : m_interfacePath;
        if (interfacePath.isEmpty()) {
            if (errorMessage)
                *errorMessage = QStringLiteral("Attack Shark X11 configuration interface not found.");
            return false;
        }
        targetFd = ::open(interfacePath.toUtf8().constData(), O_RDWR | O_NONBLOCK);
        if (targetFd < 0) {
            if (errorMessage)
                *errorMessage = QStringLiteral("Cannot open %1: %2").arg(interfacePath, QString::fromLocal8Bit(std::strerror(errno)));
            return false;
        }
        tempOpened = true;
    }

    std::array<uint8_t, 64> buffer {};
    const size_t copyLen = std::min(length, buffer.size());
    std::memcpy(buffer.data(), data, copyLen);

    const int rc = ::ioctl(targetFd, HIDIOCSFEATURE(copyLen), buffer.data());
    const int savedErrno = errno;

    if (qEnvironmentVariableIsSet("ATTACKSHARK_DEBUG")) {
        qInfo().noquote() << "TX report" << QByteArray(reinterpret_cast<const char *>(data), static_cast<int>(copyLen)).toHex(' ')
                          << "rc=" << rc;
    }

    if (tempOpened)
        ::close(targetFd);

    if (rc < 0) {
        if (errorMessage)
            *errorMessage = QStringLiteral("HIDIOCSFEATURE failed: %1").arg(QString::fromLocal8Bit(std::strerror(savedErrno)));
        return false;
    }

    return true;
#endif
}

void AttackSharkDevice::buildPollingReport(PollingRate rate, uint8_t out[9])
{
    const int idx = std::clamp(static_cast<int>(rate), 0, 3);
    const uint8_t report[9] = {
        0x06, 0x09, 0x01,
        kPollingRatePayloads[idx][0],
        kPollingRatePayloads[idx][1],
        0x00, 0x00, 0x00, 0x00
    };
    std::memcpy(out, report, sizeof(report));
}

void AttackSharkDevice::buildDefaultButtonMappingReport(uint8_t out[59])
{
    constexpr int kSlotsStart = 3;
    constexpr int kSlotsEnd = 55;
    constexpr int kSlotSize = 3;
    constexpr uint8_t kDisabledButton = 0x01;

    std::memset(out, 0, 59);
    out[0] = 0x08;
    out[1] = 0x3B;
    out[2] = 0x01;
    for (int i = kSlotsStart; i < kSlotsEnd; i += kSlotSize)
        out[i] = kDisabledButton;

    out[3]  = 0x02; // Left click
    out[6]  = 0x03; // Right click
    out[9]  = 0x04; // Middle click
    out[18] = 0x0D; // DPI cycle
    out[21] = 0x06; // Forward
    out[24] = 0x05; // Backward
    out[51] = 0x09; // Scroll up
    out[54] = 0x0A; // Scroll down

    int sum = 0;
    for (int i = 2; i < 58; ++i)
        sum += out[i];
    out[58] = static_cast<uint8_t>((sum - 1) & 0xFF);
}

void AttackSharkDevice::buildColorAndPowerReport(const MouseConfig &config, uint8_t out[15])
{
    std::memset(out, 0, 15);
    out[0] = 0x05;
    out[1] = 0x0F;
    out[2] = 0x01;

    // Byte 3: Mode opcode (0x00=Off, 0x10=Static, 0x20=Breathing, 0x30=Neon, 0x40=Color Breathing, 0x50=Static DPI, 0x60=Breathing DPI)
    const int mode = std::clamp(static_cast<int>(config.colorMode), 0, 6);
    out[3] = static_cast<uint8_t>(mode << 4);

    const int sleepTime     = std::clamp(config.sleepTimeMin, 1, 30);
    const int deepSleepTime = std::clamp(config.deepSleepTimeMin, 1, 60);
    const int keyRespTime   = std::clamp(config.keyResponseTimeMs, 4, 50);

    const int speed      = std::clamp(static_cast<int>(config.ledSpeed), 1, 8);
    const int brightness = std::clamp(static_cast<int>(config.ledBrightness), 1, 8);

    const int bucket = (deepSleepTime - 1) / 16;
    out[4] = static_cast<uint8_t>((bucket << 4) | (speed & 0x0F));
    out[5] = static_cast<uint8_t>(((0x08 + (deepSleepTime * 0x10)) & 0xF0) | (brightness & 0x0F));

    // Bytes 6..8: RGB color for Static / Breathing
    if (config.colorMode == ColorMode::Disabled) {
        out[6] = 0x00;
        out[7] = 0x00;
        out[8] = 0x00;
    } else {
        out[6] = config.ledRed;
        out[7] = config.ledGreen;
        out[8] = config.ledBlue;
    }

    out[9]  = static_cast<uint8_t>(sleepTime * 2);
    out[10] = static_cast<uint8_t>(((keyRespTime - 4) / 2) + 2);

    // Bytes 11..12: 16-bit Big-Endian sum of bytes 3..10 inclusive
    uint16_t checksum = 0;
    for (int i = 3; i <= 10; ++i) {
        checksum = static_cast<uint16_t>(checksum + out[i]);
    }
    out[11] = static_cast<uint8_t>((checksum >> 8) & 0xFF);
    out[12] = static_cast<uint8_t>(checksum & 0xFF);
    out[13] = 0x00;
    out[14] = 0x00;
}

void AttackSharkDevice::buildDpiAndSensorReport(const MouseConfig &config, uint8_t out[56])
{
    const uint8_t activeStage1Based = static_cast<uint8_t>(
        std::clamp(config.activeDpiStage + 1, 1, kDpiStagesCount));

    // Compute Stage Mask (> 12000 DPI) for stages 1..5 + stage 6 (default 22000 DPI = bit 5)
    uint8_t stageMask = 0x20; // bit 5 set for stage 6 (22000 DPI)
    for (int i = 0; i < kDpiStagesCount; ++i) {
        if (config.dpiStages[i].needsStageMask()) {
            stageMask |= static_cast<uint8_t>(1u << i);
        }
    }

    uint8_t report[56] = {
        0x04, 0x38, 0x01,                                                     // Bytes 0..2: Header
        config.angleSnap ? uint8_t(0x01) : uint8_t(0x00),                     // Byte 3: Angle Snap
        config.rippleControl ? uint8_t(0x01) : uint8_t(0x00),                 // Byte 4: Ripple Control
        0x1f,                                                                 // Byte 5: Enable bitmask for 5 stages (0b00011111)
        stageMask,                                                            // Byte 6: Stage Mask A (DPI > 12000)
        stageMask,                                                            // Byte 7: Stage Mask B (duplicate)
        config.dpiStages[0].toHardwareIndex(),                                // Byte 8:  Stage 1 encoded DPI
        config.dpiStages[1].toHardwareIndex(),                                // Byte 9:  Stage 2 encoded DPI
        config.dpiStages[2].toHardwareIndex(),                                // Byte 10: Stage 3 encoded DPI
        config.dpiStages[3].toHardwareIndex(),                                // Byte 11: Stage 4 encoded DPI
        config.dpiStages[4].toHardwareIndex(),                                // Byte 12: Stage 5 encoded DPI
        0x81,                                                                 // Byte 13: Stage 6 encoded DPI (22000 default)
        0x00, 0x00,                                                           // Bytes 14..15: Fixed
        config.dpiStages[0].needsHighStageFlag() ? uint8_t(0x01) : uint8_t(0x00), // Byte 16: High Flag 1
        config.dpiStages[1].needsHighStageFlag() ? uint8_t(0x01) : uint8_t(0x00), // Byte 17: High Flag 2
        config.dpiStages[2].needsHighStageFlag() ? uint8_t(0x01) : uint8_t(0x00), // Byte 18: High Flag 3
        config.dpiStages[3].needsHighStageFlag() ? uint8_t(0x01) : uint8_t(0x00), // Byte 19: High Flag 4
        config.dpiStages[4].needsHighStageFlag() ? uint8_t(0x01) : uint8_t(0x00), // Byte 20: High Flag 5
        0x01,                                                                 // Byte 21: High Flag 6 (22000 DPI)
        0x00, 0x00,                                                           // Bytes 22..23: Fixed
        activeStage1Based,                                                    // Byte 24: Active DPI Stage (1..5)
        // Bytes 25..48: Stage indicator colors (8 stages * 3 bytes RGB)
        0xFF, 0x00, 0x00, // Stage 1: Red
        0x00, 0xFF, 0x00, // Stage 2: Green
        0x00, 0x00, 0xFF, // Stage 3: Blue
        0xFF, 0xFF, 0x00, // Stage 4: Yellow
        0x00, 0xFF, 0xFF, // Stage 5: Cyan
        0xFF, 0x00, 0xFF, // Stage 6: Purple (default)
        0xFF, 0x80, 0x00, // Stage 7: Orange (default)
        0xFF, 0xFF, 0xFF, // Stage 8: White (default)
        0x02,             // Byte 49: LOD = 2mm
        0x00, 0x00,       // Bytes 50..51: Checksum placeholder
        0x00, 0x00, 0x00, 0x00 // Bytes 52..55: Padding
    };

    // Calculate 16-bit Big-Endian checksum over bytes 3..49 inclusive
    uint16_t checksum = 0;
    for (int i = 3; i <= 49; ++i) {
        checksum = static_cast<uint16_t>(checksum + report[i]);
    }
    report[50] = static_cast<uint8_t>((checksum >> 8) & 0xFF);
    report[51] = static_cast<uint8_t>(checksum & 0xFF);

    std::memcpy(out, report, sizeof(report));
}

bool AttackSharkDevice::sendFeatureReportAndWaitForAck(
    const uint8_t *data, size_t length, QString *errorMessage)
{
    if (length == 0) {
        if (errorMessage)
            *errorMessage = QStringLiteral("Cannot wait for acknowledgement of an empty Feature Report.");
        return false;
    }

    const int reportId = static_cast<int>(data[0]);
    for (int attempt = 1; ; ++attempt) {
        waitForInterReportDelay();
        onDeviceReadyRead();

        bool receivedAck = false;
        bool ackSucceeded = false;
        QEventLoop waitLoop;
        QTimer timeout;
        timeout.setSingleShot(true);

        const QMetaObject::Connection ackConnection = connect(
            this, &AttackSharkDevice::commandAcknowledged, &waitLoop,
            [&waitLoop, reportId, &receivedAck, &ackSucceeded](int acknowledgedReportId, bool ok) {
                if (acknowledgedReportId != reportId)
                    return;
                receivedAck = true;
                ackSucceeded = ok;
                waitLoop.quit();
            });

        if (!sendFeatureReport(data, length, errorMessage)) {
            disconnect(ackConnection);
            return false;
        }

        connect(&timeout, &QTimer::timeout, &waitLoop, &QEventLoop::quit);
        timeout.start(kCommandAckTimeoutMs);
        if (!receivedAck)
            waitLoop.exec();
        disconnect(ackConnection);
        m_lastFeatureReportTime.restart();

        if (!receivedAck) {
            if (attempt < kMaxFeatureReportAttempts) {
                if (qEnvironmentVariableIsSet("ATTACKSHARK_DEBUG")) {
                    qInfo().noquote()
                        << QStringLiteral(
                               "No acknowledgement for Feature Report 0x%1; retrying (attempt %2 of %3).")
                               .arg(reportId, 2, 16, QLatin1Char('0'))
                               .arg(attempt + 1)
                               .arg(kMaxFeatureReportAttempts);
                }
                continue;
            }
            if (errorMessage) {
                *errorMessage = QStringLiteral(
                    "The device did not acknowledge Feature Report 0x%1 after %2 attempts. "
                    "The HID write was accepted, but the configuration was not confirmed.")
                    .arg(reportId, 2, 16, QLatin1Char('0'))
                    .arg(kMaxFeatureReportAttempts);
            }
            return false;
        }

        if (!ackSucceeded) {
            if (errorMessage) {
                *errorMessage = QStringLiteral("The device rejected Feature Report 0x%1.")
                    .arg(reportId, 2, 16, QLatin1Char('0'));
            }
            return false;
        }

        return true;
    }
}

void AttackSharkDevice::waitForInterReportDelay()
{
    if (!m_lastFeatureReportTime.isValid())
        return;

    const qint64 remainingMs = kInterReportDelayMs - m_lastFeatureReportTime.elapsed();
    if (remainingMs <= 0)
        return;

    QEventLoop waitLoop;
    QTimer::singleShot(static_cast<int>(remainingMs), &waitLoop, &QEventLoop::quit);
    waitLoop.exec();
}

bool AttackSharkDevice::applyConfiguration(const MouseConfig &config, QString *errorMessage)
{
    if (!config.isValid()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("Invalid mouse configuration parameters.");
        return false;
    }

    uint8_t dpiReport[56];
    buildDpiAndSensorReport(config, dpiReport);
    if (!sendFeatureReportAndWaitForAck(dpiReport, sizeof(dpiReport), errorMessage))
        return false;

    uint8_t colorReport[15];
    buildColorAndPowerReport(config, colorReport);
    if (!sendFeatureReportAndWaitForAck(colorReport, sizeof(colorReport), errorMessage))
        return false;

    uint8_t pollingReport[9];
    buildPollingReport(config.pollingRate, pollingReport);
    if (!sendFeatureReportAndWaitForAck(pollingReport, sizeof(pollingReport), errorMessage))
        return false;

    uint8_t buttonReport[59];
    buildDefaultButtonMappingReport(buttonReport);
    if (!sendFeatureReportAndWaitForAck(buttonReport, sizeof(buttonReport), errorMessage))
        return false;

    return true;
}

} // namespace attackshark
