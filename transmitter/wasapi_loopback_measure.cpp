#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <propsys.h>
#include <wrl/client.h>

#include "udp_audio_packet.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <random>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>

namespace
{
using Microsoft::WRL::ComPtr;
using audio::transport::AudioPacketView;

constexpr GUID kPcmSubformat{
    0x00000001, 0x0000, 0x0010,
    {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
constexpr GUID kIeeeFloatSubformat{
    0x00000003, 0x0000, 0x0010,
    {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};

std::atomic<HANDLE> g_stopEvent{nullptr};

std::string HResultMessage(const HRESULT result)
{
    std::ostringstream message;
    message << "HRESULT 0x" << std::hex << std::uppercase
            << static_cast<unsigned long>(result);
    return message.str();
}

void CheckHr(const HRESULT result, const char* const operation)
{
    if (FAILED(result))
    {
        throw std::runtime_error(std::string(operation) + " failed (" +
                                 HResultMessage(result) + ")");
    }
}

std::string WideToUtf8(const std::wstring& value)
{
    if (value.empty())
    {
        return {};
    }

    const int byteCount = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (byteCount == 0)
    {
        throw std::runtime_error("Could not convert the endpoint name to UTF-8");
    }

    std::string result(static_cast<std::size_t>(byteCount), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                            static_cast<int>(value.size()), result.data(),
                            byteCount, nullptr, nullptr) == 0)
    {
        throw std::runtime_error("Could not convert the endpoint name to UTF-8");
    }
    return result;
}

class ComApartment final
{
public:
    ComApartment()
    {
        const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        CheckHr(result, "CoInitializeEx");
        m_initialized = true;
    }

    ~ComApartment()
    {
        if (m_initialized)
        {
            CoUninitialize();
        }
    }

    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

private:
    bool m_initialized = false;
};

class UniqueHandle final
{
public:
    explicit UniqueHandle(HANDLE handle = nullptr) noexcept : m_handle(handle) {}

    ~UniqueHandle()
    {
        if (m_handle != nullptr && m_handle != INVALID_HANDLE_VALUE)
        {
            CloseHandle(m_handle);
        }
    }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    UniqueHandle(UniqueHandle&& other) noexcept : m_handle(other.release()) {}

    UniqueHandle& operator=(UniqueHandle&& other) noexcept
    {
        if (this != &other)
        {
            reset(other.release());
        }
        return *this;
    }

    HANDLE get() const noexcept { return m_handle; }

    HANDLE release() noexcept
    {
        const HANDLE handle = m_handle;
        m_handle = nullptr;
        return handle;
    }

    void reset(HANDLE handle = nullptr) noexcept
    {
        if (m_handle != nullptr && m_handle != INVALID_HANDLE_VALUE)
        {
            CloseHandle(m_handle);
        }
        m_handle = handle;
    }

private:
    HANDLE m_handle = nullptr;
};

class ConsoleStopHandler final
{
public:
    explicit ConsoleStopHandler(HANDLE stopEvent)
    {
        g_stopEvent.store(stopEvent, std::memory_order_release);
        if (!SetConsoleCtrlHandler(HandleConsoleControl, TRUE))
        {
            g_stopEvent.store(nullptr, std::memory_order_release);
            throw std::runtime_error("SetConsoleCtrlHandler failed");
        }
        m_registered = true;
    }

    ~ConsoleStopHandler()
    {
        if (m_registered)
        {
            SetConsoleCtrlHandler(HandleConsoleControl, FALSE);
            g_stopEvent.store(nullptr, std::memory_order_release);
        }
    }

    ConsoleStopHandler(const ConsoleStopHandler&) = delete;
    ConsoleStopHandler& operator=(const ConsoleStopHandler&) = delete;

private:
    static BOOL WINAPI HandleConsoleControl(const DWORD controlType) noexcept
    {
        if (controlType == CTRL_C_EVENT || controlType == CTRL_BREAK_EVENT)
        {
            const HANDLE stopEvent = g_stopEvent.load(std::memory_order_acquire);
            if (stopEvent != nullptr)
            {
                SetEvent(stopEvent);
            }
            return TRUE;
        }
        return FALSE;
    }

    bool m_registered = false;
};

struct AudioFormat final
{
    UINT32 sampleRate = 0;
    UINT16 channels = 0;
    UINT16 bitsPerSample = 0;
    bool isFloat = false;
};

class WinsockSession final
{
public:
    WinsockSession()
    {
        WSADATA data{};
        const int result = WSAStartup(MAKEWORD(2, 2), &data);
        if (result != 0)
        {
            throw std::runtime_error("WSAStartup failed (" +
                                     std::to_string(result) + ")");
        }
    }

    ~WinsockSession() { WSACleanup(); }

    WinsockSession(const WinsockSession&) = delete;
    WinsockSession& operator=(const WinsockSession&) = delete;
};

class UniqueSocket final
{
public:
    explicit UniqueSocket(const SOCKET socket = INVALID_SOCKET) noexcept
        : m_socket(socket)
    {
    }

    ~UniqueSocket()
    {
        if (m_socket != INVALID_SOCKET)
        {
            closesocket(m_socket);
        }
    }

    UniqueSocket(const UniqueSocket&) = delete;
    UniqueSocket& operator=(const UniqueSocket&) = delete;

    SOCKET Get() const noexcept { return m_socket; }

    void Reset(const SOCKET socket) noexcept
    {
        if (m_socket != INVALID_SOCKET)
        {
            closesocket(m_socket);
        }
        m_socket = socket;
    }

private:
    SOCKET m_socket = INVALID_SOCKET;
};

std::uint64_t CreateSessionId()
{
    std::random_device random;
    const std::uint64_t sessionId =
        (static_cast<std::uint64_t>(random()) << 32) | random();
    return sessionId == 0 ? 1 : sessionId;
}

struct StreamSession final
{
    StreamSession() : sessionId(CreateSessionId()) {}

    AudioPacketView MakePacket(const std::span<const std::byte> payload,
                               const UINT64 qpcPosition100ns,
                               const std::uint64_t packetOffsetNs)
    {
        if (samplePosition >
            std::numeric_limits<std::uint64_t>::max() -
                audio::transport::kFramesPerPacket)
        {
            throw std::overflow_error("Audio sample position overflow");
        }

        if (!hasQpcOrigin)
        {
            qpcOrigin100ns = qpcPosition100ns;
            hasQpcOrigin = true;
        }
        if (qpcPosition100ns < qpcOrigin100ns)
        {
            throw std::runtime_error("WASAPI QPC timestamps moved backwards");
        }
        const std::uint64_t elapsed100ns =
            qpcPosition100ns - qpcOrigin100ns;
        if (elapsed100ns >
            std::numeric_limits<std::uint64_t>::max() / 100)
        {
            throw std::overflow_error("Audio timestamp overflow");
        }
        const std::uint64_t elapsedNs = elapsed100ns * 100;
        if (packetOffsetNs >
            std::numeric_limits<std::uint64_t>::max() - elapsedNs)
        {
            throw std::overflow_error("Audio timestamp overflow");
        }
        const std::uint64_t timestampNs = elapsedNs + packetOffsetNs;
        if (hasLastTimestamp && timestampNs <= lastTimestampNs)
        {
            throw std::runtime_error(
                "WASAPI packet timestamps are not strictly increasing");
        }

        return {sessionId, sequenceNumber, samplePosition,
                timestampNs, payload};
    }

    void CommitPacket(const std::uint64_t timestampNs) noexcept
    {
        ++sequenceNumber;
        samplePosition += audio::transport::kFramesPerPacket;
        ++packetsSent;
        framesSent += audio::transport::kFramesPerPacket;
        lastTimestampNs = timestampNs;
        hasLastTimestamp = true;
    }

    std::uint64_t sessionId;
    std::uint32_t sequenceNumber = 0;
    std::uint64_t samplePosition = 0;
    std::uint64_t qpcOrigin100ns = 0;
    bool hasQpcOrigin = false;
    std::uint64_t lastTimestampNs = 0;
    bool hasLastTimestamp = false;
    std::uint64_t packetsSent = 0;
    std::uint64_t framesSent = 0;
};

void EncodePcm16Payload(const BYTE* const data, const DWORD flags,
                        const UINT32 callbackFrames,
                        const std::size_t frames,
                        const std::size_t firstFrame,
                        const AudioFormat& format,
                        const std::span<std::byte> payload)
{
    constexpr auto channels = audio::transport::kChannelCount;
    constexpr auto bytesPerFrame = audio::transport::kBytesPerFrame;
    if (frames == 0 || firstFrame > callbackFrames ||
        frames > callbackFrames - firstFrame ||
        frames > std::numeric_limits<std::size_t>::max() / bytesPerFrame ||
        payload.size() != frames * bytesPerFrame)
    {
        throw std::runtime_error("Unexpected WASAPI buffer size");
    }
    if (format.sampleRate != audio::transport::kSampleRateHz ||
        format.channels != channels ||
        (format.isFloat ? format.bitsPerSample != 32
                        : format.bitsPerSample != 16))
    {
        throw std::runtime_error(
            "The render format is incompatible with PCM16 stereo 48 kHz transport");
    }

    if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0)
    {
        std::fill(payload.begin(), payload.end(), std::byte{0});
        return;
    }
    if (data == nullptr)
    {
        throw std::runtime_error("WASAPI returned a null non-silent audio buffer");
    }

    if (!format.isFloat)
    {
        const std::size_t inputBytesPerFrame =
            static_cast<std::size_t>(format.channels) *
            (format.bitsPerSample / 8);
        std::memcpy(payload.data(), data + firstFrame * inputBytesPerFrame,
                    payload.size());
        return;
    }

    const std::size_t sampleCount =
        static_cast<std::size_t>(frames) * channels;
    for (std::size_t index = 0; index < sampleCount; ++index)
    {
        float sample = 0.0F;
        const std::size_t sampleIndex = firstFrame * channels + index;
        std::memcpy(&sample, data + sampleIndex * sizeof(float), sizeof(float));
        if (std::isnan(sample))
        {
            sample = 0.0F;
        }
        sample = std::clamp(sample, -1.0F, 1.0F);
        const double scale = sample < 0.0F ? 32768.0 : 32767.0;
        const auto pcm = static_cast<std::int16_t>(
            std::lround(static_cast<double>(sample) * scale));
        const auto bits = static_cast<std::uint16_t>(pcm);
        const std::size_t byteOffset = index * sizeof(std::int16_t);
        payload[byteOffset] = static_cast<std::byte>(bits & 0xFFU);
        payload[byteOffset + 1] =
            static_cast<std::byte>((bits >> 8) & 0xFFU);
    }

    static_assert(bytesPerFrame ==
                  audio::transport::kChannelCount * sizeof(std::int16_t));
}

class UdpTransmitter final
{
public:
    explicit UdpTransmitter(const char* const receiverAddress) : m_winsock()
    {
        const SOCKET socketHandle = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (socketHandle == INVALID_SOCKET)
        {
            throw SocketError("socket");
        }
        m_socket.Reset(socketHandle);

        m_destination.sin_family = AF_INET;
        if (inet_pton(AF_INET, receiverAddress, &m_destination.sin_addr) != 1)
        {
            throw std::runtime_error("invalid receiver IPv4 address");
        }
        m_destination.sin_port = htons(kReceiverPort);
        std::cout << "Sending UDP audio to " << receiverAddress << ":"
                  << kReceiverPort << '\n';
    }

    void SendCaptureCallback(StreamSession& session, const BYTE* data,
                             const DWORD flags, const UINT32 frames,
                             const UINT64 qpcPosition100ns,
                             const AudioFormat& format)
    {
        std::array<std::byte, audio::transport::kDatagramSize> datagram{};
        std::size_t firstFrame = 0;
        while (firstFrame < frames)
        {
            const std::size_t frameCount = std::min<std::size_t>(
                static_cast<std::size_t>(frames) - firstFrame,
                m_packetBuffer.AvailableFrames());
            if (m_packetBuffer.PendingFrames() == 0)
            {
                m_pendingQpcPosition100ns = qpcPosition100ns;
                m_pendingPacketOffsetNs =
                    firstFrame * audio::transport::kPacketDurationNs /
                    audio::transport::kFramesPerPacket;
            }

            const std::size_t byteCount =
                frameCount * audio::transport::kBytesPerFrame;
            EncodePcm16Payload(
                data, flags, frames, frameCount, firstFrame, format,
                m_packetBuffer.WritablePayload().first(byteCount));
            if (!m_packetBuffer.CommitFrames(frameCount))
            {
                throw std::logic_error("Could not buffer captured audio frames");
            }
            firstFrame += frameCount;

            if (!m_packetBuffer.IsReady())
            {
                continue;
            }

            const AudioPacketView packet = session.MakePacket(
                m_packetBuffer.Payload(), m_pendingQpcPosition100ns,
                m_pendingPacketOffsetNs);
            const audio::transport::SerializeResult serialized =
                audio::transport::SerializePacket(packet, datagram);
            if (!serialized)
            {
                throw std::runtime_error(
                    "UDP audio packet serialization failed");
            }

            const int sent = sendto(
                m_socket.Get(), reinterpret_cast<const char*>(datagram.data()),
                static_cast<int>(serialized.bytesWritten), 0,
                reinterpret_cast<const sockaddr*>(&m_destination),
                static_cast<int>(sizeof(m_destination)));
            if (sent == SOCKET_ERROR)
            {
                throw SocketError("sendto");
            }
            if (sent != static_cast<int>(serialized.bytesWritten))
            {
                throw std::runtime_error(
                    "sendto returned a short UDP datagram");
            }
            session.CommitPacket(packet.monotonicTimestampNs);
            if (!m_packetBuffer.ConsumePacket())
            {
                throw std::logic_error("Could not consume a completed audio packet");
            }
        }
    }

    static constexpr std::uint16_t ReceiverPort() noexcept
    {
        return kReceiverPort;
    }

private:
    static std::runtime_error SocketError(const char* operation)
    {
        return std::runtime_error(std::string(operation) + " failed (" +
                                  std::to_string(WSAGetLastError()) + ")");
    }

    static constexpr std::uint16_t kReceiverPort = 50000;

    WinsockSession m_winsock;
    UniqueSocket m_socket;
    sockaddr_in m_destination{};
    audio::transport::PacketizationBuffer m_packetBuffer;
    UINT64 m_pendingQpcPosition100ns = 0;
    std::uint64_t m_pendingPacketOffsetNs = 0;
};

bool DescribePcmFormat(const WAVEFORMATEX& format, AudioFormat& description)
{
    bool isFloat = false;
    if (format.wFormatTag == WAVE_FORMAT_PCM)
    {
        isFloat = false;
    }
    else if (format.wFormatTag == WAVE_FORMAT_IEEE_FLOAT)
    {
        isFloat = true;
    }
    else if (format.wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
             format.cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))
    {
        const auto& extensible =
            reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(format);
        if (IsEqualGUID(extensible.SubFormat, kPcmSubformat))
        {
            isFloat = false;
        }
        else if (IsEqualGUID(extensible.SubFormat, kIeeeFloatSubformat))
        {
            isFloat = true;
        }
        else
        {
            return false;
        }
    }
    else
    {
        return false;
    }

    description.sampleRate = format.nSamplesPerSec;
    description.channels = format.nChannels;
    description.bitsPerSample = format.wBitsPerSample;
    description.isFloat = isFloat;
    return true;
}

struct MixFormatDeleter final
{
    void operator()(WAVEFORMATEX* format) const noexcept
    {
        CoTaskMemFree(format);
    }
};

class CaptureStatistics;

class WasapiLoopbackCapture final
{
public:
    WasapiLoopbackCapture()
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        CheckHr(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                 CLSCTX_ALL, IID_PPV_ARGS(&enumerator)),
                "CoCreateInstance(MMDeviceEnumerator)");

        CheckHr(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &m_device),
                "GetDefaultAudioEndpoint");

        ComPtr<IPropertyStore> properties;
        CheckHr(m_device->OpenPropertyStore(STGM_READ, &properties),
                "IMMDevice::OpenPropertyStore");
        PROPVARIANT friendlyName;
        PropVariantInit(&friendlyName);
        const HRESULT propertyResult =
            properties->GetValue(PKEY_Device_FriendlyName, &friendlyName);
        if (FAILED(propertyResult))
        {
            PropVariantClear(&friendlyName);
            CheckHr(propertyResult, "IPropertyStore::GetValue(DeviceFriendlyName)");
        }
        if (friendlyName.vt != VT_LPWSTR || friendlyName.pwszVal == nullptr)
        {
            PropVariantClear(&friendlyName);
            throw std::runtime_error("The default render endpoint has no friendly name");
        }
        m_deviceName = friendlyName.pwszVal;
        CheckHr(PropVariantClear(&friendlyName), "PropVariantClear");

        ComPtr<IAudioClient> audioClient;
        CheckHr(m_device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                   reinterpret_cast<void**>(audioClient.GetAddressOf())),
                "Activate(IAudioClient)");

        WAVEFORMATEX* rawMixFormat = nullptr;
        CheckHr(audioClient->GetMixFormat(&rawMixFormat), "GetMixFormat");
        std::unique_ptr<WAVEFORMATEX, MixFormatDeleter> mixFormat(rawMixFormat);
        if (mixFormat == nullptr ||
            !DescribePcmFormat(*mixFormat, m_format))
        {
            throw std::runtime_error(
                "The default render endpoint mix format is not PCM or IEEE float PCM");
        }
        if (m_format.sampleRate != audio::transport::kSampleRateHz ||
            m_format.channels != audio::transport::kChannelCount ||
            (m_format.isFloat ? m_format.bitsPerSample != 32
                              : m_format.bitsPerSample != 16))
        {
            throw std::runtime_error(
                "The default render format must be 48 kHz stereo float32 or PCM16");
        }

        m_audioEvent.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        if (m_audioEvent.get() == nullptr)
        {
            throw std::runtime_error("CreateEventW for audio capture failed");
        }

        // Event-signaled loopback capture requires Windows 10 version 1703 or later.
        constexpr DWORD streamFlags =
            AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
        CheckHr(audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags,
                                        0, 0, mixFormat.get(), nullptr),
                "IAudioClient::Initialize");
        CheckHr(audioClient->SetEventHandle(m_audioEvent.get()),
                "IAudioClient::SetEventHandle");
        CheckHr(audioClient->GetService(IID_PPV_ARGS(&m_captureClient)),
                "IAudioClient::GetService(IAudioCaptureClient)");

        m_audioClient = std::move(audioClient);
    }

    ~WasapiLoopbackCapture()
    {
        if (m_streamStarted && FAILED(m_audioClient->Stop()))
        {
            OutputDebugStringW(L"IAudioClient::Stop failed during capture cleanup.\n");
        }
    }

    HANDLE AudioEvent() const noexcept { return m_audioEvent.get(); }
    const AudioFormat& Format() const noexcept { return m_format; }
    const std::wstring& DeviceName() const noexcept { return m_deviceName; }

    void Start()
    {
        if (m_streamStarted)
        {
            throw std::logic_error("The WASAPI capture stream is already running");
        }

        CheckHr(m_audioClient->Start(), "IAudioClient::Start");
        m_streamStarted = true;
    }

    void Stop()
    {
        if (!m_streamStarted)
        {
            return;
        }

        CheckHr(m_audioClient->Stop(), "IAudioClient::Stop");
        m_streamStarted = false;
    }

    UINT64 DrainAvailablePackets(CaptureStatistics& statistics,
                                 UdpTransmitter& transmitter,
                                 StreamSession& session);

private:
    ComPtr<IMMDevice> m_device;
    ComPtr<IAudioClient> m_audioClient;
    ComPtr<IAudioCaptureClient> m_captureClient;
    UniqueHandle m_audioEvent;
    AudioFormat m_format;
    std::wstring m_deviceName;
    bool m_streamStarted = false;
};

class CaptureStatistics final
{
public:
    explicit CaptureStatistics(const LARGE_INTEGER qpcFrequency)
        : m_qpcFrequency(qpcFrequency.QuadPart)
    {
        if (m_qpcFrequency <= 0)
        {
            throw std::runtime_error("QueryPerformanceFrequency returned an invalid value");
        }
    }

    void BeginCapture(const LARGE_INTEGER timestamp) noexcept
    {
        m_captureStart = timestamp;
        m_hasCaptureStart = true;
    }

    void FinishCapture(const LARGE_INTEGER timestamp) noexcept
    {
        if (m_hasCaptureStart && timestamp.QuadPart >= m_captureStart.QuadPart)
        {
            m_captureDurationSeconds =
                static_cast<double>(timestamp.QuadPart - m_captureStart.QuadPart) /
                static_cast<double>(m_qpcFrequency);
        }
    }

    void RecordCallback(const LARGE_INTEGER timestamp, const UINT64 frames) noexcept
    {
        if (m_hasPreviousCallback)
        {
            const LONGLONG ticks = timestamp.QuadPart - m_previousCallback.QuadPart;
            if (ticks >= 0)
            {
                const double milliseconds =
                    static_cast<double>(ticks) * 1000.0 /
                    static_cast<double>(m_qpcFrequency);
                m_windowIntervals.Add(milliseconds);
                m_totalIntervals.Add(milliseconds);
            }
        }

        m_previousCallback = timestamp;
        m_hasPreviousCallback = true;
        ++m_windowCallbacks;
        ++m_totalCallbacks;
        m_windowCallbackFrames += frames;
        m_totalCallbackFrames += frames;
    }

    void RecordCaptureBuffer(const UINT32 frames,
                             const UINT64 qpcPosition) noexcept
    {
        m_totalFrames += frames;
        m_windowFrames += frames;
        ++m_windowCaptureBufferCount;
        ++m_totalCaptureBufferCount;

        if (m_hasPreviousPacketTimestamp && qpcPosition > m_previousPacketTimestamp)
        {
            // WASAPI reports packet QPC positions in 100-nanosecond units.
            m_packetCadenceSumMs +=
                static_cast<double>(qpcPosition - m_previousPacketTimestamp) / 10000.0;
            ++m_packetCadenceCount;
        }
        m_previousPacketTimestamp = qpcPosition;
        m_hasPreviousPacketTimestamp = true;
    }

    void ReportAndResetWindow(const AudioFormat& format,
                              const std::string& deviceName) noexcept
    {
        std::cout << std::fixed << std::setprecision(3)
                  << "device=\"" << deviceName << "\""
                  << " rate=" << format.sampleRate << " Hz"
                  << " channels=" << format.channels
                  << " format=" << (format.isFloat ? "float PCM" : "integer PCM")
                  << " (" << format.bitsPerSample << "-bit)";
        PrintIntervalStatistics(m_windowIntervals);

        std::cout << " avg-capture-buffer=";
        if (m_windowCaptureBufferCount > 0)
        {
            std::cout << (static_cast<double>(m_windowFrames) /
                          static_cast<double>(m_windowCaptureBufferCount))
                      << " frames";
        }
        else
        {
            std::cout << "n/a";
        }

        std::cout << " avg-capture-buffer-cadence=";
        if (m_packetCadenceCount > 0)
        {
            std::cout << (m_packetCadenceSumMs /
                          static_cast<double>(m_packetCadenceCount))
                      << " ms";
        }
        else
        {
            std::cout << "n/a";
        }
        std::cout << " avg-frames/callback=";
        if (m_windowCallbacks > 0)
        {
            std::cout << (static_cast<double>(m_windowCallbackFrames) /
                          static_cast<double>(m_windowCallbacks));
        }
        else
        {
            std::cout << "n/a";
        }
        std::cout << " capture-buffers=" << m_windowCaptureBufferCount
                  << " callbacks=" << m_windowCallbacks
                  << " total-frames=" << m_totalFrames << '\n';

        m_windowIntervals = IntervalStatistics{};
        m_windowCallbackFrames = 0;
        m_windowCallbacks = 0;
        m_windowFrames = 0;
        m_windowCaptureBufferCount = 0;
        m_packetCadenceSumMs = 0.0;
        m_packetCadenceCount = 0;
    }

    void ReportFinal(const AudioFormat& format,
                     const std::wstring& deviceName) const
    {
        std::cout << "\n=== Capture summary ===\n"
                  << "Device: " << WideToUtf8(deviceName) << '\n'
                  << "Sample rate: " << format.sampleRate << " Hz\n"
                  << "Channels: " << format.channels << '\n'
                  << "Average frames per callback: ";
        if (m_totalCallbacks > 0)
        {
            std::cout << (static_cast<double>(m_totalCallbackFrames) /
                          static_cast<double>(m_totalCallbacks)) << '\n';
        }
        else
        {
            std::cout << "n/a\n";
        }

        PrintIntervalStatistics(m_totalIntervals);
        std::cout << "Timing spikes (>2x running mean): "
                  << m_totalIntervals.spikeCount << '\n'
                  << "Total captured frames: " << m_totalFrames << '\n'
                  << "Capture duration: " << m_captureDurationSeconds << " s\n"
                  << "Effective capture rate: ";
        if (m_captureDurationSeconds > 0.0)
        {
            std::cout << (static_cast<double>(m_totalFrames) /
                          m_captureDurationSeconds) << " frames/s\n";
        }
        else
        {
            std::cout << "n/a\n";
        }
        std::cout << "Callbacks: " << m_totalCallbacks
                  << " capture buffers: " << m_totalCaptureBufferCount << '\n';
    }

private:
    struct IntervalStatistics final
    {
        void Add(const double milliseconds) noexcept
        {
            const bool isSpike =
                count > 0 && milliseconds > meanMs * kTimingSpikeMultiplier;
            ++count;
            const double delta = milliseconds - meanMs;
            meanMs += delta / static_cast<double>(count);
            sumSquaredDeltaMs += delta * (milliseconds - meanMs);
            if (milliseconds < minMs)
            {
                minMs = milliseconds;
            }
            if (milliseconds > maxMs)
            {
                maxMs = milliseconds;
            }
            if (isSpike)
            {
                ++spikeCount;
            }
        }

        double StandardDeviationMs() const noexcept
        {
            if (count == 0)
            {
                return 0.0;
            }
            const double variance =
                sumSquaredDeltaMs / static_cast<double>(count);
            return std::sqrt(variance > 0.0 ? variance : 0.0);
        }

        UINT64 count = 0;
        UINT64 spikeCount = 0;
        double meanMs = 0.0;
        double sumSquaredDeltaMs = 0.0;
        double minMs = std::numeric_limits<double>::max();
        double maxMs = 0.0;
    };

    static constexpr double kTimingSpikeMultiplier = 2.0;

    static void PrintIntervalStatistics(const IntervalStatistics& intervals)
    {
        std::cout << std::fixed << std::setprecision(3)
                  << " Average callback interval: ";
        if (intervals.count > 0)
        {
            std::cout << intervals.meanMs << " ms\n"
                      << "Minimum callback interval: " << intervals.minMs << " ms\n"
                      << "Maximum callback interval: " << intervals.maxMs << " ms\n"
                      << "Callback interval standard deviation: "
                      << intervals.StandardDeviationMs() << " ms\n";
        }
        else
        {
            std::cout << "n/a\n"
                      << "Minimum callback interval: n/a\n"
                      << "Maximum callback interval: n/a\n"
                      << "Callback interval standard deviation: n/a\n";
        }
    }

    LONGLONG m_qpcFrequency;
    LARGE_INTEGER m_captureStart{};
    bool m_hasCaptureStart = false;
    double m_captureDurationSeconds = 0.0;
    LARGE_INTEGER m_previousCallback{};
    bool m_hasPreviousCallback = false;
    UINT64 m_previousPacketTimestamp = 0;
    bool m_hasPreviousPacketTimestamp = false;
    UINT64 m_totalFrames = 0;
    UINT64 m_windowFrames = 0;
    UINT64 m_windowCaptureBufferCount = 0;
    UINT64 m_totalCaptureBufferCount = 0;
    UINT64 m_windowCallbacks = 0;
    UINT64 m_totalCallbacks = 0;
    UINT64 m_windowCallbackFrames = 0;
    UINT64 m_totalCallbackFrames = 0;
    IntervalStatistics m_windowIntervals;
    IntervalStatistics m_totalIntervals;
    UINT64 m_packetCadenceCount = 0;
    double m_packetCadenceSumMs = 0.0;
};

class CaptureBufferLease final
{
public:
    CaptureBufferLease(IAudioCaptureClient* const captureClient,
                       const UINT32 frames) noexcept
        : m_captureClient(captureClient), m_frames(frames)
    {
    }

    ~CaptureBufferLease()
    {
        if (m_active && FAILED(m_captureClient->ReleaseBuffer(m_frames)))
        {
            OutputDebugStringW(
                L"IAudioCaptureClient::ReleaseBuffer failed during cleanup.\n");
        }
    }

    void Release()
    {
        const HRESULT result = m_captureClient->ReleaseBuffer(m_frames);
        m_active = false;
        CheckHr(result, "IAudioCaptureClient::ReleaseBuffer");
    }

private:
    IAudioCaptureClient* m_captureClient;
    UINT32 m_frames;
    bool m_active = true;
};

UINT64 WasapiLoopbackCapture::DrainAvailablePackets(
    CaptureStatistics& statistics, UdpTransmitter& transmitter,
    StreamSession& session)
{
    UINT64 drainedFrames = 0;
    UINT32 captureFrames = 0;
    CheckHr(m_captureClient->GetNextPacketSize(&captureFrames),
            "IAudioCaptureClient::GetNextPacketSize");

    while (captureFrames != 0)
    {
        BYTE* data = nullptr;
        DWORD flags = 0;
        UINT64 devicePosition = 0;
        UINT64 qpcPosition = 0;
        CheckHr(m_captureClient->GetBuffer(&data, &captureFrames, &flags,
                                           &devicePosition, &qpcPosition),
                "IAudioCaptureClient::GetBuffer");
        CaptureBufferLease bufferLease(m_captureClient.Get(), captureFrames);

        transmitter.SendCaptureCallback(session, data, flags, captureFrames,
                                        qpcPosition, m_format);
        statistics.RecordCaptureBuffer(captureFrames, qpcPosition);
        drainedFrames += captureFrames;

        bufferLease.Release();
        CheckHr(m_captureClient->GetNextPacketSize(&captureFrames),
                "IAudioCaptureClient::GetNextPacketSize");
    }

    return drainedFrames;
}

void RunCaptureLoop(WasapiLoopbackCapture& capture,
                    CaptureStatistics& statistics,
                    HANDLE stopEvent, UdpTransmitter& transmitter,
                    StreamSession& session)
{
    std::array<HANDLE, 2> waitHandles{capture.AudioEvent(), stopEvent};
    LARGE_INTEGER qpcFrequency{};
    CheckHr(QueryPerformanceFrequency(&qpcFrequency), "QueryPerformanceFrequency");

    LARGE_INTEGER lastReport{};
    CheckHr(QueryPerformanceCounter(&lastReport), "QueryPerformanceCounter");
    statistics.BeginCapture(lastReport);
    const LONGLONG reportIntervalTicks = qpcFrequency.QuadPart;

    std::cout << "Capturing device=\"" << WideToUtf8(capture.DeviceName())
              << "\" (default render endpoint loopback); sending UDP to "
              << "127.0.0.1:" << UdpTransmitter::ReceiverPort()
              << ", session=" << session.sessionId << ". "
                 "Press Ctrl+C to stop.\n";

    for (;;)
    {
        const DWORD waitResult =
            WaitForMultipleObjects(static_cast<DWORD>(waitHandles.size()),
                                   waitHandles.data(), FALSE, INFINITE);
        if (waitResult == WAIT_OBJECT_0 + 1)
        {
            LARGE_INTEGER captureEnd{};
            CheckHr(QueryPerformanceCounter(&captureEnd), "QueryPerformanceCounter");
            statistics.FinishCapture(captureEnd);
            break;
        }
        if (waitResult != WAIT_OBJECT_0)
        {
            if (waitResult == WAIT_FAILED)
            {
                throw std::runtime_error("WaitForMultipleObjects failed");
            }
            throw std::runtime_error("Unexpected WaitForMultipleObjects result");
        }

        LARGE_INTEGER callbackTime{};
        CheckHr(QueryPerformanceCounter(&callbackTime), "QueryPerformanceCounter");
        const UINT64 callbackFrames =
            capture.DrainAvailablePackets(statistics, transmitter, session);
        statistics.RecordCallback(callbackTime, callbackFrames);

        if (callbackTime.QuadPart - lastReport.QuadPart >= reportIntervalTicks)
        {
            statistics.ReportAndResetWindow(capture.Format(),
                                            WideToUtf8(capture.DeviceName()));
            std::cout << "TX packets=" << session.packetsSent
                      << " frames=" << session.framesSent
                      << " next-sequence=" << session.sequenceNumber
                      << " next-sample-position=" << session.samplePosition
                      << '\n';
            lastReport = callbackTime;
        }
    }
}
} // namespace

int main(const int argc, char* argv[])
{
    try
    {
        if (argc > 2)
        {
            std::cerr << "Usage: wasapi_loopback_measure [RECEIVER_IPV4]\n";
            return 2;
        }
        const char* const receiverAddress =
            argc == 2 ? argv[1] : "127.0.0.1";

        ComApartment comApartment;
        UniqueHandle stopEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (stopEvent.get() == nullptr)
        {
            throw std::runtime_error("CreateEventW for shutdown failed");
        }

        ConsoleStopHandler stopHandler(stopEvent.get());
        UdpTransmitter transmitter(receiverAddress);
        StreamSession session;
        WasapiLoopbackCapture capture;

        LARGE_INTEGER qpcFrequency{};
        CheckHr(QueryPerformanceFrequency(&qpcFrequency), "QueryPerformanceFrequency");
        CaptureStatistics statistics(qpcFrequency);
        capture.Start();
        RunCaptureLoop(capture, statistics, stopEvent.get(), transmitter,
                       session);
        capture.Stop();
        statistics.ReportFinal(capture.Format(), capture.DeviceName());
        std::cout << "Transmitted packets: " << session.packetsSent << '\n'
                  << "Transmitted frames: " << session.framesSent << '\n'
                  << "Final sequence number: " << session.sequenceNumber << '\n'
                  << "Final sample position: " << session.samplePosition
                  << " frames\n";

        std::cout << "Capture and transmission stopped.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
}
