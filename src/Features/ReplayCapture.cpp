#include "ReplayCapture.hpp"

#include "Framework/Log.hpp"

#include <d3d11.h>
#include <dxgi.h>
#include <mfidl.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfreadwrite.h>
#include <mfobjects.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <ksmedia.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mc::replay
{
namespace
{
constexpr size_t kReadbackSlots = 3;
constexpr size_t kQueuedFrames = 3;

struct ReadbackSlot
{
    ID3D11Texture2D* texture = nullptr;
    ID3D11Query* ready = nullptr;
    bool pending = false;
    LONGLONG sampleTime = 0;
};

struct VideoFrame
{
    std::vector<uint8_t> pixels;
    LONGLONG sampleTime = 0;
};

struct AudioFrame
{
    std::vector<uint8_t> pcm;
    LONGLONG sampleTime = 0;
    LONGLONG duration = 0;
};

std::mutex g_mutex;
std::condition_variable g_cv;
std::deque<VideoFrame> g_frames;
std::deque<AudioFrame> g_audioFrames;
std::thread g_worker;
std::thread g_audioWorker;
std::array<ReadbackSlot, kReadbackSlots> g_slots{};
std::atomic<VideoState> g_state{VideoState::Idle};
std::atomic<uint64_t> g_droppedFrames{0};
std::atomic<uint64_t> g_droppedAudioFrames{0};
std::atomic<bool> g_stopRequested{false};
std::atomic<bool> g_audioStop{false};
std::string g_outputPath;
std::string g_error;
std::string g_audioError;
int g_fps = 30;
int g_bitrateMbps = 8;
bool g_captureAudio = true;
UINT g_width = 0;
UINT g_height = 0;
std::chrono::steady_clock::time_point g_lastCapture{};
std::chrono::steady_clock::time_point g_recordStart{};

void releaseSlots()
{
    for (ReadbackSlot& slot : g_slots)
    {
        if (slot.ready)
        {
            slot.ready->Release();
            slot.ready = nullptr;
        }
        if (slot.texture)
        {
            slot.texture->Release();
            slot.texture = nullptr;
        }
        slot.pending = false;
    }
    g_width = g_height = 0;
}

bool createSlots(ID3D11Device* device, const D3D11_TEXTURE2D_DESC& source)
{
    releaseSlots();
    D3D11_TEXTURE2D_DESC desc = source;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    desc.ArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;

    for (ReadbackSlot& slot : g_slots)
    {
        D3D11_QUERY_DESC queryDesc{};
        queryDesc.Query = D3D11_QUERY_EVENT;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &slot.texture)) ||
            FAILED(device->CreateQuery(&queryDesc, &slot.ready)))
        {
            releaseSlots();
            return false;
        }
    }
    g_width = desc.Width;
    g_height = desc.Height;
    return true;
}

HRESULT setVideoType(IMFMediaType* type, REFGUID major, REFGUID subtype,
                     UINT width, UINT height, int fps)
{
    HRESULT hr = type->SetGUID(MF_MT_MAJOR_TYPE, major);
    if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_SUBTYPE, subtype);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_INTERLACE_MODE,
                                            MFVideoInterlace_Progressive);
    if (SUCCEEDED(hr)) hr = MFSetAttributeSize(type, MF_MT_FRAME_SIZE, width, height);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(type, MF_MT_FRAME_RATE, fps, 1);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    return hr;
}

HRESULT setAudioType(IMFMediaType* type, REFGUID subtype, UINT bitrate)
{
    HRESULT hr = type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_SUBTYPE, subtype);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48'000);
    if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    if (SUCCEEDED(hr) && subtype == MFAudioFormat_AAC)
        hr = type->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
    if (SUCCEEDED(hr) && subtype == MFAudioFormat_PCM)
    {
        hr = type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
        if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 192'000);
        if (SUCCEEDED(hr)) hr = type->SetUINT32(MF_MT_AVG_BITRATE, 1'536'000);
    }
    return hr;
}

HRESULT writeFrame(IMFSinkWriter* writer, DWORD stream, const VideoFrame& frame,
                   int fps)
{
    const DWORD bytes = static_cast<DWORD>(frame.pixels.size());
    IMFMediaBuffer* buffer = nullptr;
    HRESULT hr = MFCreateMemoryBuffer(bytes, &buffer);
    if (FAILED(hr))
        return hr;

    BYTE* target = nullptr;
    DWORD maxLength = 0;
    hr = buffer->Lock(&target, &maxLength, nullptr);
    if (SUCCEEDED(hr) && maxLength >= bytes)
    {
        std::memcpy(target, frame.pixels.data(), bytes);
        hr = buffer->Unlock();
    }
    else if (SUCCEEDED(hr))
    {
        buffer->Unlock();
        hr = E_FAIL;
    }
    if (SUCCEEDED(hr))
        hr = buffer->SetCurrentLength(bytes);

    IMFSample* sample = nullptr;
    if (SUCCEEDED(hr))
        hr = MFCreateSample(&sample);
    if (SUCCEEDED(hr))
        hr = sample->AddBuffer(buffer);
    if (SUCCEEDED(hr))
    {
        const LONGLONG duration = 10'000'000ll / fps;
        hr = sample->SetSampleTime(frame.sampleTime);
        if (SUCCEEDED(hr))
            hr = sample->SetSampleDuration(duration);
    }
    if (SUCCEEDED(hr))
        hr = writer->WriteSample(stream, sample);

    if (sample) sample->Release();
    buffer->Release();
    return hr;
}

HRESULT writeAudioFrame(IMFSinkWriter* writer, DWORD stream, const AudioFrame& frame)
{
    if (frame.pcm.empty() || frame.duration <= 0)
        return E_INVALIDARG;
    IMFMediaBuffer* buffer = nullptr;
    HRESULT hr = MFCreateMemoryBuffer(static_cast<DWORD>(frame.pcm.size()), &buffer);
    if (FAILED(hr))
        return hr;
    BYTE* target = nullptr;
    DWORD capacity = 0;
    hr = buffer->Lock(&target, &capacity, nullptr);
    if (SUCCEEDED(hr) && capacity >= frame.pcm.size())
    {
        std::memcpy(target, frame.pcm.data(), frame.pcm.size());
        hr = buffer->Unlock();
    }
    else if (SUCCEEDED(hr))
    {
        buffer->Unlock();
        hr = E_FAIL;
    }
    if (SUCCEEDED(hr))
        hr = buffer->SetCurrentLength(static_cast<DWORD>(frame.pcm.size()));
    IMFSample* sample = nullptr;
    if (SUCCEEDED(hr)) hr = MFCreateSample(&sample);
    if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer);
    if (SUCCEEDED(hr)) hr = sample->SetSampleTime(frame.sampleTime);
    if (SUCCEEDED(hr)) hr = sample->SetSampleDuration(frame.duration);
    if (SUCCEEDED(hr)) hr = writer->WriteSample(stream, sample);
    if (sample) sample->Release();
    buffer->Release();
    return hr;
}

float readAudioSample(const uint8_t* data, WORD bits, bool isFloat)
{
    if (isFloat && bits == 32)
    {
        float value = 0.0f;
        std::memcpy(&value, data, sizeof(value));
        return std::clamp(value, -1.0f, 1.0f);
    }
    if (bits == 8)
        return (static_cast<float>(*data) - 128.0f) / 128.0f;
    if (bits == 16)
    {
        int16_t value = 0;
        std::memcpy(&value, data, sizeof(value));
        return static_cast<float>(value) / 32768.0f;
    }
    if (bits == 24)
    {
        int32_t value = static_cast<int32_t>(data[0]) |
            (static_cast<int32_t>(data[1]) << 8) |
            (static_cast<int32_t>(data[2]) << 16);
        if (value & 0x800000) value |= ~0xFFFFFF;
        return static_cast<float>(value) / 8388608.0f;
    }
    if (bits == 32)
    {
        int32_t value = 0;
        std::memcpy(&value, data, sizeof(value));
        return static_cast<float>(value / 2147483648.0);
    }
    return 0.0f;
}

void audioCaptureThread()
{
    HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitializeCom = SUCCEEDED(comResult);
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* client = nullptr;
    IAudioCaptureClient* capture = nullptr;
    WAVEFORMATEX* format = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
        CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
        reinterpret_cast<void**>(&enumerator));
    if (SUCCEEDED(hr)) hr = enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device);
    if (SUCCEEDED(hr))
        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                              reinterpret_cast<void**>(&client));
    if (SUCCEEDED(hr)) hr = client->GetMixFormat(&format);

    bool isFloat = false;
    if (SUCCEEDED(hr) && format)
    {
        GUID subFormat = GUID_NULL;
        if (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
            format->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))
            subFormat = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(format)->SubFormat;
        else if (format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT)
            subFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
        else if (format->wFormatTag == WAVE_FORMAT_PCM)
            subFormat = KSDATAFORMAT_SUBTYPE_PCM;
        isFloat = IsEqualGUID(subFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != FALSE;
        if ((!isFloat && !IsEqualGUID(subFormat, KSDATAFORMAT_SUBTYPE_PCM)) ||
            (format->wBitsPerSample != 8 && format->wBitsPerSample != 16 &&
             format->wBitsPerSample != 24 && format->wBitsPerSample != 32) ||
            format->nChannels == 0 || format->nChannels > 8 || !format->nSamplesPerSec)
            hr = AUDCLNT_E_UNSUPPORTED_FORMAT;
    }
    if (SUCCEEDED(hr))
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_LOOPBACK, 1'000'000, 0, format, nullptr);
    if (SUCCEEDED(hr))
        hr = client->GetService(__uuidof(IAudioCaptureClient),
                                reinterpret_cast<void**>(&capture));
    if (SUCCEEDED(hr)) hr = client->Start();

    if (FAILED(hr))
    {
        char code[16]{};
        std::snprintf(code, sizeof(code), "%08X", static_cast<unsigned>(hr));
        std::lock_guard<std::mutex> lock(g_mutex);
        g_audioError = std::string("WASAPI loopback unavailable (0x") + code + ").";
    }
    else
    {
        const UINT sourceRate = format->nSamplesPerSec;
        const UINT sourceChannels = format->nChannels;
        const UINT sourceBytes = format->wBitsPerSample / 8;
        const UINT blockAlign = format->nBlockAlign;
        while (!g_audioStop.load(std::memory_order_acquire))
        {
            UINT32 packetFrames = 0;
            hr = capture->GetNextPacketSize(&packetFrames);
            if (FAILED(hr)) break;
            if (!packetFrames)
            {
                Sleep(2);
                continue;
            }
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (FAILED(hr)) break;
            if (frames)
            {
                std::vector<float> stereo(static_cast<size_t>(frames) * 2, 0.0f);
                if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && data)
                {
                    for (UINT32 i = 0; i < frames; ++i)
                    {
                        const uint8_t* row = data + static_cast<size_t>(i) * blockAlign;
                        auto sample = [&](UINT channel)
                        {
                            return readAudioSample(row + channel * sourceBytes,
                                                   format->wBitsPerSample, isFloat);
                        };
                        float left = 0.0f, right = 0.0f;
                        if (sourceChannels == 1)
                            left = right = sample(0);
                        else
                        {
                            left = sample(0);
                            right = sample(1);
                            if (sourceChannels >= 3)
                            {
                                const float center = sample(2) * 0.7071f;
                                left += center;
                                right += center;
                            }
                            if (sourceChannels >= 5) left += sample(4) * 0.7071f;
                            if (sourceChannels >= 6) right += sample(5) * 0.7071f;
                        }
                        stereo[2 * i] = std::clamp(left, -1.0f, 1.0f);
                        stereo[2 * i + 1] = std::clamp(right, -1.0f, 1.0f);
                    }
                }

                const UINT outputFrames = static_cast<UINT>(std::max<uint64_t>(1,
                    (static_cast<uint64_t>(frames) * 48'000 + sourceRate / 2) / sourceRate));
                AudioFrame audio;
                audio.pcm.resize(static_cast<size_t>(outputFrames) * 4);
                for (UINT out = 0; out < outputFrames; ++out)
                {
                    const double sourcePos = static_cast<double>(out) * sourceRate / 48'000.0;
                    const UINT i0 = std::min<UINT>(static_cast<UINT>(sourcePos), frames - 1);
                    const UINT i1 = std::min<UINT>(i0 + 1, frames - 1);
                    const float t = static_cast<float>(sourcePos - i0);
                    for (UINT channel = 0; channel < 2; ++channel)
                    {
                        const float a = stereo[2 * i0 + channel];
                        const float b = stereo[2 * i1 + channel];
                        const float value = std::clamp(a + (b - a) * t, -1.0f, 1.0f);
                        const int16_t pcm = static_cast<int16_t>(value * 32767.0f);
                        std::memcpy(audio.pcm.data() +
                            (static_cast<size_t>(out) * 2 + channel) * sizeof(pcm),
                            &pcm, sizeof(pcm));
                    }
                }
                const auto now = std::chrono::steady_clock::now();
                audio.sampleTime = std::chrono::duration_cast<std::chrono::duration<
                    int64_t, std::ratio<1, 10'000'000>>>(now - g_recordStart).count();
                audio.duration = static_cast<LONGLONG>(outputFrames) * 10'000'000ll / 48'000;
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    if (g_audioFrames.size() < 128)
                        g_audioFrames.push_back(std::move(audio));
                    else
                        g_droppedAudioFrames.fetch_add(frames, std::memory_order_relaxed);
                }
                g_cv.notify_one();
            }
            capture->ReleaseBuffer(frames);
        }
    }

    if (client) client->Stop();
    if (format) CoTaskMemFree(format);
    if (capture) capture->Release();
    if (client) client->Release();
    if (device) device->Release();
    if (enumerator) enumerator->Release();
    if (uninitializeCom) CoUninitialize();
}

void encoderThread(std::string path, UINT width, UINT height, int fps,
                   int bitrateMbps, bool captureAudio)
{
    HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitializeCom = SUCCEEDED(comHr);
    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    const bool mfStarted = SUCCEEDED(hr);
    IMFSinkWriter* writer = nullptr;
    DWORD stream = 0;
    bool writing = SUCCEEDED(hr);

    std::wstring widePath;
    if (writing)
    {
        const int required = MultiByteToWideChar(CP_ACP, 0, path.c_str(), -1,
                                                 nullptr, 0);
        if (required <= 1)
            hr = E_INVALIDARG;
        else
        {
            widePath.resize(static_cast<size_t>(required));
            MultiByteToWideChar(CP_ACP, 0, path.c_str(), -1,
                                widePath.data(), required);
            widePath.pop_back();
            hr = MFCreateSinkWriterFromURL(widePath.c_str(), nullptr, nullptr, &writer);
        }
    }

    IMFMediaType* outputType = nullptr;
    IMFMediaType* inputType = nullptr;
    IMFMediaType* audioOutputType = nullptr;
    IMFMediaType* audioInputType = nullptr;
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(&outputType);
    if (SUCCEEDED(hr))
        hr = setVideoType(outputType, MFMediaType_Video, MFVideoFormat_H264,
                          width, height, fps);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AVG_BITRATE,
        static_cast<UINT32>(std::clamp(bitrateMbps, 2, 40)) * 1'000'000u);
    if (SUCCEEDED(hr)) hr = writer->AddStream(outputType, &stream);
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(&inputType);
    if (SUCCEEDED(hr))
        hr = setVideoType(inputType, MFMediaType_Video, MFVideoFormat_RGB32,
                          width, height, fps);
    if (SUCCEEDED(hr))
        hr = inputType->SetUINT32(MF_MT_DEFAULT_STRIDE, width * 4);
    if (SUCCEEDED(hr)) hr = writer->SetInputMediaType(stream, inputType, nullptr);
    DWORD audioStream = 0;
    if (SUCCEEDED(hr) && captureAudio)
        hr = MFCreateMediaType(&audioOutputType);
    if (SUCCEEDED(hr) && captureAudio)
        hr = setAudioType(audioOutputType, MFAudioFormat_AAC, 20'000);
    if (SUCCEEDED(hr) && captureAudio)
        hr = writer->AddStream(audioOutputType, &audioStream);
    if (SUCCEEDED(hr) && captureAudio)
        hr = MFCreateMediaType(&audioInputType);
    if (SUCCEEDED(hr) && captureAudio)
        hr = setAudioType(audioInputType, MFAudioFormat_PCM, 0);
    if (SUCCEEDED(hr) && captureAudio)
        hr = writer->SetInputMediaType(audioStream, audioInputType, nullptr);
    if (SUCCEEDED(hr)) hr = writer->BeginWriting();

    if (outputType) outputType->Release();
    if (inputType) inputType->Release();
    if (audioOutputType) audioOutputType->Release();
    if (audioInputType) audioInputType->Release();

    if (FAILED(hr))
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_error = "Media Foundation could not initialize H.264 recording (0x";
        char code[16]{};
        std::snprintf(code, sizeof(code), "%08X", static_cast<unsigned>(hr));
        g_error += code;
        g_error += ").";
        g_state.store(VideoState::Failed, std::memory_order_release);
    }

    if (writing && SUCCEEDED(hr) && captureAudio &&
        !g_stopRequested.load(std::memory_order_acquire))
    {
        g_audioStop.store(false, std::memory_order_release);
        try
        {
            g_audioWorker = std::thread(audioCaptureThread);
        }
        catch (...)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_audioError = "Could not start WASAPI loopback capture.";
        }
    }

    while (writing && SUCCEEDED(hr))
    {
        if (g_stopRequested.load(std::memory_order_acquire) && g_audioWorker.joinable())
        {
            g_audioStop.store(true, std::memory_order_release);
            g_audioWorker.join();
        }

        VideoFrame videoFrame;
        AudioFrame audioFrame;
        bool isAudio = false;
        {
            std::unique_lock<std::mutex> lock(g_mutex);
            g_cv.wait(lock, [] {
                return !g_frames.empty() || !g_audioFrames.empty() ||
                    g_stopRequested.load();
            });
            if (g_frames.empty() && g_audioFrames.empty() && g_stopRequested.load())
                break;
            isAudio = !g_audioFrames.empty() &&
                (g_frames.empty() || g_audioFrames.front().sampleTime <=
                                     g_frames.front().sampleTime);
            if (isAudio)
            {
                audioFrame = std::move(g_audioFrames.front());
                g_audioFrames.pop_front();
            }
            else if (!g_frames.empty())
            {
                videoFrame = std::move(g_frames.front());
                g_frames.pop_front();
            }
        }
        if (isAudio)
            hr = writeAudioFrame(writer, audioStream, audioFrame);
        else if (!videoFrame.pixels.empty())
            hr = writeFrame(writer, stream, videoFrame, fps);
    }

    if (g_audioWorker.joinable())
    {
        g_audioStop.store(true, std::memory_order_release);
        g_audioWorker.join();
    }

    if (writer)
    {
        if (writing && SUCCEEDED(hr))
            hr = writer->Finalize();
        writer->Release();
    }
    if (SUCCEEDED(hr))
    {
        g_state.store(VideoState::Idle, std::memory_order_release);
    }
    else if (writing)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        char code[16]{};
        std::snprintf(code, sizeof(code), "%08X", static_cast<unsigned>(hr));
        g_error = std::string("Video encoding failed (0x") + code + ").";
        g_state.store(VideoState::Failed, std::memory_order_release);
    }
    if (mfStarted)
        MFShutdown();
    if (uninitializeCom) CoUninitialize();
}

bool beginEncoder(ID3D11Device* device, const D3D11_TEXTURE2D_DESC& desc)
{
    if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM &&
        desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_error = "Video capture requires a BGRA8 swap chain.";
        g_state.store(VideoState::Failed, std::memory_order_release);
        return false;
    }
    if (!createSlots(device, desc))
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_error = "Could not allocate DX11 readback buffers.";
        g_state.store(VideoState::Failed, std::memory_order_release);
        return false;
    }
    g_lastCapture = {};
    g_stopRequested.store(false, std::memory_order_release);
    try
    {
    g_recordStart = std::chrono::steady_clock::now();
    g_audioStop.store(false, std::memory_order_release);
    g_worker = std::thread(encoderThread, g_outputPath, g_width, g_height,
                           g_fps, g_bitrateMbps, g_captureAudio);
    }
    catch (...)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_error = "Could not start the video encoder worker.";
        g_state.store(VideoState::Failed, std::memory_order_release);
        releaseSlots();
        return false;
    }
    g_state.store(VideoState::Recording, std::memory_order_release);
    MC_LOG("[Replay] video encoder started (%ux%u @ %d FPS)", g_width, g_height, g_fps);
    return true;
}

void collectReadbacks(ID3D11DeviceContext* context)
{
    for (ReadbackSlot& slot : g_slots)
    {
        if (!slot.pending || !slot.ready ||
            context->GetData(slot.ready, nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
            continue;

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(context->Map(slot.texture, 0, D3D11_MAP_READ,
                                   D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped)))
        {
            VideoFrame frame;
            frame.sampleTime = slot.sampleTime;
            const size_t rowBytes = static_cast<size_t>(g_width) * 4;
            frame.pixels.resize(rowBytes * g_height);
            for (UINT y = 0; y < g_height; ++y)
                std::memcpy(frame.pixels.data() + rowBytes * y,
                            static_cast<const uint8_t*>(mapped.pData) +
                                static_cast<size_t>(mapped.RowPitch) * y,
                            rowBytes);
            context->Unmap(slot.texture, 0);

            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_frames.size() < kQueuedFrames)
            {
                const auto it = std::upper_bound(g_frames.begin(), g_frames.end(),
                    frame.sampleTime, [](LONGLONG time, const VideoFrame& queued)
                    {
                        return time < queued.sampleTime;
                    });
                g_frames.insert(it, std::move(frame));
                g_cv.notify_one();
            }
            else
            {
                g_droppedFrames.fetch_add(1, std::memory_order_relaxed);
            }
        }
        slot.pending = false;
    }
}
}

bool startVideo(const std::string& outputPath, int framesPerSecond,
                int bitrateMbps, bool captureAudio)
{
    const VideoState state = g_state.load(std::memory_order_acquire);
    if (outputPath.empty() ||
        (state != VideoState::Idle && state != VideoState::Failed))
        return false;
    if (g_worker.joinable())
        g_worker.join();
    releaseSlots();
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_outputPath = outputPath;
        g_fps = std::clamp(framesPerSecond, 15, 60);
        g_bitrateMbps = std::clamp(bitrateMbps, 2, 40);
        g_captureAudio = captureAudio;
        g_error.clear();
        g_audioError.clear();
        g_frames.clear();
        g_audioFrames.clear();
    }
    g_droppedFrames.store(0, std::memory_order_relaxed);
    g_droppedAudioFrames.store(0, std::memory_order_relaxed);
    g_state.store(VideoState::Starting, std::memory_order_release);
    return true;
}

void stopVideo()
{
    VideoState state = g_state.load(std::memory_order_acquire);
    if (state == VideoState::Recording || state == VideoState::Starting)
    {
        g_state.store(VideoState::Stopping, std::memory_order_release);
        g_stopRequested.store(true, std::memory_order_release);
        g_cv.notify_all();
    }
}

VideoState videoState()
{
    return g_state.load(std::memory_order_acquire);
}

uint64_t videoDroppedFrames()
{
    return g_droppedFrames.load(std::memory_order_relaxed);
}

std::string videoError()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_error.empty()) return g_error;
    return g_audioError;
}

uint64_t videoDroppedAudioFrames()
{
    return g_droppedAudioFrames.load(std::memory_order_relaxed);
}

void capturePresent(void* swapChainPtr)
{
    VideoState state = g_state.load(std::memory_order_acquire);
    if (state != VideoState::Starting && state != VideoState::Recording)
        return;

    auto* swapChain = static_cast<IDXGISwapChain*>(swapChainPtr);
    if (!swapChain)
        return;
    ID3D11Device* device = nullptr;
    if (FAILED(swapChain->GetDevice(__uuidof(ID3D11Device),
                                    reinterpret_cast<void**>(&device))) || !device)
        return;
    ID3D11DeviceContext* context = nullptr;
    device->GetImmediateContext(&context);
    ID3D11Texture2D* backBuffer = nullptr;
    const HRESULT bufferHr = swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D),
        reinterpret_cast<void**>(&backBuffer));
    if (FAILED(bufferHr) || !context || !backBuffer)
    {
        if (backBuffer) backBuffer->Release();
        if (context) context->Release();
        device->Release();
        return;
    }

    D3D11_TEXTURE2D_DESC desc{};
    backBuffer->GetDesc(&desc);
    state = g_state.load(std::memory_order_acquire);
    if (state == VideoState::Starting)
        beginEncoder(device, desc);
    if (g_state.load(std::memory_order_acquire) == VideoState::Recording &&
        desc.Width == g_width && desc.Height == g_height)
    {
        collectReadbacks(context);
        const auto now = std::chrono::steady_clock::now();
        const auto interval = std::chrono::microseconds(1'000'000 / g_fps);
        if (g_lastCapture.time_since_epoch().count() == 0 || now - g_lastCapture >= interval)
        {
            for (ReadbackSlot& slot : g_slots)
            {
                if (slot.pending)
                    continue;
                context->CopyResource(slot.texture, backBuffer);
                context->End(slot.ready);
                slot.pending = true;
                slot.sampleTime = std::chrono::duration_cast<std::chrono::duration<
                    int64_t, std::ratio<1, 10'000'000>>>(now - g_recordStart).count();
                g_lastCapture = now;
                break;
            }
        }
    }
    else if (g_state.load(std::memory_order_acquire) == VideoState::Recording)
    {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_error = "Recording stopped because the game resolution changed.";
        }
        stopVideo();
    }
    backBuffer->Release();
    context->Release();
    device->Release();
}

void releaseVideoResources()
{
    const VideoState state = g_state.load(std::memory_order_acquire);
    if (state == VideoState::Recording || state == VideoState::Starting)
    {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_error = "Recording stopped because the swapchain is being resized.";
        }
        stopVideo();
    }
    releaseSlots();
}

void shutdownVideo()
{
    stopVideo();
    g_cv.notify_all();
    if (g_worker.joinable())
        g_worker.join();
    releaseSlots();
}
}
