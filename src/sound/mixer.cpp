// Only the additional squadmate gun voices are mixed here. The SDK owns game audio.
#include "sound/peer.h"
#include "xdk/dsound.h"
#include <algorithm>
#include <cmath>
#include <mutex>

namespace sound {
namespace {
const int kIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
const int kStep[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21,
    23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
    73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209,
    230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
    724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
    7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
    22385, 24623, 27086, 29794, 32767};

// one 36 byte per channel IMA block, the voice plays 64 of its 65 frames
void DecodeBlock(const uint8_t* b, int ch, int16_t* out) {
    for (int c = 0; c < ch; c++) {
        // header per channel: 16 bit first sample, step index
        int pred = int16_t(b[c * 4] | b[c * 4 + 1] << 8);
        int idx = std::min<int>(b[c * 4 + 2], 88);
        out[c] = int16_t(pred);
        const uint8_t* d = b + ch * 4;
        for (int k = 0; k < 8; k++) {
            // 4 bytes of 8 nibbles per channel, channels interleaved
            for (int j = 0; j < 8; j++) {
                int n = (d[(k * ch + c) * 4 + j / 2] >> ((j & 1) * 4)) & 15;
                int step = kStep[idx];
                int diff = step >> 3;
                if (n & 1) diff += step >> 2;
                if (n & 2) diff += step >> 1;
                if (n & 4) diff += step;
                pred = std::clamp(n & 8 ? pred - diff : pred + diff, -32768, 32767);
                idx = std::clamp(idx + kIndex[n], 0, 88);
                out[(1 + k * 8 + j) * ch + c] = int16_t(pred);
            }
        }
    }
}


struct Shot {
    const PeerClip* clip;
    unsigned frame;
    float origin[3];
    float left, right, rear, low;
    float targetLeft, targetRight, targetRear;

    bool locate(const float* listener, const float* aim) {
        float x = origin[0] - listener[0], z = origin[2] - listener[2];
        float metres = std::hypot(x, origin[1] - listener[1], z);
        float length = std::hypot(x, z) * std::hypot(aim[0], aim[2]);
        if (!std::isfinite(metres) || !std::isfinite(length)) return false;
        float gain = .65f * (5.f / std::max(5.f, metres));
        float scale = length > .001f ? 1.f / length : 0.f;
        // Facing +Z, the camera's screen-right direction is -X.
        float pan = std::clamp((z * aim[0] - x * aim[2]) * scale, -1.f, 1.f);
        targetLeft = gain * std::sqrt(1.f - pan);
        targetRight = gain * std::sqrt(1.f + pan);
        targetRear = .45f * std::clamp(-(x * aim[0] + z * aim[2]) * scale, 0.f, 1.f);
        return true;
    }
};
Shot shots[24]{};
std::mutex shotLock;

// The WDD banks are mono at 16 kHz. Preserve fractional phase across SDK callbacks.
void Mix(float* bins, uint32_t frames) {
    std::lock_guard lock(shotLock);
    for (auto& shot : shots) {
        if (!shot.clip) continue;
        const auto& clip = *shot.clip;
        for (uint32_t i = 0; i < frames; ++i) {
            unsigned index = shot.frame / 3;
            if (index + 1 >= clip.size()) {
                shot.clip = nullptr;
                break;
            }
            float t = (shot.frame++ % 3) / 3.f;
            float sample = clip[index] + t * (clip[index+1] - clip[index]);
            // Smooth listener changes over ~5 ms at 48 kHz. Blend in a
            // one-pole low-pass only behind the listener, preserving bass.
            shot.left += (shot.targetLeft - shot.left) / 240.f;
            shot.right += (shot.targetRight - shot.right) / 240.f;
            shot.rear += (shot.targetRear - shot.rear) / 240.f;
            shot.low += .32f * (sample - shot.low);
            sample += shot.rear * (shot.low - sample);
            bins[i * dsound::kMixBins] += sample * shot.left;
            bins[i * dsound::kMixBins + 1] += sample * shot.right;
        }
    }
}
} // namespace

void InstallPeerMixer() {
    dsound::SetMixHook(Mix);
}

PeerClip DecodePeerClip(const uint8_t* bytes, uint32_t size) {
    PeerClip clip;
    clip.reserve(size / 36 * 64 + 1);
    for (; size >= 36; size -= 36, bytes += 36) {
        int16_t block[65];
        DecodeBlock(bytes, 1, block);
        for (unsigned i = 0; i < 64; ++i) clip.push_back(block[i] / 32768.f);
    }
    if (!clip.empty()) clip.push_back(0.f);
    return clip;
}

void UpdatePeerListener(const float* listener, const float* aim) {
    std::lock_guard lock(shotLock);
    for (auto& shot : shots)
        if (shot.clip) shot.locate(listener, aim);
}

void PeerFire(const PeerClip& clip, const float* position, const float* listener, const float* aim) {
    if (clip.empty()) return;
    Shot shot{};
    shot.clip = &clip;
    std::copy_n(position, 3, shot.origin);
    if (!shot.locate(listener, aim)) return;
    shot.left = shot.targetLeft;
    shot.right = shot.targetRight;
    shot.rear = shot.targetRear;
    std::lock_guard lock(shotLock);
    static unsigned next = 0;
    shots[next++ % std::size(shots)] = shot;
}
} // namespace sound
