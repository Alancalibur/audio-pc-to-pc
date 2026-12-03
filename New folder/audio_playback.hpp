#pragma once

#include "../rojan-transmitter/udp_audio_packet.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

#ifdef _WIN32
#include <Windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#endif

namespace rojan {

#ifdef _WIN32
using Microsoft::WRL::ComPtr;
#endif

class PcmPlaybackQueue {
    using Packet = std::array<std::byte, audio::transport::kPayloadSize>;
    static constexpr std::size_t prebuffer_packets = 2;
    static constexpr std::size_t max_buffered_packets = 40;

    std::map<std::uint64_t, Packet> packets_;
    std::uint64_t session_{};
    std::uint64_t expected_position_{};
    std::size_t frame_offset_{};
    bool started_{};

public:
    void push(const std::uint64_t session, const std::uint64_t position,
              const std::span<const std::byte> payload) {
        if (session == 0 || payload.size() != audio::transport::kPayloadSize)
            return;

        if (session_ != session) {
            packets_.clear();
            session_ = session;
            expected_position_ = position;
            frame_offset_ = 0;
            started_ = false;
        }
        if (started_ && position < expected_position_) {
            if (!packets_.empty())
                return;
            expected_position_ = position;
            frame_offset_ = 0;
            started_ = false;
        }

        Packet packet{};
        std::copy(payload.begin(), payload.end(), packet.begin());
        packets_.try_emplace(position, std::move(packet));

        while (packets_.size() > max_buffered_packets)
            packets_.erase(packets_.begin());

        if (!started_ && packets_.size() >= prebuffer_packets) {
            expected_position_ = packets_.begin()->first;
            frame_offset_ = 0;
            started_ = true;
        } else if (started_ && !packets_.empty() &&
                   expected_position_ < packets_.begin()->first) {
            expected_position_ = packets_.begin()->first;
            frame_offset_ = 0;
        }
    }

    void render(const std::span<std::byte> output,
                const std::size_t frames) {
        constexpr std::size_t bytes_per_frame =
            audio::transport::kBytesPerFrame;
        std::fill(output.begin(), output.end(), std::byte{});
        if (!started_)
            return;

        std::size_t rendered = 0;
        while (rendered < frames) {
            const auto packet = packets_.find(expected_position_);
            const std::size_t packet_frames = audio::transport::kFramesPerPacket;
            const std::size_t available = packet_frames - frame_offset_;
            const std::size_t count = std::min(frames - rendered, available);

            if (packet != packets_.end()) {
                const std::size_t source_offset = frame_offset_ * bytes_per_frame;
                const std::size_t byte_count = count * bytes_per_frame;
                const std::size_t destination_offset = rendered * bytes_per_frame;
                std::copy_n(packet->second.begin() + source_offset, byte_count,
                            output.begin() + destination_offset);
            }

            rendered += count;
            frame_offset_ += count;
            if (frame_offset_ == packet_frames) {
                if (packet != packets_.end())
                    packets_.erase(packet);
                expected_position_ += packet_frames;
                frame_offset_ = 0;
            }
        }
    }
};

#ifdef _WIN32
class AudioPlayback {
    bool com_initialized_{};
    ComPtr<IAudioClient> audio_client_;
    ComPtr<IAudioRenderClient> render_client_;
    HANDLE render_event_{};
    UINT32 buffer_frames_{};
    bool low_latency_mode_{};

    static void check(const HRESULT result, const char* const operation) {
        if (FAILED(result))
            throw std::runtime_error(std::string(operation) + " failed (" +
                                     std::to_string(static_cast<unsigned long>(result)) +
                                     ")");
    }

public:
    AudioPlayback() {
        const HRESULT com_result =
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        check(com_result, "CoInitializeEx");
        com_initialized_ = true;

        try {
            render_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (render_event_ == nullptr)
                throw std::runtime_error("CreateEventW for audio rendering failed");

            ComPtr<IMMDeviceEnumerator> enumerator;
            check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                  CLSCTX_ALL,
                                  IID_PPV_ARGS(enumerator.GetAddressOf())),
                  "CoCreateInstance(MMDeviceEnumerator)");

            ComPtr<IMMDevice> device;
            check(enumerator->GetDefaultAudioEndpoint(eRender, eConsole,
                                                       device.GetAddressOf()),
                  "GetDefaultAudioEndpoint");
            check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                  reinterpret_cast<void**>(
                                      audio_client_.GetAddressOf())),
                  "Activate(IAudioClient)");

            WAVEFORMATEX format{};
            format.wFormatTag = WAVE_FORMAT_PCM;
            format.nChannels = audio::transport::kChannelCount;
            format.nSamplesPerSec = audio::transport::kSampleRateHz;
            format.wBitsPerSample = audio::transport::kBitsPerSample;
            format.nBlockAlign = static_cast<WORD>(
                audio::transport::kBytesPerFrame);
            format.nAvgBytesPerSec =
                format.nSamplesPerSec * format.nBlockAlign;

            constexpr DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                                    AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                    AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            ComPtr<IAudioClient3> audio_client3;
            const HRESULT query_result = audio_client_.As(&audio_client3);
            if (SUCCEEDED(query_result)) {
                UINT32 default_period{};
                UINT32 fundamental_period{};
                UINT32 minimum_period{};
                UINT32 maximum_period{};
                const HRESULT period_result =
                    audio_client3->GetSharedModeEnginePeriod(
                        &format, &default_period, &fundamental_period,
                        &minimum_period, &maximum_period);
                if (SUCCEEDED(period_result)) {
                    const HRESULT initialize_result =
                        audio_client3->InitializeSharedAudioStream(
                            AUDCLNT_STREAMFLAGS_EVENTCALLBACK, minimum_period,
                            &format, nullptr);
                    low_latency_mode_ = SUCCEEDED(initialize_result);
                }
            }
            if (!low_latency_mode_) {
                check(audio_client_->Initialize(AUDCLNT_SHAREMODE_SHARED, flags,
                                                0, 0, &format, nullptr),
                      "IAudioClient::Initialize");
            }
            check(audio_client_->SetEventHandle(render_event_),
                  "IAudioClient::SetEventHandle");
            check(audio_client_->GetBufferSize(&buffer_frames_),
                  "IAudioClient::GetBufferSize");
            check(audio_client_->GetService(
                      IID_PPV_ARGS(render_client_.GetAddressOf())),
                  "IAudioClient::GetService(IAudioRenderClient)");
            check(audio_client_->Start(), "IAudioClient::Start");
        } catch (...) {
            if (render_event_ != nullptr) {
                CloseHandle(render_event_);
                render_event_ = nullptr;
            }
            CoUninitialize();
            com_initialized_ = false;
            throw;
        }
    }

    AudioPlayback(const AudioPlayback&) = delete;
    AudioPlayback& operator=(const AudioPlayback&) = delete;

    ~AudioPlayback() {
        if (audio_client_)
            audio_client_->Stop();
        if (render_event_ != nullptr)
            CloseHandle(render_event_);
        if (com_initialized_)
            CoUninitialize();
    }

    HANDLE render_event() const noexcept { return render_event_; }
    bool low_latency_mode() const noexcept { return low_latency_mode_; }

    void render_available(PcmPlaybackQueue& queue) {
        UINT32 padding{};
        check(audio_client_->GetCurrentPadding(&padding),
              "IAudioClient::GetCurrentPadding");
        const UINT32 available = buffer_frames_ - padding;
        if (available == 0)
            return;

        BYTE* data{};
        check(render_client_->GetBuffer(available, &data),
              "IAudioRenderClient::GetBuffer");
        const std::size_t byte_count =
            static_cast<std::size_t>(available) *
            audio::transport::kBytesPerFrame;
        queue.render(
            std::span<std::byte>(reinterpret_cast<std::byte*>(data), byte_count),
            available);
        check(render_client_->ReleaseBuffer(available, 0),
              "IAudioRenderClient::ReleaseBuffer");
    }
};
#endif

}  // namespace rojan
