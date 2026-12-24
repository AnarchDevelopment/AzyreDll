#pragma once

#include <cstdint>
#include <string>

namespace mc::replay
{
enum class VideoState : int
{
    Idle,
    Starting,
    Recording,
    Stopping,
    Failed,
};

bool startVideo(const std::string& outputPath, int framesPerSecond,
                int bitrateMbps, bool captureAudio);
void stopVideo();
VideoState videoState();
uint64_t videoDroppedFrames();
uint64_t videoDroppedAudioFrames();
std::string videoError();
void capturePresent(void* swapChain);
void releaseVideoResources();
void shutdownVideo();
}
