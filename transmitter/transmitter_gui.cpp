#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>
#include <audioclient.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <iphlpapi.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <uxtheme.h>
#include <wrl/client.h>

#include "udp_audio_packet.hpp"
#include "receiver_discovery_service.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <deque>
#include <fcntl.h>
#include <iomanip>
#include <io.h>
#include <iterator>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifndef __IAudioMeterInformation_INTERFACE_DEFINED__
#define __IAudioMeterInformation_INTERFACE_DEFINED__
MIDL_INTERFACE("C02216F6-8C67-4B5B-9D00-D008E73E0064")
IAudioMeterInformation : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetPeakValue(float* peak) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMeteringChannelCount(
        UINT* channelCount) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChannelsPeakValues(
        UINT32 channelCount, float* peakValues) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryHardwareSupport(
        DWORD* hardwareSupportMask) = 0;
};
#endif

int RunExistingTransmitter(int argc, char* argv[]);

namespace
{
using Microsoft::WRL::ComPtr;

struct FatalErrorContext final
{
    const wchar_t* source;
    const wchar_t* possibleCause;
    const wchar_t* suggestedAction;
};

void UpdateControls(struct AppState& app);
FatalErrorContext ClassifyFatalError(const std::string& message);
void ShowFatalError(struct AppState& app, const std::string& message);

constexpr wchar_t kWindowClass[] = L"AudioTransmitterGuiWindow";
constexpr wchar_t kMeterClass[] = L"AudioTransmitterMeter";
constexpr wchar_t kPreferenceKey[] = L"Software\\AudioLink\\Transmitter";
constexpr UINT kEngineFinishedMessage = WM_APP + 1;
constexpr UINT kDiscoveryUpdateMessage = WM_APP + 2;
constexpr UINT_PTR kRefreshTimer = 1;
constexpr UINT_PTR kDiscoveryRefreshTimer = 2;
constexpr UINT_PTR kScrollWheelSubclassId = 1;
constexpr int kReceiverIpId = 1001;
constexpr int kStartStopId = 1002;
constexpr int kStatusId = 1003;
constexpr int kEndpointId = 1004;
constexpr int kPacketsId = 1005;
constexpr int kBytesId = 1006;
constexpr int kLeftMeterId = 1009;
constexpr int kRightMeterId = 1010;
constexpr int kValidationId = 1011;
constexpr int kInterfaceValueId = 1012;
constexpr int kLocalIpValueId = 1013;
constexpr int kSampleRateValueId = 1014;
constexpr int kChannelsValueId = 1015;
constexpr int kFormatValueId = 1016;
constexpr int kPacketsPerSecondId = 1017;
constexpr int kBitrateId = 1018;
constexpr int kDurationId = 1019;
constexpr int kLeftPeakId = 1020;
constexpr int kLeftRmsId = 1021;
constexpr int kRightPeakId = 1022;
constexpr int kRightRmsId = 1023;
constexpr int kStatusDetailId = 1024;
constexpr int kInterfaceLabelId = 14;
constexpr int kLocalIpLabelId = 15;
constexpr int kSampleRateLabelId = 16;
constexpr int kChannelsLabelId = 17;
constexpr int kFormatLabelId = 18;
constexpr int kPacketsPerSecondLabelId = 19;
constexpr int kBitrateLabelId = 20;
constexpr int kDurationLabelId = 21;
constexpr int kLeftPeakLabelId = 22;
constexpr int kLeftRmsLabelId = 23;
constexpr int kRightPeakLabelId = 24;
constexpr int kRightRmsLabelId = 25;
constexpr int kConnectionHeadingId = 26;
constexpr int kReceiverListId = 1025;
constexpr int kReceiverHintId = 1026;
constexpr int kReceiverHeadingId = 27;

constexpr COLORREF kBackground = RGB(18, 22, 30);
constexpr COLORREF kCardBackground = RGB(25, 31, 42);
constexpr COLORREF kInputBackground = RGB(32, 39, 51);
constexpr COLORREF kText = RGB(232, 238, 247);
constexpr COLORREF kSecondaryText = RGB(145, 158, 177);
constexpr COLORREF kAccent = RGB(75, 186, 255);
constexpr COLORREF kSuccess = RGB(83, 211, 151);
constexpr COLORREF kWarning = RGB(245, 183, 73);
constexpr COLORREF kError = RGB(255, 104, 112);
constexpr COLORREF kIdle = RGB(91, 103, 120);
constexpr GUID kAudioMeterInformationIid{
    0xC02216F6, 0x8C67, 0x4B5B,
    {0x9D, 0x00, 0xD0, 0x08, 0xE7, 0x3E, 0x00, 0x64}};
constexpr int kDocumentHeight = 958;
constexpr int kScrollLineHeight = 48;

enum class RunStatus
{
    idle,
    starting,
    streaming,
    stopping,
    stopped,
    error
};

struct MeterState final
{
    float peak = 0.0F;
    float rms = 0.0F;
    std::deque<std::pair<std::chrono::steady_clock::time_point, float>> samples;
};

class EndpointMeter final
{
public:
    void Initialize()
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        CheckHr(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                 CLSCTX_ALL, IID_PPV_ARGS(&enumerator)),
                "Could not enumerate audio devices");

        CheckHr(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &m_device),
                "Could not get the default audio output");

        ComPtr<IPropertyStore> properties;
        CheckHr(m_device->OpenPropertyStore(STGM_READ, &properties),
                "Could not read audio endpoint properties");

        PROPVARIANT friendlyName;
        PropVariantInit(&friendlyName);
        const HRESULT propertyResult =
            properties->GetValue(PKEY_Device_FriendlyName, &friendlyName);
        if (FAILED(propertyResult))
        {
            PropVariantClear(&friendlyName);
            CheckHr(propertyResult, "Could not read the audio endpoint name");
        }
        if (friendlyName.vt != VT_LPWSTR || friendlyName.pwszVal == nullptr)
        {
            PropVariantClear(&friendlyName);
            throw std::runtime_error("The default audio endpoint has no friendly name");
        }
        m_name = friendlyName.pwszVal;
        CheckHr(PropVariantClear(&friendlyName),
                "Could not release audio endpoint properties");

        CheckHr(m_device->Activate(kAudioMeterInformationIid, CLSCTX_ALL,
                                  nullptr,
                                  reinterpret_cast<void**>(m_meter.GetAddressOf())),
                "Could not activate audio level metering");
        CheckHr(m_meter->GetMeteringChannelCount(&m_channelCount),
                "Could not query audio meter channels");
    }

    const std::wstring& Name() const noexcept { return m_name; }

    void Reset() noexcept
    {
        m_meter.Reset();
        m_device.Reset();
        m_name.clear();
        m_channelCount = 0;
    }

    bool ReadPeaks(float& left, float& right) const noexcept
    {
        if (m_meter.Get() == nullptr)
        {
            return false;
        }

        const UINT channelCount = std::min<UINT>(m_channelCount, 2);
        if (channelCount > 0)
        {
            std::array<float, 2> peaks{};
            if (SUCCEEDED(m_meter->GetChannelsPeakValues(channelCount,
                                                         peaks.data())))
            {
                left = std::clamp(peaks[0], 0.0F, 1.0F);
                right = channelCount > 1 ? std::clamp(peaks[1], 0.0F, 1.0F)
                                         : left;
                return true;
            }
        }

        float peak = 0.0F;
        if (SUCCEEDED(m_meter->GetPeakValue(&peak)))
        {
            left = std::clamp(peak, 0.0F, 1.0F);
            right = left;
            return true;
        }
        return false;
    }

private:
    static void CheckHr(const HRESULT result, const char* const operation)
    {
        if (FAILED(result))
        {
            std::ostringstream message;
            message << operation << " (HRESULT 0x" << std::hex
                    << static_cast<unsigned long>(result) << ')';
            throw std::runtime_error(message.str());
        }
    }

    ComPtr<IMMDevice> m_device;
    ComPtr<IAudioMeterInformation> m_meter;
    std::wstring m_name;
    UINT m_channelCount = 0;
};

struct AppState final
{
    HWND window = nullptr;
    HWND receiverIp = nullptr;
    HWND startStop = nullptr;
    HWND status = nullptr;
    HWND statusDetail = nullptr;
    HWND validation = nullptr;
    HWND interfaceName = nullptr;
    HWND localIp = nullptr;
    HWND receiverList = nullptr;
    HWND receiverHint = nullptr;
    HWND endpoint = nullptr;
    HWND packets = nullptr;
    HWND bytes = nullptr;
    HWND packetsPerSecond = nullptr;
    HWND bitrate = nullptr;
    HWND duration = nullptr;
    HWND sampleRate = nullptr;
    HWND channels = nullptr;
    HWND format = nullptr;
    HWND leftPeak = nullptr;
    HWND leftRms = nullptr;
    HWND rightPeak = nullptr;
    HWND rightRms = nullptr;
    HWND leftMeterWindow = nullptr;
    HWND rightMeterWindow = nullptr;
    HFONT bodyFont = nullptr;
    HFONT headingFont = nullptr;
    HFONT valueFont = nullptr;
    HBRUSH backgroundBrush = nullptr;
    HBRUSH inputBrush = nullptr;
    EndpointMeter endpointMeter;
    audio::discovery::DiscoveryService discovery;
    std::vector<audio::discovery::DiscoveredReceiver> receiverRows;
    std::wstring discoveryStartupError;
    MeterState leftMeter;
    MeterState rightMeter;
    std::thread engineThread;
    std::thread outputThread;
    std::atomic<bool> engineRunning{false};
    std::atomic<bool> engineStarted{false};
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> stopSignaled{false};
    std::atomic<std::uint64_t> packetCount{0};
    std::mutex outputMutex;
    std::wstring endpointName;
    std::wstring endpointError;
    std::wstring lastSavedReceiver;
    std::string engineError;
    int savedStdout = -1;
    int savedStderr = -1;
    int pipeRead = -1;
    int engineResult = 0;
    RunStatus runStatus = RunStatus::idle;
    RunStatus lastPaintedStatus = RunStatus::idle;
    COLORREF validationColor = kSecondaryText;
    std::chrono::steady_clock::time_point sessionStart{};
    std::chrono::steady_clock::time_point rateWindowStart{};
    std::uint64_t rateWindowPackets = 0;
    double packetsPerSecondValue = 0.0;
    double sessionElapsedSeconds = 0.0;
    bool closeAfterStop = false;
    bool meterAvailable = false;
    bool sessionTimingStarted = false;
    bool preferenceSaveFailed = false;
    bool statusPainted = false;
    bool buttonPainted = false;
    bool lastButtonRunning = false;
    bool lastButtonEnabled = true;
    bool updatingReceiverList = false;
    bool selectingReceiver = false;
    bool verticalScrollbarVisible = true;
    int scrollPosition = 0;
    int maxScrollPosition = 0;
    int wheelDeltaRemainder = 0;
    std::uint64_t selectedReceiverId = 0;
};

AppState* g_app = nullptr;

std::wstring Utf8ToWide(const std::string& value)
{
    if (value.empty())
    {
        return {};
    }
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                          value.data(),
                                          static_cast<int>(value.size()),
                                          nullptr, 0);
    if (count <= 0)
    {
        return L"Transmitter error";
    }
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                        static_cast<int>(value.size()), result.data(), count);
    return result;
}

FatalErrorContext ClassifyFatalError(const std::string& message)
{
    std::string lowered = message;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](const unsigned char character) {
                       return static_cast<char>(std::tolower(character));
                   });
    const auto contains = [&lowered](const char* const text) {
        return lowered.find(text) != std::string::npos;
    };

    if (contains("receiver ipv4") || contains("receiver address"))
    {
        return {
            L"Network Configuration",
            L"The receiver address may be invalid or unreachable.",
            L"Check the receiver IPv4 address and verify network connectivity."};
    }
    if (contains("wasapi") || contains("capture") ||
        contains("callback") || contains("qpc"))
    {
        return {
            L"WASAPI Capture",
            L"The audio device or driver may have failed or returned an unsupported capture buffer.",
            L"Check the audio device format and availability. Restart streaming and review the capture log."};
    }
    if (contains("sendto") || contains("socket") || contains("winsock") ||
        contains("udp"))
    {
        return {
            L"UDP Transport",
            L"The network socket or route to the receiver may be unavailable.",
            L"Verify network connectivity, the receiver IPv4 address, and UDP port 50000."};
    }
    if (contains("packet") || contains("protocol") ||
        contains("sample position") || contains("timestamp"))
    {
        return {
            L"Audio Protocol",
            L"The captured data could not be represented as a valid audio packet.",
            L"Restart streaming and review the capture log for packet or timing errors."};
    }
    if (contains("audio") || contains("endpoint") || contains("render") ||
        contains("meter") || contains("device"))
    {
        return {
            L"Audio Device",
            L"The Windows audio device may be unavailable or configured with an unsupported format.",
            L"Check the audio device and its permissions, then restart streaming."};
    }
    if (contains("pipe") || contains("thread") || contains("console") ||
        contains("window"))
    {
        return {
            L"UI / Runtime",
            L"The transmitter could not initialize or communicate with its background worker.",
            L"Restart streaming. If the problem persists, restart the application and review the capture log."};
    }
    return {
        L"Transmitter Runtime",
        L"The transmitter encountered an unexpected runtime failure.",
        L"Restart streaming. Check the audio device and receiver address, then review the capture log."};
}

void ShowFatalError(AppState& app, const std::string& message)
{
    const FatalErrorContext context = ClassifyFatalError(message);
    const std::wstring wideMessage = Utf8ToWide(message);
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t timestamp[64]{};
    swprintf_s(timestamp, std::size(timestamp),
               L"%04u-%02u-%02u %02u:%02u:%02u",
               now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
               now.wSecond);

    const std::wstring details =
        L"Error:\r\n" + wideMessage +
        L"\r\n\r\nSource:\r\n" + context.source +
        L"\r\n\r\nPossible Cause:\r\n" + context.possibleCause +
        L"\r\n\r\nSuggested Action:\r\n" + context.suggestedAction +
        L"\r\n\r\nTime: " + timestamp +
        L"\r\n\r\nStreaming has been stopped safely.";
    const std::wstring diagnostic =
        L"Audio Transmitter Error [" + std::wstring(context.source) +
        L"]: " + wideMessage + L"\r\n";
    OutputDebugStringW(diagnostic.c_str());

    {
        std::lock_guard<std::mutex> lock(app.outputMutex);
        app.engineError = message;
    }
    app.runStatus = RunStatus::error;
    UpdateControls(app);
    MessageBoxW(app.window, details.c_str(), L"Audio Transmitter Error",
                MB_OK | MB_ICONERROR);
}

std::wstring GroupedNumber(const std::uint64_t number)
{
    const std::string digits = std::to_string(number);
    std::wstring result;
    result.reserve(digits.size() + digits.size() / 3);
    for (std::size_t index = 0; index < digits.size(); ++index)
    {
        if (index != 0 && (digits.size() - index) % 3 == 0)
        {
            result.push_back(L',');
        }
        result.push_back(static_cast<wchar_t>(digits[index]));
    }
    return result;
}

bool IsValidIPv4(const wchar_t* const address)
{
    IN_ADDR parsed{};
    return address != nullptr && InetPtonW(AF_INET, address, &parsed) == 1;
}

std::wstring ReadText(const HWND control)
{
    const int length = GetWindowTextLengthW(control);
    if (length <= 0)
    {
        return {};
    }
    std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
    const int copied = GetWindowTextW(
        control, text.data(), static_cast<int>(text.size()));
    text.resize(static_cast<std::size_t>(std::max(0, copied)));
    return text;
}

void SetTextIfChanged(const HWND control, const std::wstring& text)
{
    if (ReadText(control) != text)
    {
        SetWindowTextW(control, text.c_str());
    }
}

std::wstring LoadRememberedReceiver()
{
    std::array<wchar_t, 64> savedAddress{};
    DWORD size = static_cast<DWORD>(sizeof(savedAddress));
    const LSTATUS result = RegGetValueW(
        HKEY_CURRENT_USER, kPreferenceKey, L"ReceiverIPv4", RRF_RT_REG_SZ,
        nullptr, savedAddress.data(), &size);
    return result == ERROR_SUCCESS && IsValidIPv4(savedAddress.data())
               ? savedAddress.data()
               : std::wstring{};
}

LSTATUS SaveRememberedReceiver(const std::wstring& address)
{
    HKEY key = nullptr;
    const LSTATUS openResult = RegCreateKeyExW(
        HKEY_CURRENT_USER, kPreferenceKey, 0, nullptr, 0, KEY_SET_VALUE,
        nullptr, &key, nullptr);
    if (openResult != ERROR_SUCCESS)
    {
        return openResult;
    }

    const DWORD size = static_cast<DWORD>(
        (address.size() + 1) * sizeof(wchar_t));
    const LSTATUS writeResult = RegSetValueExW(
        key, L"ReceiverIPv4", 0, REG_SZ,
        reinterpret_cast<const BYTE*>(address.c_str()), size);
    const LSTATUS closeResult = RegCloseKey(key);
    return writeResult == ERROR_SUCCESS ? closeResult : writeResult;
}

bool FindLocalInterface(const wchar_t* const receiverAddress,
                        std::wstring& name, std::wstring& localAddress)
{
    const bool hasReceiver = IsValidIPv4(receiverAddress);
    DWORD routeIndex = 0;
    if (hasReceiver)
    {
        IN_ADDR destination{};
        if (InetPtonW(AF_INET, receiverAddress, &destination) != 1 ||
            GetBestInterface(destination.S_un.S_addr, &routeIndex) != NO_ERROR)
        {
            return false;
        }
    }

    ULONG bufferSize = 15000;
    std::vector<std::uint8_t> buffer(bufferSize);
    ULONG result = GetAdaptersAddresses(
        AF_INET,
        GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
            GAA_FLAG_SKIP_DNS_SERVER,
        nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()),
        &bufferSize);
    if (result == ERROR_BUFFER_OVERFLOW)
    {
        buffer.resize(bufferSize);
        result = GetAdaptersAddresses(
            AF_INET,
            GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                GAA_FLAG_SKIP_DNS_SERVER,
            nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()),
            &bufferSize);
    }
    if (result != NO_ERROR)
    {
        return false;
    }

    for (auto* adapter =
             reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
         adapter != nullptr; adapter = adapter->Next)
    {
        if (adapter->OperStatus != IfOperStatusUp ||
            (hasReceiver && adapter->IfIndex != routeIndex) ||
            (!hasReceiver && adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK))
        {
            continue;
        }
        for (auto* unicast = adapter->FirstUnicastAddress;
             unicast != nullptr; unicast = unicast->Next)
        {
            if (unicast->Address.lpSockaddr == nullptr ||
                unicast->Address.lpSockaddr->sa_family != AF_INET)
            {
                continue;
            }
            const auto* address = reinterpret_cast<const sockaddr_in*>(
                unicast->Address.lpSockaddr);
            std::array<wchar_t, INET_ADDRSTRLEN> addressText{};
            if (InetNtopW(AF_INET, &address->sin_addr, addressText.data(),
                          static_cast<DWORD>(addressText.size())) == nullptr)
            {
                continue;
            }
            name = adapter->FriendlyName != nullptr
                       ? adapter->FriendlyName
                       : (adapter->Description != nullptr
                              ? adapter->Description
                              : L"Active interface");
            localAddress = addressText.data();
            return true;
        }
    }
    return false;
}

void UpdateConnectionFields(AppState& app, const bool persistValidAddress)
{
    const std::wstring address = ReadText(app.receiverIp);
    const bool validAddress = IsValidIPv4(address.c_str());
    std::wstring validationText;
    app.validationColor = kSecondaryText;
    std::wstring interfaceName = L"—";
    std::wstring localAddress = L"—";
    const bool interfaceAvailable = FindLocalInterface(
        validAddress ? address.c_str() : nullptr, interfaceName, localAddress);
    if (!interfaceAvailable)
    {
        interfaceName = L"Unavailable";
        localAddress = L"—";
    }

    if (validAddress)
    {
        if (interfaceAvailable)
        {
            validationText = L"Valid IPv4 address";
            app.validationColor = kSuccess;
        }
        else
        {
            validationText = L"Valid IPv4 · route unavailable";
            app.validationColor = kWarning;
        }

        if (persistValidAddress && address != app.lastSavedReceiver)
        {
            const LSTATUS saveResult = SaveRememberedReceiver(address);
            app.preferenceSaveFailed = saveResult != ERROR_SUCCESS;
            if (!app.preferenceSaveFailed)
            {
                app.lastSavedReceiver = address;
            }
        }
        else if (address == app.lastSavedReceiver)
        {
            app.preferenceSaveFailed = false;
        }
        if (app.preferenceSaveFailed)
        {
            validationText = L"Valid IPv4 · could not save preference";
            app.validationColor = kWarning;
        }
    }
    else if (address.empty())
    {
        validationText = L"Enter a receiver IPv4 address";
    }
    else
    {
        validationText = L"Invalid IPv4 address";
        app.validationColor = kError;
    }

    SetTextIfChanged(app.validation, validationText);
    SetTextIfChanged(app.interfaceName, interfaceName);
    SetTextIfChanged(app.localIp, localAddress);
    InvalidateRect(app.validation, nullptr, FALSE);
}

std::wstring FormatBytes(const std::uint64_t bytes)
{
    constexpr std::array<const wchar_t*, 4> kUnits{
        L"B", L"KB", L"MB", L"GB"};
    double value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < kUnits.size())
    {
        value /= 1024.0;
        ++unit;
    }
    std::wostringstream text;
    text << std::fixed << std::setprecision(unit == 0 ? 0 : 1)
         << value << L' ' << kUnits[unit];
    return text.str();
}

std::wstring FormatBitrate(const double bitsPerSecond)
{
    std::wostringstream text;
    text << std::fixed << std::setprecision(2);
    if (bitsPerSecond >= 1000000.0)
    {
        text << bitsPerSecond / 1000000.0 << L" Mbps";
    }
    else if (bitsPerSecond >= 1000.0)
    {
        text << bitsPerSecond / 1000.0 << L" Kbps";
    }
    else
    {
        text << bitsPerSecond << L" bps";
    }
    return text.str();
}

std::wstring FormatDuration(const double seconds)
{
    const auto totalSeconds = static_cast<std::uint64_t>(
        std::max(0.0, std::floor(seconds)));
    const std::uint64_t hours = totalSeconds / 3600;
    const std::uint64_t minutes = (totalSeconds / 60) % 60;
    const std::uint64_t remainder = totalSeconds % 60;
    std::wostringstream text;
    text << std::setfill(L'0') << std::setw(2) << hours << L':'
         << std::setw(2) << minutes << L':' << std::setw(2) << remainder;
    return text.str();
}

std::wstring FormatLastSeen(
    const std::chrono::steady_clock::time_point lastSeen,
    const std::chrono::steady_clock::time_point now)
{
    const double seconds = std::max(
        0.0, std::chrono::duration<double>(now - lastSeen).count());
    std::wostringstream text;
    text << std::fixed << std::setprecision(1) << seconds << L" s";
    return text.str();
}

void UpdateReceiverList(AppState& app)
{
    app.receiverRows = app.discovery.GetReceivers();
    std::sort(app.receiverRows.begin(), app.receiverRows.end(),
              [](const auto& left, const auto& right) {
                  const int nameOrder = CompareStringOrdinal(
                      left.deviceName.data(),
                      static_cast<int>(left.deviceName.size()),
                      right.deviceName.data(),
                      static_cast<int>(right.deviceName.size()), TRUE);
                  return nameOrder == CSTR_LESS_THAN ||
                         (nameOrder == CSTR_EQUAL &&
                          left.instanceId < right.instanceId);
              });

    app.updatingReceiverList = true;
    SendMessageW(app.receiverList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(app.receiverList);
    const auto now = std::chrono::steady_clock::now();
    bool selectedReceiverFound = false;
    for (std::size_t index = 0; index < app.receiverRows.size(); ++index)
    {
        const auto& receiver = app.receiverRows[index];
        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = static_cast<int>(index);
        item.pszText = const_cast<wchar_t*>(receiver.deviceName.c_str());
        item.lParam = static_cast<LPARAM>(index);
        const int row = ListView_InsertItem(app.receiverList, &item);
        if (row < 0)
        {
            continue;
        }

        const std::wstring protocol =
            L"v" + std::to_wstring(receiver.audioProtocolVersion);
        const std::wstring lastSeen = FormatLastSeen(receiver.lastSeen, now);
        ListView_SetItemText(
            app.receiverList, row, 1,
            const_cast<wchar_t*>(receiver.ipv4Address.c_str()));
        ListView_SetItemText(app.receiverList, row, 2,
                             const_cast<wchar_t*>(protocol.c_str()));
        ListView_SetItemText(app.receiverList, row, 3,
                             const_cast<wchar_t*>(lastSeen.c_str()));
        if (receiver.instanceId == app.selectedReceiverId)
        {
            ListView_SetItemState(app.receiverList, row, LVIS_SELECTED,
                                  LVIS_SELECTED);
            selectedReceiverFound = true;
        }
    }
    if (!selectedReceiverFound)
    {
        app.selectedReceiverId = 0;
    }
    else if (!app.engineRunning.load(std::memory_order_acquire))
    {
        const auto selected = std::find_if(
            app.receiverRows.begin(), app.receiverRows.end(),
            [&app](const auto& receiver) {
                return receiver.instanceId == app.selectedReceiverId;
            });
        if (selected != app.receiverRows.end() &&
            ReadText(app.receiverIp) != selected->ipv4Address)
        {
            app.selectingReceiver = true;
            SetWindowTextW(app.receiverIp, selected->ipv4Address.c_str());
            app.selectingReceiver = false;
        }
    }
    SendMessageW(app.receiverList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(app.receiverList, nullptr, TRUE);
    app.updatingReceiverList = false;

    std::wstring hint;
    if (!app.discoveryStartupError.empty())
    {
        hint = L"Discovery unavailable · " + app.discoveryStartupError;
    }
    else
    {
        const std::string discoveryError = app.discovery.GetError();
        if (!discoveryError.empty())
        {
            hint = L"Discovery issue · " + Utf8ToWide(discoveryError);
        }
        else if (app.receiverRows.empty())
        {
            hint = L"Searching for receivers on your local network…";
        }
        else
        {
            hint = L"Select a receiver to fill the IPv4 field.";
        }
    }
    SetTextIfChanged(app.receiverHint, hint);
}

void SetControlFont(const HWND control, const HFONT font)
{
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
}

HWND CreateLabel(const HWND parent, const int id, const wchar_t* text,
                 const DWORD style = SS_LEFT)
{
    return CreateWindowExW(0, L"STATIC", text,
                           WS_CHILD | WS_VISIBLE | style,
                           0, 0, 0, 0, parent,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                           GetModuleHandleW(nullptr), nullptr);
}

void UpdateScrollBar(AppState& app, int& width, int& height)
{
    const bool needsScrollbar = kDocumentHeight > height;
    if (app.verticalScrollbarVisible != needsScrollbar)
    {
        app.verticalScrollbarVisible = needsScrollbar;
        ShowScrollBar(app.window, SB_VERT, needsScrollbar ? TRUE : FALSE);
        RECT client{};
        GetClientRect(app.window, &client);
        width = client.right;
        height = client.bottom;
    }

    app.maxScrollPosition = std::max(0, kDocumentHeight - height);
    app.scrollPosition =
        std::clamp(app.scrollPosition, 0, app.maxScrollPosition);

    SCROLLINFO scrollInfo{};
    scrollInfo.cbSize = sizeof(scrollInfo);
    scrollInfo.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    scrollInfo.nMin = 0;
    scrollInfo.nMax = kDocumentHeight - 1;
    scrollInfo.nPage = static_cast<UINT>(height);
    scrollInfo.nPos = app.scrollPosition;
    SetScrollInfo(app.window, SB_VERT, &scrollInfo, TRUE);
}

void LayoutControls(AppState& app, int width, int height)
{
    UpdateScrollBar(app, width, height);
    const int margin = 24;
    const int contentWidth = std::max(200, width - margin * 2);
    const int x = margin;
    const int right = x + contentWidth;
    const int scrollOffset = app.scrollPosition;
    const auto move = [scrollOffset](const HWND control, const int controlX,
                                     const int controlY, const int controlWidth,
                                     const int controlHeight) {
        MoveWindow(control, controlX, controlY - scrollOffset, controlWidth,
                   controlHeight, TRUE);
    };

    move(GetDlgItem(app.window, 1), x, 20, 180, 20);
    move(GetDlgItem(app.window, 2), x, 42, 430, 30);
    move(GetDlgItem(app.window, 3), x, 75, 520, 20);
    move(app.statusDetail, x, 96, std::max(150, contentWidth - 250), 18);
    move(app.status, right - 174, 22, 150, 30);
    move(app.startStop, right - 200, 62, 200, 42);

    move(GetDlgItem(app.window, kConnectionHeadingId), x + 20, 136, 250, 20);
    move(GetDlgItem(app.window, 4), x + 20, 163, 340, 20);
    move(app.receiverIp, x + 20, 184, 340, 34);
    move(app.validation, x + 20, 223, 350, 20);
    move(GetDlgItem(app.window, kInterfaceLabelId), x + 400, 163, 210, 20);
    move(app.interfaceName, x + 400, 188, 250, 28);
    move(GetDlgItem(app.window, kLocalIpLabelId), x + 675, 163, 150, 20);
    move(app.localIp, x + 675, 188, 220, 28);
    move(GetDlgItem(app.window, 6), x + 400, 226, 300, 20);

    move(GetDlgItem(app.window, kReceiverHeadingId), x + 20, 306, 300, 20);
    move(app.receiverHint, x + 330, 306,
         std::max(120, contentWidth - 350), 20);
    move(app.receiverList, x + 20, 332, contentWidth - 40, 100);
    const int listWidth = contentWidth - 40;
    ListView_SetColumnWidth(app.receiverList, 0, listWidth * 32 / 100);
    ListView_SetColumnWidth(app.receiverList, 1, listWidth * 25 / 100);
    ListView_SetColumnWidth(app.receiverList, 2, listWidth * 16 / 100);
    ListView_SetColumnWidth(
        app.receiverList, 3,
        listWidth - ListView_GetColumnWidth(app.receiverList, 0) -
            ListView_GetColumnWidth(app.receiverList, 1) -
            ListView_GetColumnWidth(app.receiverList, 2));

    move(GetDlgItem(app.window, 10), x + 20, 466, 250, 20);
    move(GetDlgItem(app.window, 5), x + 20, 492, 260, 18);
    move(app.endpoint, x + 20, 510, contentWidth - 40, 24);
    const int audioColumnWidth = (contentWidth - 40) / 3;
    for (int column = 0; column < 3; ++column)
    {
        const int columnX = x + 20 + column * audioColumnWidth;
        const int labelId = column == 0 ? kSampleRateLabelId
                            : column == 1 ? kChannelsLabelId
                                          : kFormatLabelId;
        const int valueId = column == 0 ? kSampleRateValueId
                            : column == 1 ? kChannelsValueId
                                          : kFormatValueId;
        move(GetDlgItem(app.window, labelId), columnX, 540,
             audioColumnWidth - 12, 18);
        move(GetDlgItem(app.window, valueId), columnX, 558,
             audioColumnWidth - 12, 25);
    }

    move(GetDlgItem(app.window, 7), x + 20, 616, 300, 20);
    const int statColumnWidth = contentWidth / 5;
    const std::array<int, 5> statLabelIds{
        8, 9, kPacketsPerSecondLabelId, kBitrateLabelId, kDurationLabelId};
    const std::array<HWND, 5> statValues{
        app.packets, app.bytes, app.packetsPerSecond, app.bitrate, app.duration};
    for (std::size_t column = 0; column < statLabelIds.size(); ++column)
    {
        const int columnX = x + 20 + static_cast<int>(column) * statColumnWidth;
        move(GetDlgItem(app.window, statLabelIds[column]), columnX, 647,
             statColumnWidth - 12, 18);
        move(statValues[column], columnX, 672, statColumnWidth - 12, 30);
    }
    move(GetDlgItem(app.window, 30), x + 20, 763, 250, 20);
    const int meterLabelX = x + 20;
    const int meterBarX = x + 60;
    const int meterBarWidth = std::max(100, contentWidth * 48 / 100);
    const int peakLabelX = meterBarX + meterBarWidth + 20;
    const int rmsLabelX = peakLabelX + 125;
    const int peakFieldWidth = std::max(70, (right - peakLabelX - 160) / 2);
    move(GetDlgItem(app.window, 11), meterLabelX, 797, 30, 22);
    move(app.leftMeterWindow, meterBarX, 799, meterBarWidth, 16);
    move(GetDlgItem(app.window, kLeftPeakLabelId), peakLabelX, 795, 50, 16);
    move(app.leftPeak, peakLabelX, 811, peakFieldWidth, 22);
    move(GetDlgItem(app.window, kLeftRmsLabelId), rmsLabelX, 795, 70, 16);
    move(app.leftRms, rmsLabelX, 811, peakFieldWidth, 22);
    move(GetDlgItem(app.window, 12), meterLabelX, 849, 30, 22);
    move(app.rightMeterWindow, meterBarX, 851, meterBarWidth, 16);
    move(GetDlgItem(app.window, kRightPeakLabelId), peakLabelX, 847, 50, 16);
    move(app.rightPeak, peakLabelX, 863, peakFieldWidth, 22);
    move(GetDlgItem(app.window, kRightRmsLabelId), rmsLabelX, 847, 70, 16);
    move(app.rightRms, rmsLabelX, 863, peakFieldWidth, 22);
    move(GetDlgItem(app.window, 13), x + 20, 904, contentWidth - 40, 18);

    InvalidateRect(app.window, nullptr, TRUE);
}

void SetMeterValue(const HWND window, MeterState& meter, const float value,
                   const std::chrono::steady_clock::time_point sampledAt)
{
    const float clamped = std::clamp(value, 0.0F, 1.0F);
    meter.peak = clamped;
    meter.samples.emplace_back(sampledAt, clamped);
    while (!meter.samples.empty() &&
           sampledAt - meter.samples.front().first >
               std::chrono::seconds(1))
    {
        meter.samples.pop_front();
    }
    double sumSquares = 0.0;
    for (const auto& sample : meter.samples)
    {
        sumSquares += static_cast<double>(sample.second) * sample.second;
    }
    meter.rms = meter.samples.empty()
                    ? 0.0F
                    : static_cast<float>(
                          std::sqrt(sumSquares / meter.samples.size()));
    InvalidateRect(window, nullptr, FALSE);
}

void ParseEngineLine(AppState& app, const std::string& line)
{
    constexpr char kCapturePrefix[] = "Capturing device=\"";
    if (line.rfind(kCapturePrefix, 0) == 0)
    {
        const std::size_t nameStart = sizeof(kCapturePrefix) - 1;
        const std::size_t nameEnd = line.find('"', nameStart);
        if (nameEnd != std::string::npos)
        {
            std::lock_guard<std::mutex> lock(app.outputMutex);
            app.endpointName = Utf8ToWide(line.substr(nameStart,
                                                     nameEnd - nameStart));
            app.engineStarted.store(true, std::memory_order_release);
        }
    }

    constexpr char kPacketsPrefix[] = "TX packets=";
    if (line.rfind(kPacketsPrefix, 0) == 0)
    {
        const char* value = line.c_str() + sizeof(kPacketsPrefix) - 1;
        char* end = nullptr;
        const unsigned long long count = std::strtoull(value, &end, 10);
        if (end != value)
        {
            app.packetCount.store(static_cast<std::uint64_t>(count),
                                  std::memory_order_relaxed);
        }
    }

    constexpr char kFinalPacketsPrefix[] = "Transmitted packets: ";
    if (line.rfind(kFinalPacketsPrefix, 0) == 0)
    {
        const char* value = line.c_str() + sizeof(kFinalPacketsPrefix) - 1;
        char* end = nullptr;
        const unsigned long long count = std::strtoull(value, &end, 10);
        if (end != value)
        {
            app.packetCount.store(static_cast<std::uint64_t>(count),
                                  std::memory_order_relaxed);
        }
    }

    constexpr char kErrorPrefix[] = "Error: ";
    if (line.rfind(kErrorPrefix, 0) == 0)
    {
        std::lock_guard<std::mutex> lock(app.outputMutex);
        app.engineError = line.substr(sizeof(kErrorPrefix) - 1);
    }
}

void ReadEngineOutput(AppState& app, const int pipeRead)
{
    std::array<char, 2048> buffer{};
    std::string pending;
    for (;;)
    {
        const int count = _read(pipeRead, buffer.data(),
                                static_cast<unsigned int>(buffer.size()));
        if (count <= 0)
        {
            break;
        }
        for (int index = 0; index < count; ++index)
        {
            const char character = buffer[static_cast<std::size_t>(index)];
            if (character == '\n')
            {
                if (!pending.empty() && pending.back() == '\r')
                {
                    pending.pop_back();
                }
                ParseEngineLine(app, pending);
                pending.clear();
            }
            else
            {
                pending.push_back(character);
            }
        }
    }
    if (!pending.empty())
    {
        ParseEngineLine(app, pending);
    }
    _close(pipeRead);
}

void RestoreStdout(AppState& app)
{
    std::fflush(stdout);
    std::fflush(stderr);
    const int nullHandle = _open("NUL", _O_WRONLY);
    if (nullHandle >= 0)
    {
        _dup2(nullHandle, _fileno(stdout));
        _dup2(nullHandle, _fileno(stderr));
        _close(nullHandle);
    }
    else
    {
        if (app.savedStdout >= 0)
        {
            _dup2(app.savedStdout, _fileno(stdout));
        }
        if (app.savedStderr >= 0)
        {
            _dup2(app.savedStderr, _fileno(stderr));
        }
    }
    if (app.savedStdout >= 0)
    {
        _close(app.savedStdout);
        app.savedStdout = -1;
    }
    if (app.savedStderr >= 0)
    {
        _close(app.savedStderr);
        app.savedStderr = -1;
    }
}

bool ConfigureEngineOutput(AppState& app, std::string& error)
{
    int pipeHandles[2]{-1, -1};
    if (_pipe(pipeHandles, 4096, _O_BINARY) != 0)
    {
        error = "Could not create the transmitter output pipe.";
        return false;
    }

    app.savedStdout = _dup(_fileno(stdout));
    app.savedStderr = _dup(_fileno(stderr));
    if (app.savedStdout < 0 || app.savedStderr < 0 ||
        _dup2(pipeHandles[1], _fileno(stdout)) != 0 ||
        _dup2(pipeHandles[1], _fileno(stderr)) != 0)
    {
        if (app.savedStdout >= 0)
        {
            _dup2(app.savedStdout, _fileno(stdout));
            _close(app.savedStdout);
            app.savedStdout = -1;
        }
        if (app.savedStderr >= 0)
        {
            _dup2(app.savedStderr, _fileno(stderr));
            _close(app.savedStderr);
            app.savedStderr = -1;
        }
        _close(pipeHandles[0]);
        _close(pipeHandles[1]);
        error = "Could not redirect transmitter output to the window.";
        return false;
    }

    _close(pipeHandles[1]);
    app.pipeRead = pipeHandles[0];
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    return true;
}

void RequestStop(AppState& app)
{
    app.stopRequested.store(true, std::memory_order_release);
    app.runStatus = RunStatus::stopping;
    if (app.engineStarted.load(std::memory_order_acquire) &&
        !app.stopSignaled.exchange(true, std::memory_order_acq_rel))
    {
        if (!GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, 0))
        {
            std::lock_guard<std::mutex> lock(app.outputMutex);
            app.engineError = "Could not send the transmitter stop signal.";
            app.runStatus = RunStatus::error;
        }
    }
}

void StartEngine(AppState& app)
{
    if (app.engineThread.joinable())
    {
        app.engineThread.join();
    }
    if (app.outputThread.joinable())
    {
        app.outputThread.join();
    }

    std::array<wchar_t, 64> addressBuffer{};
    const int addressLength = GetWindowTextW(
        app.receiverIp, addressBuffer.data(),
        static_cast<int>(addressBuffer.size()));
    if (addressLength <= 0 || !IsValidIPv4(addressBuffer.data()))
    {
        UpdateConnectionFields(app, false);
        SetFocus(app.receiverIp);
        return;
    }
    UpdateConnectionFields(app, true);

    std::string outputError;
    if (!ConfigureEngineOutput(app, outputError))
    {
        ShowFatalError(app, outputError);
        app.runStatus = RunStatus::idle;
        return;
    }

    {
        std::lock_guard<std::mutex> lock(app.outputMutex);
        app.engineError.clear();
        app.endpointName.clear();
    }
    app.packetCount.store(0, std::memory_order_relaxed);
    app.engineStarted.store(false, std::memory_order_release);
    app.stopRequested.store(false, std::memory_order_release);
    app.stopSignaled.store(false, std::memory_order_release);
    app.engineRunning.store(true, std::memory_order_release);
    app.sessionTimingStarted = false;
    app.sessionElapsedSeconds = 0.0;
    app.packetsPerSecondValue = 0.0;
    app.rateWindowPackets = 0;
    app.rateWindowStart = {};
    app.engineResult = 0;
    app.runStatus = RunStatus::starting;

    try
    {
        app.outputThread = std::thread(ReadEngineOutput, std::ref(app),
                                       app.pipeRead);
        std::string address;
        address.reserve(static_cast<std::size_t>(addressLength));
        for (int index = 0; index < addressLength; ++index)
        {
            address.push_back(static_cast<char>(addressBuffer[index]));
        }
        app.engineThread = std::thread([&app, address]() {
            char programName[] = "wasapi_loopback_measure";
            std::string mutableAddress = address;
            char* arguments[] = {programName, mutableAddress.data()};
            try
            {
                app.engineResult = RunExistingTransmitter(2, arguments);
            }
            catch (const std::exception& exception)
            {
                std::fprintf(stderr, "Error: %s\n", exception.what());
                app.engineResult = 1;
            }
            catch (...)
            {
                std::fprintf(
                    stderr,
                    "Error: Unexpected non-standard transmitter failure.\n");
                app.engineResult = 1;
            }
            RestoreStdout(app);
            app.engineRunning.store(false, std::memory_order_release);
            PostMessageW(app.window, kEngineFinishedMessage, 0, 0);
        });
    }
    catch (const std::exception& exception)
    {
        RestoreStdout(app);
        if (app.outputThread.joinable())
        {
            app.outputThread.join();
        }
        app.engineRunning.store(false, std::memory_order_release);
        app.engineStarted.store(false, std::memory_order_release);
        ShowFatalError(app, exception.what());
        app.runStatus = RunStatus::idle;
    }
}

void FinishEngine(AppState& app)
{
    if (app.engineThread.joinable())
    {
        app.engineThread.join();
    }
    if (app.outputThread.joinable())
    {
        app.outputThread.join();
    }
    if (app.sessionTimingStarted)
    {
        app.sessionElapsedSeconds = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - app.sessionStart).count();
    }
    app.packetsPerSecondValue = 0.0;

    std::string error;
    {
        std::lock_guard<std::mutex> lock(app.outputMutex);
        error = app.engineError;
    }
    if (!error.empty() || app.engineResult != 0)
    {
        if (error.empty())
        {
            error = "The transmitter stopped with exit code " +
                    std::to_string(app.engineResult) + ".";
        }
        ShowFatalError(app, error);
        app.engineStarted.store(false, std::memory_order_release);
        app.stopRequested.store(false, std::memory_order_release);
        app.stopSignaled.store(false, std::memory_order_release);
        app.runStatus = RunStatus::idle;
    }
    else
    {
        app.runStatus = RunStatus::stopped;
    }

    if (app.closeAfterStop)
    {
        DestroyWindow(app.window);
    }
}

const wchar_t* StatusBadgeText(const RunStatus status) noexcept
{
    switch (status)
    {
    case RunStatus::idle:
    case RunStatus::stopped:
        return L"Idle";
    case RunStatus::starting:
    case RunStatus::stopping:
        return L"Starting";
    case RunStatus::streaming:
        return L"Streaming";
    case RunStatus::error:
        return L"Error";
    }
    return L"Idle";
}

std::wstring StatusDetailText(AppState& app)
{
    switch (app.runStatus)
    {
    case RunStatus::idle:
        return L"Ready to send · UDP cannot confirm receiver availability";
    case RunStatus::starting:
        return L"Opening WASAPI loopback capture…";
    case RunStatus::streaming:
        return L"Sending UDP to " + ReadText(app.receiverIp) +
               L":50000 · receiver availability is not verified";
    case RunStatus::stopping:
        return L"Stopping the current stream…";
    case RunStatus::stopped:
        return L"Stream stopped · ready to start again";
    case RunStatus::error:
    {
        std::lock_guard<std::mutex> lock(app.outputMutex);
        return Utf8ToWide(app.engineError);
    }
    }
    return L"";
}

COLORREF StatusColor(const RunStatus status) noexcept
{
    switch (status)
    {
    case RunStatus::streaming:
        return kSuccess;
    case RunStatus::starting:
    case RunStatus::stopping:
        return kWarning;
    case RunStatus::error:
        return kError;
    case RunStatus::idle:
    case RunStatus::stopped:
        return kIdle;
    }
    return kIdle;
}

void UpdateStatistics(AppState& app,
                      const std::chrono::steady_clock::time_point now)
{
    const std::uint64_t count =
        app.packetCount.load(std::memory_order_relaxed);
    const std::uint64_t bytesSent =
        count * audio::transport::kDatagramSize;
    if (app.sessionTimingStarted &&
        app.engineRunning.load(std::memory_order_acquire))
    {
        app.sessionElapsedSeconds = std::chrono::duration<double>(
            now - app.sessionStart).count();
        const double rateWindowSeconds = std::chrono::duration<double>(
            now - app.rateWindowStart).count();
        if (rateWindowSeconds >= 0.5)
        {
            const std::uint64_t packetDelta =
                count >= app.rateWindowPackets ? count - app.rateWindowPackets
                                               : 0;
            app.packetsPerSecondValue =
                static_cast<double>(packetDelta) / rateWindowSeconds;
            app.rateWindowPackets = count;
            app.rateWindowStart = now;
        }
    }

    SetTextIfChanged(app.packets, GroupedNumber(count));
    SetTextIfChanged(app.bytes, FormatBytes(bytesSent));
    SetTextIfChanged(app.packetsPerSecond,
                     std::to_wstring(static_cast<std::uint64_t>(
                         std::max(0.0, std::round(
                                          app.packetsPerSecondValue)))) +
                         L" /s");
    const double averageBitrate =
        app.sessionElapsedSeconds > 0.0
            ? static_cast<double>(bytesSent) * 8.0 /
                  app.sessionElapsedSeconds
            : 0.0;
    SetTextIfChanged(app.bitrate, FormatBitrate(averageBitrate));
    SetTextIfChanged(app.duration, FormatDuration(app.sessionElapsedSeconds));
}

void UpdateControls(AppState& app)
{
    const bool running = app.engineRunning.load(std::memory_order_acquire);
    SetTextIfChanged(app.statusDetail, StatusDetailText(app));
    SetTextIfChanged(app.startStop,
                     running ? L"Stop Streaming" : L"Start Streaming");
    EnableWindow(app.receiverIp, running ? FALSE : TRUE);
    EnableWindow(app.receiverList, running ? FALSE : TRUE);
    const bool buttonEnabled = app.runStatus != RunStatus::stopping;
    EnableWindow(app.startStop, buttonEnabled ? TRUE : FALSE);

    UpdateStatistics(app, std::chrono::steady_clock::now());

    float leftPeak = 0.0F;
    float rightPeak = 0.0F;
    app.meterAvailable = app.endpointMeter.ReadPeaks(leftPeak, rightPeak);
    const auto now = std::chrono::steady_clock::now();
    SetMeterValue(app.leftMeterWindow, app.leftMeter, leftPeak, now);
    SetMeterValue(app.rightMeterWindow, app.rightMeter, rightPeak, now);

    std::wstring endpointName;
    {
        std::lock_guard<std::mutex> lock(app.outputMutex);
        endpointName = app.endpointName;
    }
    if (endpointName.empty())
    {
        endpointName = app.endpointMeter.Name();
    }
    if (endpointName.empty())
    {
        endpointName = L"Audio endpoint unavailable";
        if (!app.endpointError.empty())
        {
            endpointName += L" · " + app.endpointError;
        }
    }
    if (!app.meterAvailable)
    {
        endpointName += L" · meter unavailable";
    }
    SetTextIfChanged(app.endpoint, endpointName);

    wchar_t levelText[16]{};
    std::swprintf(levelText, std::size(levelText), L"%2.0f%%",
                  app.leftMeter.peak * 100.0F);
    SetTextIfChanged(app.leftPeak, levelText);
    std::swprintf(levelText, std::size(levelText), L"%2.0f%%",
                  app.leftMeter.rms * 100.0F);
    SetTextIfChanged(app.leftRms, levelText);
    std::swprintf(levelText, std::size(levelText), L"%2.0f%%",
                  app.rightMeter.peak * 100.0F);
    SetTextIfChanged(app.rightPeak, levelText);
    std::swprintf(levelText, std::size(levelText), L"%2.0f%%",
                  app.rightMeter.rms * 100.0F);
    SetTextIfChanged(app.rightRms, levelText);

    if (!app.statusPainted || app.lastPaintedStatus != app.runStatus)
    {
        app.statusPainted = true;
        app.lastPaintedStatus = app.runStatus;
        InvalidateRect(app.status, nullptr, FALSE);
    }
    if (!app.buttonPainted || app.lastButtonRunning != running ||
        app.lastButtonEnabled != buttonEnabled)
    {
        app.buttonPainted = true;
        app.lastButtonRunning = running;
        app.lastButtonEnabled = buttonEnabled;
        InvalidateRect(app.startStop, nullptr, FALSE);
    }
}

void DrawCards(const HDC deviceContext, const int width,
               const int scrollOffset)
{
    const int left = 24;
    const int right = std::max(left + 200, width - 24);
    const std::array<RECT, 5> cards{{
        {left, 124 - scrollOffset, right, 284 - scrollOffset},
        {left, 294 - scrollOffset, right, 446 - scrollOffset},
        {left, 456 - scrollOffset, right, 596 - scrollOffset},
        {left, 606 - scrollOffset, right, 744 - scrollOffset},
        {left, 754 - scrollOffset, right, 934 - scrollOffset},
    }};
    HBRUSH fill = CreateSolidBrush(kCardBackground);
    HPEN border = CreatePen(PS_SOLID, 1, RGB(41, 50, 65));
    const HGDIOBJ oldBrush = SelectObject(deviceContext, fill);
    const HGDIOBJ oldPen = SelectObject(deviceContext, border);
    for (const RECT& card : cards)
    {
        RoundRect(deviceContext, card.left, card.top, card.right, card.bottom,
                 14, 14);
    }
    SelectObject(deviceContext, oldBrush);
    SelectObject(deviceContext, oldPen);
    DeleteObject(fill);
    DeleteObject(border);
}

void ScrollTo(AppState& app, const int position)
{
    const int nextPosition =
        std::clamp(position, 0, app.maxScrollPosition);
    if (nextPosition == app.scrollPosition)
    {
        return;
    }

    app.scrollPosition = nextPosition;
    RECT client{};
    GetClientRect(app.window, &client);
    LayoutControls(app, client.right, client.bottom);
    InvalidateRect(app.window, nullptr, TRUE);
}

void HandleVerticalScroll(AppState& app, const WPARAM wParam)
{
    int nextPosition = app.scrollPosition;
    RECT client{};
    GetClientRect(app.window, &client);
    switch (LOWORD(wParam))
    {
    case SB_LINEUP:
        nextPosition -= kScrollLineHeight;
        break;
    case SB_LINEDOWN:
        nextPosition += kScrollLineHeight;
        break;
    case SB_PAGEUP:
        nextPosition -= client.bottom;
        break;
    case SB_PAGEDOWN:
        nextPosition += client.bottom;
        break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION:
    {
        SCROLLINFO scrollInfo{};
        scrollInfo.cbSize = sizeof(scrollInfo);
        scrollInfo.fMask = SIF_TRACKPOS;
        if (GetScrollInfo(app.window, SB_VERT, &scrollInfo))
        {
            nextPosition = scrollInfo.nTrackPos;
        }
        break;
    }
    case SB_TOP:
        nextPosition = 0;
        break;
    case SB_BOTTOM:
        nextPosition = app.maxScrollPosition;
        break;
    default:
        return;
    }
    ScrollTo(app, nextPosition);
}

void HandleMouseWheel(AppState& app, const WPARAM wParam)
{
    app.wheelDeltaRemainder += GET_WHEEL_DELTA_WPARAM(wParam);
    const int notches = app.wheelDeltaRemainder / WHEEL_DELTA;
    app.wheelDeltaRemainder %= WHEEL_DELTA;
    if (notches == 0)
    {
        return;
    }

    UINT scrollLines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &scrollLines, 0);
    RECT client{};
    GetClientRect(app.window, &client);
    const int scrollDistance =
        scrollLines == WHEEL_PAGESCROLL
            ? client.bottom
            : static_cast<int>(scrollLines) * kScrollLineHeight;
    ScrollTo(app, app.scrollPosition - notches * scrollDistance);
}

void DrawMeter(const HWND window, const HDC deviceContext,
               const MeterState& meter)
{
    RECT bounds{};
    GetClientRect(window, &bounds);
    HBRUSH background = CreateSolidBrush(kInputBackground);
    FillRect(deviceContext, &bounds, background);
    DeleteObject(background);

    RECT fill = bounds;
    fill.left += 1;
    fill.top += 1;
    fill.right = fill.left + static_cast<LONG>(
        static_cast<float>(std::max<LONG>(0, bounds.right - bounds.left - 2)) *
        meter.peak);
    fill.bottom -= 1;
    if (fill.right > fill.left)
    {
        const COLORREF color = meter.peak >= 0.95F
                                   ? kError
                                   : (meter.peak >= 0.75F ? kWarning
                                                         : kSuccess);
        HBRUSH levelBrush = CreateSolidBrush(color);
        FillRect(deviceContext, &fill, levelBrush);
        DeleteObject(levelBrush);
    }

    HBRUSH border = CreateSolidBrush(RGB(55, 66, 82));
    FrameRect(deviceContext, &bounds, border);
    DeleteObject(border);
}

LRESULT CALLBACK ScrollWheelChildProc(const HWND control, const UINT message,
                                      const WPARAM wParam, const LPARAM lParam,
                                      const UINT_PTR subclassId,
                                      const DWORD_PTR referenceData)
{
    if (message == WM_MOUSEWHEEL)
    {
        const HWND parent = reinterpret_cast<HWND>(referenceData);
        if (IsWindow(parent))
        {
            SendMessageW(parent, message, wParam, lParam);
        }
        return 0;
    }
    if (message == WM_NCDESTROY)
    {
        RemoveWindowSubclass(control, ScrollWheelChildProc, subclassId);
    }
    return DefSubclassProc(control, message, wParam, lParam);
}

struct ScrollWheelSubclassContext final
{
    HWND parent = nullptr;
    bool succeeded = true;
};

BOOL CALLBACK InstallScrollWheelSubclass(const HWND control,
                                         const LPARAM parameter)
{
    auto* const context =
        reinterpret_cast<ScrollWheelSubclassContext*>(parameter);
    if (!SetWindowSubclass(control, ScrollWheelChildProc,
                           kScrollWheelSubclassId,
                           reinterpret_cast<DWORD_PTR>(context->parent)))
    {
        context->succeeded = false;
        return FALSE;
    }
    return TRUE;
}

LRESULT CALLBACK MeterWindowProc(const HWND window, const UINT message,
                                 const WPARAM wParam, const LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        const auto* create =
            reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    if (message == WM_PAINT)
    {
        PAINTSTRUCT paint{};
        const HDC deviceContext = BeginPaint(window, &paint);
        const auto* meter = reinterpret_cast<const MeterState*>(
            GetWindowLongPtrW(window, GWLP_USERDATA));
        if (meter != nullptr)
        {
            DrawMeter(window, deviceContext, *meter);
        }
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool CreateControls(AppState& app)
{
    const HWND window = app.window;
    app.bodyFont = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    app.headingFont = CreateFontW(-25, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE,
                                  FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                  CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                  DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    app.valueFont = CreateFontW(-22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE,
                                FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

    HWND title = CreateLabel(window, 1, L"AUDIO LINK");
    HWND heading = CreateLabel(window, 2, L"System audio transmitter");
    HWND subtitle = CreateLabel(
        window, 3, L"Uncompressed PCM · WASAPI loopback → UDP");
    HWND connectionHeading =
        CreateLabel(window, kConnectionHeadingId, L"CONNECTION");
    HWND receiverHeading =
        CreateLabel(window, kReceiverHeadingId, L"AVAILABLE RECEIVERS");
    app.receiverHint = CreateLabel(
        window, kReceiverHintId, L"Searching for receivers on your local network…",
        SS_LEFTNOWORDWRAP | SS_PATHELLIPSIS);
    app.receiverList = CreateWindowExW(
        WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL |
            LVS_SHOWSELALWAYS,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kReceiverListId)),
        GetModuleHandleW(nullptr), nullptr);
    ListView_SetExtendedListViewStyle(
        app.receiverList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    ListView_SetBkColor(app.receiverList, kCardBackground);
    ListView_SetTextBkColor(app.receiverList, kCardBackground);
    ListView_SetTextColor(app.receiverList, kText);
    SetWindowTheme(app.receiverList, L"DarkMode_Explorer", nullptr);
    const std::array<const wchar_t*, 4> receiverColumns{
        L"Device", L"IP address", L"Protocol", L"Last seen"};
    for (int columnIndex = 0; columnIndex < 4; ++columnIndex)
    {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH;
        column.pszText =
            const_cast<wchar_t*>(receiverColumns[static_cast<std::size_t>(
                columnIndex)]);
        column.cx = 100;
        ListView_InsertColumn(app.receiverList, columnIndex, &column);
    }
    app.status = CreateWindowExW(
        0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kStatusId)),
        GetModuleHandleW(nullptr), nullptr);
    app.statusDetail =
        CreateLabel(window, kStatusDetailId, L"Ready to send");
    HWND receiverLabel = CreateLabel(window, 4, L"RECEIVER IPv4");
    app.receiverIp = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", app.lastSavedReceiver.c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kReceiverIpId)),
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(app.receiverIp, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(L"e.g. 192.168.1.50"));
    app.validation = CreateLabel(window, kValidationId,
                                 L"Enter a receiver IPv4 address");
    HWND interfaceLabel =
        CreateLabel(window, kInterfaceLabelId, L"ACTIVE INTERFACE");
    app.interfaceName = CreateLabel(
        window, kInterfaceValueId, L"Unavailable",
        SS_LEFTNOWORDWRAP | SS_PATHELLIPSIS);
    HWND localIpLabel = CreateLabel(window, kLocalIpLabelId, L"LOCAL IP");
    app.localIp = CreateLabel(window, kLocalIpValueId, L"—");
    HWND endpointLabel = CreateLabel(window, 5, L"CURRENT AUDIO ENDPOINT");
    app.endpoint = CreateLabel(window, kEndpointId, L"Loading endpoint…",
                               SS_LEFTNOWORDWRAP | SS_PATHELLIPSIS);
    HWND port = CreateLabel(window, 6, L"UDP · IPv4 · port 50000");
    HWND audioHeading = CreateLabel(window, 10, L"AUDIO SOURCE");
    HWND sampleRateLabel =
        CreateLabel(window, kSampleRateLabelId, L"SAMPLE RATE");
    app.sampleRate = CreateLabel(
        window, kSampleRateValueId,
        (std::to_wstring(audio::transport::kSampleRateHz / 1000) + L" kHz")
            .c_str());
    HWND channelsLabel = CreateLabel(window, kChannelsLabelId, L"CHANNELS");
    app.channels = CreateLabel(
        window, kChannelsValueId,
        audio::transport::kChannelCount == 2 ? L"Stereo"
                                             : L"Mono");
    HWND formatLabel = CreateLabel(window, kFormatLabelId, L"AUDIO FORMAT");
    app.format = CreateLabel(
        window, kFormatValueId,
        (L"PCM" + std::to_wstring(audio::transport::kBitsPerSample)).c_str());
    HWND statsHeading = CreateLabel(window, 7, L"TRANSMISSION STATISTICS");
    HWND packetsLabel = CreateLabel(window, 8, L"PACKETS SENT");
    app.packets = CreateLabel(window, kPacketsId, L"0");
    HWND bytesLabel = CreateLabel(window, 9, L"BYTES SENT");
    app.bytes = CreateLabel(window, kBytesId, L"0 B");
    HWND packetsPerSecondLabel =
        CreateLabel(window, kPacketsPerSecondLabelId, L"PACKETS / SEC");
    app.packetsPerSecond =
        CreateLabel(window, kPacketsPerSecondId, L"0 /s");
    HWND bitrateLabel =
        CreateLabel(window, kBitrateLabelId, L"APPROX. BITRATE");
    app.bitrate = CreateLabel(window, kBitrateId, L"0 bps");
    HWND durationLabel = CreateLabel(window, kDurationLabelId, L"DURATION");
    app.duration = CreateLabel(window, kDurationId, L"00:00:00");
    HWND levelsHeading = CreateLabel(window, 30, L"AUDIO LEVELS");
    HWND leftLabel = CreateLabel(window, 11, L"L");
    HWND rightLabel = CreateLabel(window, 12, L"R");
    app.leftMeterWindow = CreateWindowExW(
        0, kMeterClass, L"", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kLeftMeterId)),
        GetModuleHandleW(nullptr), &app.leftMeter);
    app.rightMeterWindow = CreateWindowExW(
        0, kMeterClass, L"", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kRightMeterId)),
        GetModuleHandleW(nullptr), &app.rightMeter);
    HWND leftPeakLabel = CreateLabel(window, kLeftPeakLabelId, L"PEAK");
    app.leftPeak = CreateLabel(window, kLeftPeakId, L"0%");
    HWND leftRmsLabel = CreateLabel(window, kLeftRmsLabelId, L"RMS EST.");
    app.leftRms = CreateLabel(window, kLeftRmsId, L"0%");
    HWND rightPeakLabel = CreateLabel(window, kRightPeakLabelId, L"PEAK");
    app.rightPeak = CreateLabel(window, kRightPeakId, L"0%");
    HWND rightRmsLabel = CreateLabel(window, kRightRmsLabelId, L"RMS EST.");
    app.rightRms = CreateLabel(window, kRightRmsId, L"0%");
    HWND note = CreateLabel(
        window, 13,
        L"RMS is estimated from sampled endpoint peak readings.",
        SS_LEFTNOWORDWRAP | SS_PATHELLIPSIS);
    app.startStop = CreateWindowExW(
        0, L"BUTTON", L"Start Streaming",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        0, 0, 0, 0, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kStartStopId)),
        GetModuleHandleW(nullptr), nullptr);

    for (const HWND control : {
             title, heading, subtitle, app.status, app.statusDetail,
             connectionHeading, receiverHeading, app.receiverHint,
             app.receiverList, receiverLabel, app.validation, interfaceLabel,
             app.interfaceName,
             localIpLabel, app.localIp, endpointLabel, app.endpoint, port,
             statsHeading, packetsLabel, app.packets, bytesLabel, app.bytes,
             packetsPerSecondLabel, app.packetsPerSecond, bitrateLabel,
             app.bitrate, durationLabel, app.duration, audioHeading,
             sampleRateLabel, app.sampleRate, channelsLabel, app.channels,
             formatLabel, app.format, levelsHeading, leftLabel, rightLabel,
             leftPeakLabel, app.leftPeak, leftRmsLabel, app.leftRms,
             rightPeakLabel, app.rightPeak, rightRmsLabel, app.rightRms, note})
    {
        SetControlFont(control, app.bodyFont);
    }
    SetControlFont(heading, app.headingFont);
    for (const HWND control : {app.endpoint, app.sampleRate, app.channels,
                               app.format, app.packets, app.bytes,
                               app.packetsPerSecond, app.bitrate, app.duration})
    {
        SetControlFont(control, app.valueFont);
    }
    SetControlFont(app.receiverIp, app.bodyFont);

    SetWindowTheme(app.receiverIp, L"DarkMode_Explorer", nullptr);
    SetWindowTheme(app.startStop, L"DarkMode_Explorer", nullptr);
    ScrollWheelSubclassContext wheelContext{window};
    EnumChildWindows(window, InstallScrollWheelSubclass,
                     reinterpret_cast<LPARAM>(&wheelContext));
    if (!wheelContext.succeeded)
    {
        return false;
    }
    UpdateConnectionFields(app, false);
    return true;
}

LRESULT CALLBACK MainWindowProc(const HWND window, const UINT message,
                                const WPARAM wParam, const LPARAM lParam)
{
    AppState* const app = g_app;
    switch (message)
    {
    case WM_CREATE:
        if (app != nullptr)
        {
            app->window = window;
            if (!CreateControls(*app))
            {
                MessageBoxW(window,
                            L"Could not initialize mouse-wheel scrolling.",
                            L"Audio transmitter", MB_OK | MB_ICONERROR);
                return -1;
            }
            RECT client{};
            GetClientRect(window, &client);
            LayoutControls(*app, client.right, client.bottom);
            std::string discoveryError;
            if (!app->discovery.Start(
                    reinterpret_cast<std::uintptr_t>(window),
                    kDiscoveryUpdateMessage, discoveryError))
            {
                app->discoveryStartupError = Utf8ToWide(discoveryError);
            }
            SetTimer(window, kRefreshTimer, 50, nullptr);
            SetTimer(window, kDiscoveryRefreshTimer, 1000, nullptr);
            UpdateReceiverList(*app);
            UpdateControls(*app);
        }
        return 0;
    case WM_SIZE:
        if (app != nullptr)
        {
            LayoutControls(*app, LOWORD(lParam), HIWORD(lParam));
            InvalidateRect(window, nullptr, TRUE);
        }
        return 0;
    case WM_GETMINMAXINFO:
    {
        auto* const limits = reinterpret_cast<MINMAXINFO*>(lParam);
        limits->ptMinTrackSize.x = 920;
        limits->ptMinTrackSize.y = 480;
        return 0;
    }
    case WM_VSCROLL:
        if (app != nullptr)
        {
            HandleVerticalScroll(*app, wParam);
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (app != nullptr)
        {
            HandleMouseWheel(*app, wParam);
        }
        return 0;
    case WM_TIMER:
        if (app != nullptr && wParam == kDiscoveryRefreshTimer)
        {
            UpdateReceiverList(*app);
        }
        else if (app != nullptr && wParam == kRefreshTimer)
        {
            if (app->engineRunning.load(std::memory_order_acquire))
            {
                if (app->engineStarted.load(std::memory_order_acquire) &&
                    app->runStatus == RunStatus::starting)
                {
                    app->runStatus = RunStatus::streaming;
                    app->sessionStart = std::chrono::steady_clock::now();
                    app->rateWindowStart = app->sessionStart;
                    app->rateWindowPackets =
                        app->packetCount.load(std::memory_order_relaxed);
                    app->sessionElapsedSeconds = 0.0;
                    app->packetsPerSecondValue = 0.0;
                    app->sessionTimingStarted = true;
                }
                if (app->stopRequested.load(std::memory_order_acquire) &&
                    app->engineStarted.load(std::memory_order_acquire) &&
                    !app->stopSignaled.load(std::memory_order_acquire))
                {
                    RequestStop(*app);
                }
            }
            UpdateControls(*app);
        }
        return 0;
    case kEngineFinishedMessage:
        if (app != nullptr)
        {
            FinishEngine(*app);
            if (IsWindow(window))
            {
                UpdateControls(*app);
            }
        }
        return 0;
    case kDiscoveryUpdateMessage:
        if (app != nullptr)
        {
            UpdateReceiverList(*app);
        }
        return 0;
    case WM_COMMAND:
        if (app != nullptr && app->validation != nullptr &&
            LOWORD(wParam) == kReceiverIpId &&
            HIWORD(wParam) == EN_CHANGE)
        {
            if (!app->selectingReceiver && app->receiverList != nullptr)
            {
                app->selectedReceiverId = 0;
                ListView_SetItemState(app->receiverList, -1, 0,
                                      LVIS_SELECTED);
            }
            UpdateConnectionFields(*app, true);
        }
        else if (app != nullptr && LOWORD(wParam) == kStartStopId &&
                 HIWORD(wParam) == BN_CLICKED)
        {
            if (app->engineRunning.load(std::memory_order_acquire))
            {
                RequestStop(*app);
                UpdateControls(*app);
            }
            else
            {
                StartEngine(*app);
                UpdateControls(*app);
            }
        }
        return 0;
    case WM_NOTIFY:
        if (app != nullptr && !app->updatingReceiverList &&
            LOWORD(wParam) == kReceiverListId &&
            reinterpret_cast<const NMHDR*>(lParam)->code == LVN_ITEMCHANGED)
        {
            const auto* change =
                reinterpret_cast<const NMLISTVIEW*>(lParam);
            if ((change->uNewState & LVIS_SELECTED) != 0 &&
                (change->uOldState & LVIS_SELECTED) == 0 &&
                change->iItem >= 0)
            {
                LVITEMW item{};
                item.mask = LVIF_PARAM;
                item.iItem = change->iItem;
                if (ListView_GetItem(app->receiverList, &item) &&
                    item.lParam >= 0 &&
                    static_cast<std::size_t>(item.lParam) <
                        app->receiverRows.size())
                {
                    const auto& receiver =
                        app->receiverRows[static_cast<std::size_t>(
                            item.lParam)];
                    app->selectedReceiverId = receiver.instanceId;
                    app->selectingReceiver = true;
                    SetWindowTextW(app->receiverIp,
                                   receiver.ipv4Address.c_str());
                    app->selectingReceiver = false;
                }
            }
        }
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
        if (app != nullptr)
        {
            const HWND control = reinterpret_cast<HWND>(lParam);
            const int controlId = GetDlgCtrlID(control);
            HDC deviceContext = reinterpret_cast<HDC>(wParam);
            SetBkMode(deviceContext, TRANSPARENT);
            COLORREF textColor = kText;
            if (controlId == 1 || controlId == 7 || controlId == 10 ||
                controlId == 30 || controlId == kConnectionHeadingId ||
                controlId == kReceiverHeadingId)
            {
                textColor = kAccent;
            }
            else if (controlId == kValidationId)
            {
                textColor = app->validationColor;
            }
            else if (controlId == kStatusDetailId || controlId == kReceiverHintId ||
                     controlId == 4 ||
                     controlId == 5 || controlId == 6 || controlId == 8 ||
                     controlId == 9 || (controlId >= 14 && controlId <= 25) ||
                     controlId == 11 || controlId == 12 || controlId == 13)
            {
                textColor = kSecondaryText;
            }
            SetTextColor(deviceContext, textColor);
            if (message == WM_CTLCOLOREDIT)
            {
                SetBkMode(deviceContext, OPAQUE);
                SetBkColor(deviceContext, kInputBackground);
                return reinterpret_cast<LRESULT>(app->inputBrush);
            }
            return reinterpret_cast<LRESULT>(app->backgroundBrush);
        }
        break;
    case WM_DRAWITEM:
        if (app != nullptr && wParam == kStatusId)
        {
            const auto* const item =
                reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            const COLORREF color = StatusColor(app->runStatus);
            HBRUSH brush = CreateSolidBrush(color);
            HPEN pen = CreatePen(PS_SOLID, 1, color);
            const HGDIOBJ oldBrush = SelectObject(item->hDC, brush);
            const HGDIOBJ oldPen = SelectObject(item->hDC, pen);
            RoundRect(item->hDC, item->rcItem.left, item->rcItem.top,
                      item->rcItem.right, item->rcItem.bottom, 14, 14);
            SelectObject(item->hDC, oldBrush);
            SelectObject(item->hDC, oldPen);
            DeleteObject(brush);
            DeleteObject(pen);
            SetBkMode(item->hDC, TRANSPARENT);
            SetTextColor(item->hDC, kBackground);
            const HGDIOBJ oldFont = SelectObject(item->hDC, app->bodyFont);
            RECT textBounds = item->rcItem;
            DrawTextW(item->hDC, StatusBadgeText(app->runStatus), -1,
                      &textBounds,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(item->hDC, oldFont);
            return TRUE;
        }
        if (app != nullptr && wParam == kStartStopId)
        {
            const auto* const item =
                reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            const bool running =
                app->engineRunning.load(std::memory_order_acquire);
            const COLORREF fillColor = running ? RGB(170, 55, 62)
                                               : RGB(33, 135, 195);
            const COLORREF buttonColor =
                (item->itemState & ODS_DISABLED) != 0
                    ? RGB(66, 73, 84)
                    : fillColor;
            HBRUSH brush = CreateSolidBrush(buttonColor);
            HPEN pen = CreatePen(PS_SOLID, 1, buttonColor);
            const HGDIOBJ oldBrush = SelectObject(item->hDC, brush);
            const HGDIOBJ oldPen = SelectObject(item->hDC, pen);
            RoundRect(item->hDC, item->rcItem.left, item->rcItem.top,
                      item->rcItem.right, item->rcItem.bottom, 10, 10);
            SelectObject(item->hDC, oldBrush);
            SelectObject(item->hDC, oldPen);
            DeleteObject(brush);
            DeleteObject(pen);
            SetBkMode(item->hDC, TRANSPARENT);
            SetTextColor(item->hDC, kText);
            const HGDIOBJ oldFont = SelectObject(item->hDC, app->bodyFont);
            RECT textBounds = item->rcItem;
            DrawTextW(item->hDC, running ? L"Stop Streaming"
                                         : L"Start Streaming", -1, &textBounds,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(item->hDC, oldFont);
            return TRUE;
        }
        break;
    case WM_PAINT:
    {
        PAINTSTRUCT paint{};
        const HDC deviceContext = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        FillRect(deviceContext, &client, app != nullptr
                                           ? app->backgroundBrush
                                           : GetSysColorBrush(COLOR_WINDOW));
        if (app != nullptr)
        {
            DrawCards(deviceContext, client.right, app->scrollPosition);
        }
        EndPaint(window, &paint);
        return 0;
    }
    case WM_CLOSE:
        if (app != nullptr &&
            app->engineRunning.load(std::memory_order_acquire))
        {
            app->closeAfterStop = true;
            RequestStop(*app);
            UpdateControls(*app);
            return 0;
        }
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        KillTimer(window, kRefreshTimer);
        KillTimer(window, kDiscoveryRefreshTimer);
        if (app != nullptr)
        {
            app->discovery.Stop();
        }
        PostQuitMessage(0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool RegisterWindowClasses(const HINSTANCE instance)
{
    WNDCLASSEXW meterClass{};
    meterClass.cbSize = sizeof(meterClass);
    meterClass.lpfnWndProc = MeterWindowProc;
    meterClass.hInstance = instance;
    meterClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    meterClass.lpszClassName = kMeterClass;
    if (RegisterClassExW(&meterClass) == 0)
    {
        return false;
    }

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = MainWindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kWindowClass;
    if (RegisterClassExW(&windowClass) == 0)
    {
        UnregisterClassW(kMeterClass, instance);
        return false;
    }
    return true;
}

void EnableDarkTitleBar(const HWND window)
{
    const BOOL useDark = TRUE;
    constexpr DWORD kDarkModeAttribute = 20;
    constexpr DWORD kLegacyDarkModeAttribute = 19;
    if (FAILED(DwmSetWindowAttribute(window, kDarkModeAttribute, &useDark,
                                     sizeof(useDark))))
    {
        DwmSetWindowAttribute(window, kLegacyDarkModeAttribute, &useDark,
                              sizeof(useDark));
    }
}
} // namespace

int WINAPI wWinMain(const HINSTANCE instance, const HINSTANCE,
                    const PWSTR, const int showCommand)
{
    WSADATA winsockData{};
    const int winsockResult = WSAStartup(MAKEWORD(2, 2), &winsockData);
    if (winsockResult != 0)
    {
        MessageBoxW(nullptr, L"Could not initialize IPv4 address validation.",
                    L"Audio transmitter", MB_OK | MB_ICONERROR);
        return 1;
    }

    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(comResult))
    {
        MessageBoxW(nullptr, L"Could not initialize Windows audio services.",
                    L"Audio transmitter", MB_OK | MB_ICONERROR);
        WSACleanup();
        return 1;
    }

    INITCOMMONCONTROLSEX commonControls{};
    commonControls.dwSize = sizeof(commonControls);
    commonControls.dwICC = ICC_LISTVIEW_CLASSES;
    if (!InitCommonControlsEx(&commonControls))
    {
        MessageBoxW(nullptr, L"Could not initialize the receiver list control.",
                    L"Audio transmitter", MB_OK | MB_ICONERROR);
        CoUninitialize();
        WSACleanup();
        return 1;
    }

    AppState app;
    app.backgroundBrush = CreateSolidBrush(kBackground);
    app.inputBrush = CreateSolidBrush(kInputBackground);
    app.lastSavedReceiver = LoadRememberedReceiver();
    try
    {
        app.endpointMeter.Initialize();
        app.endpointName = app.endpointMeter.Name();
        app.meterAvailable = true;
    }
    catch (const std::exception& error)
    {
        app.endpointError = Utf8ToWide(error.what());
        app.meterAvailable = false;
    }

    if (AllocConsole())
    {
        ShowWindow(GetConsoleWindow(), SW_HIDE);
        if (std::freopen("CONOUT$", "w", stdout) == nullptr ||
            std::freopen("CONOUT$", "w", stderr) == nullptr)
        {
            MessageBoxW(nullptr,
                        L"Could not initialize transmitter output capture.",
                        L"Audio transmitter", MB_OK | MB_ICONERROR);
            FreeConsole();
            app.endpointMeter.Reset();
            CoUninitialize();
            WSACleanup();
            return 1;
        }
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        std::setvbuf(stderr, nullptr, _IONBF, 0);
    }
    else
    {
        MessageBoxW(nullptr,
                    L"Could not initialize the hidden console used to stop the transmitter.",
                    L"Audio transmitter", MB_OK | MB_ICONERROR);
        app.endpointMeter.Reset();
        CoUninitialize();
        WSACleanup();
        return 1;
    }

    if (!RegisterWindowClasses(instance))
    {
        FreeConsole();
        app.endpointMeter.Reset();
        CoUninitialize();
        WSACleanup();
        return 1;
    }

    g_app = &app;
    const HWND window = CreateWindowExW(
        0, kWindowClass, L"Audio Link — Transmitter",
        WS_OVERLAPPEDWINDOW | WS_VSCROLL, CW_USEDEFAULT, CW_USEDEFAULT,
        1020, 1010,
        nullptr, nullptr, instance, nullptr);
    if (window == nullptr)
    {
        g_app = nullptr;
        UnregisterClassW(kWindowClass, instance);
        UnregisterClassW(kMeterClass, instance);
        FreeConsole();
        app.endpointMeter.Reset();
        CoUninitialize();
        WSACleanup();
        return 1;
    }
    EnableDarkTitleBar(window);
    ShowWindow(window, showCommand);
    UpdateWindow(window);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (app.engineThread.joinable())
    {
        app.engineThread.join();
    }
    if (app.outputThread.joinable())
    {
        app.outputThread.join();
    }
    FreeConsole();
    g_app = nullptr;
    UnregisterClassW(kWindowClass, instance);
    UnregisterClassW(kMeterClass, instance);

    if (app.bodyFont != nullptr)
    {
        DeleteObject(app.bodyFont);
    }
    if (app.headingFont != nullptr)
    {
        DeleteObject(app.headingFont);
    }
    if (app.valueFont != nullptr)
    {
        DeleteObject(app.valueFont);
    }
    DeleteObject(app.backgroundBrush);
    DeleteObject(app.inputBrush);
    app.endpointMeter.Reset();
    CoUninitialize();
    WSACleanup();
    return static_cast<int>(message.wParam);
}
